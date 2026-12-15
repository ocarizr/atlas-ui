/** @file @brief Hash captured asset inputs and reuse verified cooked payloads. */
#include "incremental.hpp"
#include <algorithm>
#include <array>
#include <new>
#include <openssl/evp.h>
#include <stdexcept>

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
        throw std::runtime_error("Cannot hash incremental cook data");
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
    const auto id = assets::format_id(record.reference.id);
    const auto& memory = std::get<streaming::memory_asset>(captured.sources.at(id));
    std::string fields = ATLAS_COOK_BUILD_KEY "\n";
    fields += id + "\n";
    fields.append(assets::format_type(record.reference.type));
    fields += "\n" + std::to_string(record.revision) + "\n" + record.importer + "\n" +
              std::to_string(record.importer_version) + "\n" +
              std::to_string(record.settings_version) + "\n" +
              sha256(std::as_bytes(std::span{*memory.bytes})) + "\n";
    for (const auto& dependency : record.dependencies)
    {
        fields += "dependency " + keys[index_of(records, dependency)] + "\n";
    }

    for (const auto& product : record.products)
    {
        fields += "product " + product.role + " " + assets::format_id(product.target.id) + " ";
        fields.append(assets::format_type(product.target.type));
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

/// @brief Read an optional cache file. Missing, oversized or inaccessible entries are misses.
std::optional<asset_bundles::buffer> read_hint(const std::filesystem::path& directory,
                                               const std::filesystem::path& name, std::size_t limit)
{
    try
    {
        return read_file(directory, name, limit);
    }
    catch (const std::bad_alloc&)
    {
        throw;
    }
    catch (const std::exception&)
    {
        return std::nullopt;
    }
}
} // namespace

/// @brief Load a prior index without making it a prerequisite for a successful cook.
incremental_cook::incremental_cook(const assets::catalog& catalog,
                                   const streaming::storage_mount& captured,
                                   const std::filesystem::path& previous)
    : records_{catalog.document().records}, inputs_{input_keys(records_, captured)},
      written_{header}
{
    if (previous.empty())
    {
        return;
    }

    std::error_code error;
    previous_ = std::filesystem::canonical(previous, error);
    if (error)
    {
        return;
    }

    const auto index = read_hint(previous_, cook_index_name, index_budget);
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
    const auto found = previous_index_.find(assets::format_id(ref.id));
    if (found == previous_index_.end())
    {
        return std::nullopt;
    }

    const auto index = index_of(records_, ref);
    if (found->second.input != inputs_[index])
    {
        return std::nullopt;
    }

    auto bytes = read_hint(previous_, payload_name(ref.id), limit);
    if (!bytes || sha256(*bytes) != found->second.payload)
    {
        return std::nullopt;
    }

    append(index, found->second.payload);
    ++hits_;
    return bytes;
}

/// @brief Index the exact output from fresh preparation.
void incremental_cook::remember(assets::asset_ref ref, std::span<const std::byte> bytes)
{
    append(index_of(records_, ref), sha256(bytes));
}

/// @brief Record both digests with the persistent typed identity implied by the input key.
void incremental_cook::append(std::size_t index, std::string_view payload)
{
    written_ += assets::format_id(records_[index].reference.id) + " " + inputs_[index] + " ";
    written_.append(payload);
    written_ += '\n';
}
} // namespace atlas::content_tools
