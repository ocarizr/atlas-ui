/** @file @brief Shared native asset fixture with isolated storage and bounded acquisition. */
#pragma once
#include "../../../streaming/temporary_assets.hpp"
#include "asset_repository.hpp"
#include <gtest/gtest.h>
#include <thread>

namespace atlas::editor::tests
{
/// @brief Own isolated paths until all acquisitions and previews have drained.
class native_assets_test : public testing::Test
{
  protected:
    /// @brief Poll on the owner with a diagnostic deadline, without assuming worker timing.
    static bool finish(asset_repository& repository, inspection_issue* issue = nullptr)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (repository.busy() && std::chrono::steady_clock::now() < deadline)
        {
            if (repository.poll(issue))
            {
                return true;
            }

            std::this_thread::yield();
        }

        if (repository.busy())
        {
            ADD_FAILURE() << "Timed out collecting editor asset import";
        }

        return false;
    }

    streaming::tests::temporary_assets files; ///< Retire after joined services.
    jobs::job_system workers{2};              ///< One shared application worker pool.
    std::filesystem::path root = files.path().parent_path() / "content"; ///< Private origin.
};
} // namespace atlas::editor::tests
