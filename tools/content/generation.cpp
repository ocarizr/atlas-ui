/** @file @brief Offline generation I/O with same-directory staging and no in-place updates. */
#include "generation.hpp"
#include <algorithm>
#include <atlas/application/project_descriptor.hpp>
#include <chrono>
#include <fstream>
#include <stdexcept>

namespace atlas::content_tools
{
namespace fs = std::filesystem;

namespace
{
/// @brief Compare a complete existing directory, rejecting unexpected files and aliases.
void require_same(const fs::path& directory, std::span<const generation_file> files)
{
    if (fs::symlink_status(directory).type() != fs::file_type::directory ||
        fs::canonical(directory) != directory ||
        std::distance(fs::directory_iterator{directory}, fs::directory_iterator{}) !=
            static_cast<std::ptrdiff_t>(files.size()))
    {
        throw std::invalid_argument("Output exists and is not the same content generation");
    }

    for (const auto& file : files)
    {
        if (!std::ranges::equal(read_file(directory, file.name, file.bytes.size()), file.bytes))
        {
            throw std::invalid_argument("Output exists with different contents: " + file.name);
        }
    }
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
            if (fs::create_directory(path))
            {
                return;
            }
        }

        throw std::runtime_error("Cannot reserve a staging directory");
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
    return assets::format_id(id).substr(33) + ".asset";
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
asset_bundles::buffer read_file(const fs::path& directory, const fs::path& name, std::size_t limit)
{
    const auto utf8 = name.u8string();
    const std::string label{utf8.begin(), utf8.end()};
    const auto path = application::authorize_project_path(directory, directory / name);
    if (fs::symlink_status(path).type() != fs::file_type::regular)
    {
        throw std::invalid_argument("Expected a regular generation file: " + label);
    }

    std::ifstream input{path, std::ios::binary | std::ios::ate};
    const std::streamoff extent = input.tellg();
    if (extent < 0 || !input.seekg(0))
    {
        throw std::runtime_error("Cannot open generation file: " + label);
    }

    if (static_cast<std::uintmax_t>(extent) > limit)
    {
        throw std::length_error("Generation file exceeds its byte budget: " + label);
    }

    asset_bundles::buffer bytes;
    bytes.resize(static_cast<std::size_t>(extent));
    if ((!bytes.empty() && !input.read(reinterpret_cast<char*>(bytes.data()),
                                       static_cast<std::streamsize>(bytes.size()))) ||
        input.peek() != std::ifstream::traits_type::eof() || input.bad())
    {
        throw std::runtime_error("Cannot read complete generation file: " + label);
    }

    return bytes;
}

/// @brief Write to a fresh sibling and publish the entire directory in one filesystem rename.
void publish(const fs::path& destination, std::span<const generation_file> files)
{
    const auto absolute = fs::absolute(destination);
    const auto parent = fs::canonical(absolute.parent_path());
    const auto output = application::authorize_project_path(parent, parent / absolute.filename());
    if (fs::exists(output))
    {
        require_same(output, files);
        return;
    }

    staging_directory staged{parent, files};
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
            throw std::runtime_error("Cannot write generation file: " + file.name);
        }
    }

    std::error_code failure;
    fs::rename(staged.path, output, failure);
    if (failure)
    {
        if (!fs::exists(output))
        {
            throw fs::filesystem_error("Cannot publish content generation", output, failure);
        }

        require_same(output, files);
        return;
    }

    staged.path.clear();
}
} // namespace atlas::content_tools
