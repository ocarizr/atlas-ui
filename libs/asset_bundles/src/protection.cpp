/** @file @brief Verify encrypted build outputs without reusing an encryption counter. */
#include "protection.hpp"
#include "plan.hpp"
#include <algorithm>

namespace atlas::asset_bundles::detail
{
namespace
{
/// @brief Report provider failure without exposing keys or sensitive payloads.
constexpr bundle_error provider_failure{bundle_errc::protection,
                                        "Bundle cryptography or authentication failure"};

/// @brief Validate a canonical padded Base64 extent before opening it.
bundle_result<buffer> decode(std::span<const std::byte> stored, std::size_t length)
{
    if (!(stored.size() == encoded_size(length)))
    {
        return bundle_result<buffer>::failure(
            bundle_error{bundle_errc::verification, "Wrong encrypted Base64 extent"});
    }

    buffer output;
    output.reserve(length);
    const auto padding = (3 - length % 3) % 3;
    unsigned bits = 0;
    unsigned pending = 0;
    for (auto byte : stored.first(stored.size() - padding))
    {
        const auto digit = base64_alphabet.find(static_cast<char>(byte));
        if (!(digit != std::string_view::npos))
        {
            return bundle_result<buffer>::failure(
                bundle_error{bundle_errc::verification, "Wrong encrypted Base64 character"});
        }

        bits = (bits << 6) | static_cast<unsigned>(digit);
        pending += 6;
        if (pending >= 8)
        {
            pending -= 8;
            output.push_back(static_cast<std::byte>((bits >> pending) & 255U));
        }
    }

    if (!(output.size() == length && (bits & ((1U << pending) - 1)) == 0 &&
          std::ranges::all_of(stored.last(padding),
                              [](auto byte)
                              {
                                  return byte == std::byte{'='};
                              })))
    {
        return bundle_result<buffer>::failure(
            bundle_error{bundle_errc::verification, "Wrong encrypted Base64 padding"});
    }

    return bundle_result<buffer>::success(std::move(output));
}
} // namespace

/// @brief Create a fresh salt and resolve its manifest credential.
bundle_status package_protection::initialize()
{
    if (enabled())
    {
        auto fresh = asset_crypto::fresh_salt();
        if (!fresh.has_value())
        {
            return bundle_status::failure(provider_failure);
        }

        salt = *fresh.value_if();
        if (!cipher(profile_.default_key))
        {
            return bundle_status::failure(provider_failure);
        }
    }

    return bundle_status::success();
}

/// @brief Read the candidate salt without trusting candidate routes.
bundle_status package_protection::initialize(std::span<const std::byte> manifest)
{
    if (enabled())
    {
        if (!(manifest.size() >= 168 + asset_crypto::trailer_bytes))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::protection, "Truncated encrypted bundle manifest"});
        }

        const auto footer = manifest.last(asset_crypto::trailer_bytes);
        std::ranges::copy(footer.subspan(8, salt.size()), salt.begin());
    }

    return bundle_status::success();
}

/// @brief Test whether the project opted into authenticated encryption.
bool package_protection::enabled() const noexcept
{
    return profile_.algorithm != asset_crypto::suite::none;
}

/// @brief Resolve and retain one derived key per credential version.
const asset_crypto::bundle_cipher* package_protection::cipher(asset_crypto::key_id id)
{
    if (const auto slot = keys_.find(id); slot != keys_.end())
    {
        return slot->second.get();
    }

    const auto key = profile_.keys(id);
    if (!key)
    {
        return nullptr;
    }

    auto derived = asset_crypto::bundle_cipher::create(profile_.algorithm, *key, salt, id);
    if (!derived.has_value())
    {
        return nullptr;
    }

    return keys_.emplace(id, std::move(*derived.value_if())).first->second.get();
}

/// @brief Encrypt a chunk and append its full tag.
bundle_result<buffer> package_protection::seal(std::span<const std::byte> source,
                                               chunk_identity identity)
{
    buffer output(source.begin(), source.end());
    output.reserve(source.size() + asset_crypto::tag_bytes);
    const auto* active = cipher(identity.key);
    if (!active)
    {
        return bundle_result<buffer>::failure(provider_failure);
    }

    const auto sealed = active->seal(identity.counter, {}, output);
    if (!sealed.has_value())
    {
        return bundle_result<buffer>::failure(provider_failure);
    }

    const auto& proof = *sealed.value_if();
    output.insert(output.end(), proof.begin(), proof.end());
    return bundle_result<buffer>::success(std::move(output));
}

/// @brief Authenticate before comparing trusted input bytes.
bundle_status package_protection::verify(std::span<const std::byte> stored,
                                         std::span<const std::byte> expected,
                                         chunk_identity identity)
{
    auto opened = decode(stored, expected.size() + asset_crypto::tag_bytes);
    if (const auto* error = opened.error_if())
    {
        return bundle_status::failure(*error);
    }

    auto& decoded = *opened.value_if();
    asset_crypto::tag proof{};
    std::ranges::copy(std::span(decoded).last(proof.size()), proof.begin());
    auto payload = std::span(decoded).first(expected.size());
    const auto* active = cipher(identity.key);
    if (!(active && active->open(identity.counter, {}, payload, proof).has_value()))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::protection, "Bundle cryptography or authentication failure"});
    }

    if (!(std::ranges::equal(payload, expected)))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::protection, "Wrong authenticated bundle payload"});
    }

    return bundle_status::success();
}

/// @brief Bind the complete manifest and footer to the default key.
bundle_status package_protection::sign(buffer& manifest)
{
    if (enabled())
    {
        const auto* active = cipher(profile_.default_key);
        if (!active)
        {
            return bundle_status::failure(provider_failure);
        }

        const auto sealed = active->seal(0, manifest, {});
        if (!sealed.has_value())
        {
            return bundle_status::failure(provider_failure);
        }

        const auto& proof = *sealed.value_if();
        manifest.insert(manifest.end(), proof.begin(), proof.end());
    }

    return bundle_status::success();
}

/// @brief Verify the manifest tag and return its authenticated prefix.
bundle_status package_protection::authenticate(std::span<const std::byte> manifest)
{
    if (!enabled())
    {
        return bundle_status::success();
    }

    asset_crypto::tag proof{};
    if (!(manifest.size() >= proof.size()))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::protection, "Missing manifest proof"});
    }

    std::ranges::copy(manifest.last(proof.size()), proof.begin());
    const auto metadata = manifest.first(manifest.size() - proof.size());
    const auto* active = cipher(profile_.default_key);
    if (!(active && active->open(0, metadata, {}, proof).has_value()))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::protection, "Bundle cryptography or authentication failure"});
    }

    return bundle_status::success();
}
} // namespace atlas::asset_bundles::detail
