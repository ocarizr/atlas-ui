/** @file @brief Decode an opt-in shipping literal at runtime. */
#include <atlas/application/runtime_literal.hpp>
#include <bit>

namespace atlas::application::detail
{
/// @brief Read the encoded bytes at runtime even if the optimizer can see the caller.
std::string decode_literal(std::span<const std::uint8_t> encoded, std::uint32_t seed)
{
    const volatile std::uint8_t* stored = encoded.data();
    std::string text(encoded.size(), '\0');
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        const auto byte = static_cast<std::uint8_t>(stored[index] ^ literal_byte(seed));
        text[index] = std::bit_cast<char>(byte);
    }

    return text;
}
} // namespace atlas::application::detail
