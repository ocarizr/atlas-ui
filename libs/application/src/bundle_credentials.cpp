/** @file @brief Decode externally provisioned bundle credentials without logging their bytes. */
#include <atlas/application/bundle_settings.hpp>
#include <stdexcept>

namespace atlas::application
{
/// @brief Decode a fixed-length credential into its exclusively owned buffer.
void decode_bundle_key(std::string_view hex, asset_crypto::secret& key)
{
    if (hex.size() != 2 * key.bytes.size())
    {
        throw std::invalid_argument("A bundle credential requires 64 hexadecimal digits");
    }

    const auto nibble = [](char character) -> unsigned
    {
        if (character >= '0' && character <= '9')
        {
            return static_cast<unsigned>(character - '0');
        }

        if (character >= 'a' && character <= 'f')
        {
            return static_cast<unsigned>(character - 'a' + 10);
        }

        if (character >= 'A' && character <= 'F')
        {
            return static_cast<unsigned>(character - 'A' + 10);
        }

        throw std::invalid_argument("A bundle credential requires 64 hexadecimal digits");
    };

    for (std::size_t index = 0; index < key.bytes.size(); ++index)
    {
        key.bytes[index] =
            static_cast<std::byte>((nibble(hex[2 * index]) << 4) | nibble(hex[2 * index + 1]));
    }
}
} // namespace atlas::application
