/** @file @brief Standalone ViewModel prepared document implementation. */
#include <atlas/mvvm_content/detail/prepared_definition.hpp>
#include <atlas/mvvm_content/detail/prepared_envelope.hpp>
#include <atlas/mvvm_content/prepared.hpp>

namespace atlas::mvvm_content
{
namespace
{
/// @brief Distinguish standalone ViewModel records from UI records.
constexpr detail::signature magic{std::byte{'A'}, std::byte{'V'}, std::byte{'M'}, std::byte{'P'}};
constexpr std::uint16_t wire_version = 1; ///< Prepared ViewModel schema v1.
} // namespace

/// @brief Validate the same authored schema as XML and generated factories.
std::vector<std::byte> encode_prepared(const mvvm::definition& source)
{
    (void)mvvm::compile(source);
    auto copy = source;
    detail::binary<false> archive;
    detail::prepared_definition(archive, copy, !source.collections.empty());
    return detail::seal_prepared(archive, magic,
                                 source.collections.empty() ? wire_version : std::uint16_t{2});
}

/// @brief Publish only complete, validated definitions through normal MVVM compilation.
mvvm::schema decode_prepared(std::span<const std::byte> bytes)
{
    if (bytes.size() < detail::prepared_header_size)
    {
        throw std::invalid_argument("Invalid prepared ViewModel envelope size");
    }

    const auto version = static_cast<std::uint16_t>(std::to_integer<unsigned>(bytes[4]) |
                                                    (std::to_integer<unsigned>(bytes[5]) << 8U));
    if (version != wire_version && version != 2)
    {
        throw std::invalid_argument("Unsupported prepared ViewModel version");
    }

    detail::binary<true> archive{detail::open_prepared(bytes, magic, version)};
    mvvm::definition source;
    detail::prepared_definition(archive, source, version >= 2);
    if (!archive.exhausted())
    {
        throw std::invalid_argument("Trailing prepared ViewModel payload");
    }

    return mvvm::compile(source);
}
} // namespace atlas::mvvm_content
