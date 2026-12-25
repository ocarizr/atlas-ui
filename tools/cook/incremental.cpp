/** @file @brief Hash captured asset inputs and reuse verified cooked payloads. */
#include "incremental.hpp"
#include <algorithm>
#include <array>
#include <openssl/evp.h>

namespace atlas::content_tools
{
namespace
{
constexpr std::string_view header = "atlas-cook-index-v1\n"; ///< Versioned index header.
constexpr auto index_budget = std::size_t{1024} * 1024;      ///< Bounded index read size.
constexpr std::string_view hex_chars = "0123456789abcdef";   ///< Digest alphabet.
constexpr auto id_length = std::size_t{49};                  ///< Canonical typed ID width.
constexpr auto hash_length = std::size_t{64};                ///< Hex SHA-256 width.
constexpr auto line_length = id_length + 1 + hash_length + 1 + hash_length; ///< Index record width.

/// @brief Digest exact bytes with the pinned OpenSSL provider.
std::string sha256(std::span<const std::byte> bytes)
{
    std::array<unsigned char, hash_length / 2> digest{};
    std::size_t length{};
    if (EVP_Q_digest(nullptr, "SHA256", nullptr, bytes.data(), bytes.size(), digest.data(),
                     &length) != 1 ||
        length != digest.size())
    {
        return {};
    }

    std::string result;
    result.reserve(hash_length);
    for (const auto byte : digest)
    {
        result += hex_chars[byte >> 4];
        result += hex_chars[byte & 0x0f];
    }

    return result;
}

/// @brief Find a typed, already validated dependency in the sorted catalog.
std::size_t index_of(const std::vector<assets::asset_record>& records, assets::asset_ref ref)
{
    const auto found = std::ranges::lower_bound(records, ref, {}, &assets::asset_record::reference);
    return static_cast<std::size_t>(found - records.begin());
}

/// @brief Key preparation by captured data and stable, location-independent metadata.
std::string input_key(const assets::asset_record& record, const streaming::storage_mount& captured,
                      const std::vector<assets::asset_record>& records,
                      const std::vector<std::string>& keys)
{
    const auto id = assets::try_format_id(record.reference.id);
    const auto type = assets::try_format_type(record.reference.type);
    if (!id.has_value() || !type.has_value())
    {
        return {};
    }

    const auto source = captured.sources.find(*id.value_if());
    if (source == captured.sources.end())
    {
        return {};
    }

    const auto* memory = std::get_if<streaming::memory_asset>(&source->second);
    if (!memory || !memory->bytes)
    {
        return {};
    }

    const auto digest = sha256(std::as_bytes(std::span{*memory->bytes}));
    if (digest.empty())
    {
        return {};
    }

    std::string fields = ATLAS_COOK_BUILD_KEY "\n";
    fields += *id.value_if() + "\n";
    fields.append(*type.value_if());
    fields += "\n" + std::to_string(record.revision) + "\n" + record.importer + "\n" +
              std::to_string(record.importer_version) + "\n" +
              std::to_string(record.settings_version) + "\n" + digest + "\n";
    for (const auto& dependency : record.dependencies)
    {
        fields += "dependency " + keys[index_of(records, dependency)] + "\n";
    }

    for (const auto& product : record.products)
    {
        const auto product_id = assets::try_format_id(product.target.id);
        const auto product_type = assets::try_format_type(product.target.type);
        if (!product_id.has_value() || !product_type.has_value())
        {
            return {};
        }

        fields += "product " + product.role + " " + *product_id.value_if() + " ";
        fields.append(*product_type.value_if());
        fields += '\n';
    }

    return sha256(std::as_bytes(std::span{fields}));
}

/// @brief Visit required dependencies first without recursion. Product links select separate
/// outputs.
std::vector<std::string> input_keys(const std::vector<assets::asset_record>& records,
                                    const streaming::storage_mount& captured)
{
    std::vector<std::string> keys(records.size());
    std::vector<std::vector<std::size_t>> dependents(records.size());
    std::vector<std::size_t> pending(records.size());
    std::vector<std::size_t> ready;
    ready.reserve(records.size());
    for (std::size_t index = 0; index < records.size(); ++index)
    {
        const auto& dependencies = records[index].dependencies;
        pending[index] = dependencies.size();
        if (dependencies.empty())
        {
            ready.push_back(index);
        }

        for (const auto& dependency : dependencies)
        {
            dependents[index_of(records, dependency)].push_back(index);
        }
    }

    for (std::size_t cursor = 0; cursor < ready.size(); ++cursor)
    {
        const auto index = ready[cursor];
        keys[index] = input_key(records[index], captured, records, keys);
        if (keys[index].empty())
        {
            return {};
        }

        for (const auto dependent : dependents[index])
        {
            if (--pending[dependent] == 0)
            {
                ready.push_back(dependent);
            }
        }
    }

    return keys;
}

} // namespace

/// @brief Load a prior index without making it a prerequisite for a successful cook.
incremental_cook::incremental_cook(const assets::catalog& catalog,
                                   const streaming::storage_mount& captured,
                                   const std::filesystem::path& previous)
    : records_{catalog.document().records}, inputs_{input_keys(records_, captured)},
      written_{header}
{
    if (!valid() || previous.empty())
    {
        return;
    }

    std::error_code error;
    previous_ = std::filesystem::canonical(previous, error);
    if (error)
    {
        return;
    }

    const auto index = read_file(previous_, cook_index_name, index_budget);
    if (!index || !as_text(*index).starts_with(header))
    {
        return;
    }

    auto text = as_text(*index).substr(header.size());
    while (!text.empty())
    {
        if (text.find('\n') != line_length || text[id_length] != ' ' ||
            text[id_length + 1 + hash_length] != ' ' ||
            !previous_index_
                 .try_emplace(std::string{text.substr(0, id_length)},
                              cache_entry{std::string{text.substr(id_length + 1, hash_length)},
                                          std::string{text.substr(id_length + hash_length + 2,
                                                                  hash_length)}})
                 .second)
        {
            previous_index_.clear();
            return;
        }

        text.remove_prefix(line_length + 1);
    }
}

/// @brief Verify the complete prior payload after matching the exact input fingerprint.
std::optional<asset_bundles::buffer> incremental_cook::reuse(assets::asset_ref ref,
                                                             std::size_t limit)
{
    const auto id = assets::try_format_id(ref.id);
    if (!valid() || !id.has_value())
    {
        return std::nullopt;
    }

    const auto found = previous_index_.find(*id.value_if());
    if (found == previous_index_.end())
    {
        return std::nullopt;
    }

    const auto index = index_of(records_, ref);
    if (index >= inputs_.size() || found->second.input != inputs_[index])
    {
        return std::nullopt;
    }

    auto bytes = read_file(previous_, payload_name(ref.id), limit);
    if (!bytes || sha256(*bytes) != found->second.payload)
    {
        return std::nullopt;
    }

    if (!append(index, found->second.payload))
    {
        return std::nullopt;
    }

    ++hits_;
    return bytes;
}

/// @brief Index the exact output from fresh preparation.
bool incremental_cook::remember(assets::asset_ref ref, std::span<const std::byte> bytes)
{
    return append(index_of(records_, ref), sha256(bytes));
}

/// @brief Record both digests with the persistent typed identity implied by the input key.
bool incremental_cook::append(std::size_t index, std::string_view payload)
{
    if (!valid() || index >= records_.size() || payload.size() != hash_length)
    {
        return false;
    }

    const auto id = assets::try_format_id(records_[index].reference.id);
    if (!id.has_value())
    {
        return false;
    }

    written_ += *id.value_if() + " " + inputs_[index] + " ";
    written_.append(payload);
    written_ += '\n';
    return true;
}
} // namespace atlas::content_tools
