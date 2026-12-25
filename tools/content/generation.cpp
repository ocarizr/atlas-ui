/** @file @brief Offline generation I/O with same-directory staging and no in-place updates. */
#include "generation.hpp"
#include <algorithm>
#include <atlas/application/project_descriptor.hpp>
#include <chrono>
#include <fstream>

namespace atlas::content_tools
{
namespace fs = std::filesystem;

namespace
{
/// @brief Compare a complete existing directory, rejecting unexpected files and aliases.
bool same_generation(const fs::path& directory, std::span<const generation_file> files)
{
    std::error_code error;
    if (fs::symlink_status(directory, error).type() != fs::file_type::directory ||
        fs::canonical(directory, error) != directory || error)
    {
        return false;
    }

    std::size_t count = 0;
    for (fs::directory_iterator it{directory, error}; !error && it != fs::directory_iterator{};
         it.increment(error))
    {
        if (++count > files.size())
        {
            return false;
        }
    }

    if (error || count != files.size())
    {
        return false;
    }

    for (const auto& file : files)
    {
        const auto original = read_file(directory, file.name, file.bytes.size());
        if (!original || !std::ranges::equal(*original, file.bytes))
        {
            return false;
        }
    }

    return true;
}

/// @brief Own only a newly created private sibling, and remove only its intended files on exit.
class staging_directory
{
  public:
    /// @brief Reserve a private directory without reusing an existing path.
    staging_directory(const fs::path& parent, std::span<const generation_file> files)
        : files_{files}
    {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int attempt = 0; attempt < 64; ++attempt)
        {
            path =
                parent / (".atlas_stage_" + std::to_string(tick) + "_" + std::to_string(attempt));
            std::error_code error;
            if (fs::create_directory(path, error))
            {
                return;
            }
        }

        path.clear();
    }

    /// @brief Retire unpublished output after a failed build or a concurrent identical publish.
    ~staging_directory()
    {
        if (path.empty())
        {
            return;
        }

        std::error_code ignored;
        for (const auto& file : files_)
        {
            fs::remove(path / file.name, ignored);
        }

        fs::remove(path, ignored);
    }

    staging_directory(const staging_directory&) = delete;            ///< Own one staging directory.
    staging_directory& operator=(const staging_directory&) = delete; ///< Keep cleanup ownership.
    fs::path path; ///< Private sibling until rename transfers publication ownership.

  private:
    std::span<const generation_file> files_; ///< Names this run is authorized to clean up.
};
} // namespace

/// @brief Borrow a text view without allocating or changing the buffer.
std::string_view as_text(std::span<const std::byte> bytes)
{
    return {bytes.empty() ? "" : reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

/// @brief Use the ordinal suffix so the name is portable across filesystems.
std::string payload_name(assets::asset_id id)
{
    const auto formatted = assets::try_format_id(id);
    return formatted.has_value() ? formatted.value_if()->substr(33) + ".asset" : std::string{};
}

/// @brief Map supported compiler outputs to the writer's explicit representation.
asset_bundles::representation cooked_form(assets::asset_type type)
{
    using enum assets::asset_type;
    return assets::is_ui(type) || type == flow || type == view_model || type == palette
               ? asset_bundles::representation::prepared
               : asset_bundles::representation::original;
}

/// @brief Read the observed extent exactly and reject growth, truncation and path aliases.
std::optional<asset_bundles::buffer> read_file(const fs::path& directory, const fs::path& name,
                                               std::size_t limit)
{
    std::error_code error;
    const auto path = application::authorize_project_path(directory, directory / name);
    if (!path || fs::symlink_status(*path, error).type() != fs::file_type::regular || error)
    {
        return std::nullopt;
    }

    std::ifstream input{*path, std::ios::binary | std::ios::ate};
    const std::streamoff extent = input.tellg();
    if (extent < 0 || !input.seekg(0))
    {
        return std::nullopt;
    }

    if (static_cast<std::uintmax_t>(extent) > limit)
    {
        return std::nullopt;
    }

    asset_bundles::buffer bytes;
    bytes.resize(static_cast<std::size_t>(extent));
    if ((!bytes.empty() && !input.read(reinterpret_cast<char*>(bytes.data()),
                                       static_cast<std::streamsize>(bytes.size()))) ||
        input.peek() != std::ifstream::traits_type::eof() || input.bad())
    {
        return std::nullopt;
    }

    return bytes;
}

/// @brief Write to a fresh sibling and publish the entire directory in one filesystem rename.
bool publish(const fs::path& destination, std::span<const generation_file> files)
{
    std::error_code error;
    const auto absolute = fs::absolute(destination, error);
    if (error)
    {
        return false;
    }

    const auto parent = fs::canonical(absolute.parent_path(), error);
    if (error)
    {
        return false;
    }

    const auto output = application::authorize_project_path(parent, parent / absolute.filename());
    if (!output)
    {
        return false;
    }

    if (fs::exists(*output, error))
    {
        return same_generation(*output, files);
    }

    if (error)
    {
        return false;
    }

    staging_directory staged{parent, files};
    if (staged.path.empty())
    {
        return false;
    }

    for (const auto& file : files)
    {
        std::ofstream stream{staged.path / file.name, std::ios::binary};
        if (!file.bytes.empty())
        {
            stream.write(reinterpret_cast<const char*>(file.bytes.data()),
                         static_cast<std::streamsize>(file.bytes.size()));
        }

        stream.close();
        if (!stream)
        {
            return false;
        }
    }

    fs::rename(staged.path, *output, error);
    if (error)
    {
        return same_generation(*output, files);
    }

    staged.path.clear();
    return true;
}
} // namespace atlas::content_tools
