/**
 * @file
 * @brief Behavioral coverage for temporary assets with isolated scenario ownership and cleanup.
 */

#pragma once

#include <filesystem>
#include <fstream>
#include <random>

namespace atlas::streaming::tests
{
/// @brief Scenario state for temporary assets, isolated per test and released through RAII.
class temporary_directory
{
  public:
    /// @brief Create an isolated temporary asset directory for this test.
    temporary_directory()
    {
        std::random_device random;
        std::error_code error;
        const auto base = std::filesystem::temp_directory_path(error);
        if (error)
        {
            return;
        }

        for (int attempt = 0; attempt < 16; ++attempt)
        {
            const auto name =
                "atlas_streaming_" + std::to_string(random()) + "_" + std::to_string(random());
            const auto candidate = base / name;
            if (std::filesystem::create_directory(candidate, error))
            {
                directory_ = candidate;
                return;
            }
        }
    }

    /// @brief Release temporary assets resources and complete its scoped cleanup.
    ~temporary_directory()
    {
        std::error_code error;
        if (!directory_.empty())
        {
            std::filesystem::remove_all(directory_, error);
        }
    }

    /// @brief Disable copy construction/assignment to preserve unique lifecycle ownership.
    temporary_directory(const temporary_directory&) = delete;
    /// @brief Disable copy construction/assignment to preserve unique lifecycle ownership.
    temporary_directory& operator=(const temporary_directory&) = delete;

    /// @brief Return this fixture's isolated temporary path.
    [[nodiscard]] std::filesystem::path path() const
    {
        return directory_.empty() ? std::filesystem::path{} : directory_ / "menu.bin";
    }

  private:
    /// @brief Scenario-owned directory used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    std::filesystem::path directory_;
};
} // namespace atlas::streaming::tests
