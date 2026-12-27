/** @file @brief Decode externally provisioned bundle credentials without logging their bytes. */
#include <atlas/application/bundle_settings.hpp>

namespace atlas::application
{
/// @brief Decode a fixed-length credential into its exclusively owned buffer.
bool decode_bundle_key(std::string_view hex, asset_crypto::secret& key)
{
    if (hex.size() != 2 * key.bytes.size() ||
        hex.find_first_not_of("0123456789ABCDEFabcdef") != std::string_view::npos)
    {
        return false;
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

        return static_cast<unsigned>(character - 'A' + 10);
    };

    for (std::size_t index = 0; index < key.bytes.size(); ++index)
    {
        key.bytes[index] =
            static_cast<std::byte>((nibble(hex[2 * index]) << 4) | nibble(hex[2 * index + 1]));
    }

    return true;
}
} // namespace atlas::application
