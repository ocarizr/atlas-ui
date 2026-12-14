/**
 * @file
 * @brief Opt-in obfuscation for narrow C++ literals in shipping executables.
 */
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace atlas::application::detail
{
/// @brief Produce a reversible byte stream for obfuscation, without a secret key.
constexpr std::uint8_t literal_byte(std::uint32_t& state) noexcept
{
    state ^= state << 13U;
    state ^= state >> 17U;
    state ^= state << 5U;
    return static_cast<std::uint8_t>(state & 0xffU);
}

/// @brief Store only encoded bytes. The implicit trailing null is excluded.
template <std::size_t size>
consteval auto encode_literal(const char (&text)[size], std::uint32_t seed)
{
    std::array<std::uint8_t, size - 1> encoded{};
    for (std::size_t index = 0; index < encoded.size(); ++index)
    {
        encoded[index] = static_cast<std::uint8_t>(text[index]) ^ literal_byte(seed);
    }

    return encoded;
}

/// @brief Decode into owned text, preserving embedded nulls and UTF-8 bytes.
[[nodiscard]] std::string decode_literal(std::span<const std::uint8_t> encoded, std::uint32_t seed);
} // namespace atlas::application::detail

#if defined(ATLAS_OBFUSCATE_LITERALS)
/// @brief Decode a selected literal at its use site in an optimized shipping executable.
#define ATLAS_RUNTIME_LITERAL(text)                                                                \
    []                                                                                             \
    {                                                                                              \
        constexpr std::uint32_t seed = 0x9e3779b9U ^ __LINE__;                                     \
        static constexpr auto encoded = ::atlas::application::detail::encode_literal(text, seed);  \
        return ::atlas::application::detail::decode_literal(encoded, seed);                        \
    }()
#else
/// @brief Return ordinary owning text for development builds.
#define ATLAS_RUNTIME_LITERAL(text) std::string{(text), sizeof(text) - 1}
#endif
