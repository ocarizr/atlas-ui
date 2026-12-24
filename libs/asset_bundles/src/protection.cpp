/** @file @brief Verify encrypted build outputs without reusing an encryption counter. */
#include "protection.hpp"
#include "plan.hpp"
#include <algorithm>

namespace atlas::asset_bundles::detail
{
namespace
{
/// @brief Keep the writer's validation contract until its own result migration.
template <class T> T checked(asset_crypto::cipher_result<T> outcome)
{
    require(outcome.has_value(), "Bundle cryptography or authentication failure");
    return std::move(*outcome.value_if());
}

/// @brief Validate a canonical padded Base64 extent before opening it.
buffer decode(std::span<const std::byte> stored, std::size_t length)
{
    require(stored.size() == encoded_size(length), "Wrong encrypted Base64 extent");
    buffer output;
    output.reserve(length);
    const auto padding = (3 - length % 3) % 3;
    unsigned bits = 0;
    unsigned pending = 0;
    for (auto byte : stored.first(stored.size() - padding))
    {
        const auto digit = base64_alphabet.find(static_cast<char>(byte));
        require(digit != std::string_view::npos, "Wrong encrypted Base64 character");
        bits = (bits << 6) | static_cast<unsigned>(digit);
        pending += 6;
        if (pending >= 8)
        {
            pending -= 8;
            output.push_back(static_cast<std::byte>((bits >> pending) & 255U));
        }
    }

    require(output.size() == length && (bits & ((1U << pending) - 1)) == 0 &&
                std::ranges::all_of(stored.last(padding),
                                    [](auto byte)
                                    {
                                        return byte == std::byte{'='};
                                    }),
            "Wrong encrypted Base64 padding");
    return output;
}
} // namespace

/// @brief Create a fresh salt and resolve its manifest credential.
package_protection::package_protection(const encryption& profile) : profile_{profile}
{
    if (enabled())
    {
        salt = checked(asset_crypto::fresh_salt());
        (void)cipher(profile_.default_key);
    }
}

/// @brief Read the candidate salt without trusting candidate routes.
package_protection::package_protection(const encryption& profile,
                                       std::span<const std::byte> manifest)
    : profile_{profile}
{
    if (enabled())
    {
        require(manifest.size() >= 168 + asset_crypto::trailer_bytes,
                "Truncated encrypted bundle manifest");
        const auto footer = manifest.last(asset_crypto::trailer_bytes);
        std::ranges::copy(footer.subspan(8, salt.size()), salt.begin());
    }
}

/// @brief Test whether the project opted into authenticated encryption.
bool package_protection::enabled() const noexcept
{
    return profile_.algorithm != asset_crypto::suite::none;
}

/// @brief Resolve and retain one derived key per credential version.
const asset_crypto::bundle_cipher& package_protection::cipher(asset_crypto::key_id id)
{
    if (const auto slot = keys_.find(id); slot != keys_.end())
    {
        return *slot->second;
    }

    const auto key = profile_.keys(id);
    require(bool(key), "Missing bundle encryption credential");
    auto derived = checked(asset_crypto::bundle_cipher::create(profile_.algorithm, *key, salt, id));
    return *keys_.emplace(id, std::move(derived)).first->second;
}

/// @brief Encrypt a chunk and append its full tag.
buffer package_protection::seal(std::span<const std::byte> source, asset_crypto::key_id id,
                                std::uint64_t counter)
{
    buffer output(source.begin(), source.end());
    output.reserve(source.size() + asset_crypto::tag_bytes);
    const auto proof = checked(cipher(id).seal(counter, {}, output));
    output.insert(output.end(), proof.begin(), proof.end());
    return output;
}

/// @brief Authenticate before comparing trusted input bytes.
void package_protection::verify(std::span<const std::byte> stored,
                                std::span<const std::byte> expected, asset_crypto::key_id id,
                                std::uint64_t counter)
{
    auto decoded = decode(stored, expected.size() + asset_crypto::tag_bytes);
    asset_crypto::tag proof{};
    std::ranges::copy(std::span(decoded).last(proof.size()), proof.begin());
    auto payload = std::span(decoded).first(expected.size());
    require(cipher(id).open(counter, {}, payload, proof).has_value(),
            "Bundle cryptography or authentication failure");
    require(std::ranges::equal(payload, expected), "Wrong authenticated bundle payload");
}

/// @brief Bind the complete manifest and footer to the default key.
void package_protection::sign(buffer& manifest)
{
    if (enabled())
    {
        const auto proof = checked(cipher(profile_.default_key).seal(0, manifest, {}));
        manifest.insert(manifest.end(), proof.begin(), proof.end());
    }
}

/// @brief Verify the manifest tag and return its authenticated prefix.
std::span<const std::byte> package_protection::authenticate(std::span<const std::byte> manifest)
{
    if (!enabled())
    {
        return manifest;
    }

    asset_crypto::tag proof{};
    std::ranges::copy(manifest.last(proof.size()), proof.begin());
    const auto metadata = manifest.first(manifest.size() - proof.size());
    require(cipher(profile_.default_key).open(0, metadata, {}, proof).has_value(),
            "Bundle cryptography or authentication failure");
    return metadata;
}
} // namespace atlas::asset_bundles::detail
