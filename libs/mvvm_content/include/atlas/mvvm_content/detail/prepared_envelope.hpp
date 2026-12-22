/**
 * @file
 * @brief Version and integrity envelope shared by prepared document formats.
 */
#pragma once
#include <atlas/mvvm_content/detail/prepared_binary.hpp>
#include <stdexcept>

namespace atlas::mvvm_content::detail
{
using signature = std::array<std::byte, 4>; ///< Standalone prepared document kind.

/// @brief Detect accidental payload corruption before admitting decoded records.
inline std::uint32_t prepared_checksum(std::span<const std::byte> bytes) noexcept
{
    std::uint32_t value = 2166136261U;
    for (auto byte : bytes)
    {
        value = (value ^ std::to_integer<std::uint32_t>(byte)) * 16777619U;
    }

    return value;
}

using prepared_bytes = result<std::vector<std::byte>, prepared_error>; ///< Complete wire envelope.

/// @brief Refuse to publish an incomplete archive or one exceeding the total byte budget.
prepared_bytes try_seal_prepared(binary<false>& payload, signature magic, std::uint16_t version);

/// @brief Preserve the vector-returning encoder contract for established callers.
inline std::vector<std::byte> seal_prepared(binary<false>& payload, signature magic,
                                            std::uint16_t version)
{
    auto sealed = try_seal_prepared(payload, magic, version);
    if (!sealed.has_value())
    {
        throw std::length_error("Prepared content exceeds its byte budget");
    }

    return std::move(*sealed.value_if());
}

/// @brief Require a complete matching, intact envelope before interpreting its byte payload.
inline prepared_payload open_prepared(std::span<const std::byte> bytes, signature magic,
                                      std::uint16_t version, std::uint16_t latest = 0) noexcept
{
    if (bytes.size() < prepared_header_size)
    {
        return prepared_payload::failure(
            prepared_error{prepared_errc::truncated, bytes.size(), prepared_header_size});
    }

    if (bytes.size() > max_prepared_bytes)
    {
        return prepared_payload::failure(
            prepared_error{prepared_errc::byte_limit, 0, max_prepared_bytes});
    }

    binary<true> header{bytes.first(prepared_header_size)};
    signature actual{};
    std::uint16_t encoded_version = 0;
    std::uint32_t size = 0;
    std::uint32_t integrity = 0;
    header.raw(actual);
    header.fields(encoded_version, size, integrity);
    if (actual != magic)
    {
        return prepared_payload::failure(prepared_error{prepared_errc::signature, 0, magic.size()});
    }

    const auto maximum = latest ? latest : version;
    if (encoded_version < version || encoded_version > maximum)
    {
        return prepared_payload::failure(prepared_error{prepared_errc::version, 4, maximum});
    }

    const auto payload = bytes.subspan(prepared_header_size);
    if (size != payload.size())
    {
        return prepared_payload::failure(prepared_error{prepared_errc::extent, 6, payload.size()});
    }

    if (integrity != prepared_checksum(payload))
    {
        return prepared_payload::failure(
            prepared_error{prepared_errc::checksum, 10, payload.size()});
    }

    return prepared_payload::success(prepared_body{payload, encoded_version});
}
} // namespace atlas::mvvm_content::detail
