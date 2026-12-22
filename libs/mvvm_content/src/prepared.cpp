/** @file @brief Standalone ViewModel prepared document implementation. */
#include <atlas/mvvm_content/detail/prepared_definition.hpp>
#include <atlas/mvvm_content/detail/prepared_envelope.hpp>
#include <atlas/mvvm_content/prepared.hpp>

namespace atlas::mvvm_content::detail
{
/// @brief Check the entire writer before creating a checksummed publication.
prepared_bytes try_seal_prepared(binary<false>& payload, signature magic, std::uint16_t version)
{
    if (payload.error())
    {
        return prepared_bytes::failure(*payload.error());
    }

    if (payload.output.size() > max_prepared_bytes - prepared_header_size)
    {
        return prepared_bytes::failure(prepared_error{prepared_errc::byte_limit,
                                                      prepared_header_size,
                                                      max_prepared_bytes - prepared_header_size});
    }

    auto size = static_cast<std::uint32_t>(payload.output.size());
    auto integrity = prepared_checksum(payload.output);
    binary<false> header;
    header.raw(magic);
    header.fields(version, size, integrity);
    header.raw(payload.output);
    return prepared_bytes::success(std::move(header.output));
}
} // namespace atlas::mvvm_content::detail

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
    const auto record = try_read_prepared(bytes);
    if (const auto* source = record.value_if())
    {
        return mvvm::compile(*source);
    }

    const auto code = record.error_if()->code;
    if (code == prepared_errc::truncated || code == prepared_errc::byte_limit ||
        code == prepared_errc::extent)
    {
        throw std::invalid_argument("Invalid prepared ViewModel envelope size");
    }

    if (code == prepared_errc::version || code == prepared_errc::signature)
    {
        throw std::invalid_argument("Unsupported prepared ViewModel version");
    }

    throw std::invalid_argument("Trailing prepared ViewModel payload");
}

/// @brief Only return a definition after the whole record has been consumed.
prepared_read try_read_prepared(std::span<const std::byte> bytes)
{
    const auto payload = detail::open_prepared(bytes, magic, wire_version, 2);
    if (const auto* error = payload.error_if())
    {
        return prepared_read::failure(*error);
    }

    detail::binary<true> archive{payload};
    mvvm::definition definition;
    detail::prepared_definition(archive, definition, payload.value_if()->version >= 2);
    if (archive.error())
    {
        return prepared_read::failure(*archive.error());
    }

    if (!archive.exhausted())
    {
        return prepared_read::failure(
            prepared_error{prepared_errc::trailing, archive.position(), bytes.size()});
    }

    return prepared_read::success(std::move(definition));
}
} // namespace atlas::mvvm_content
