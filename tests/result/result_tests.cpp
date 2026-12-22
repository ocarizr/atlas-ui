/** @file @brief Result construction, ownership and propagation contracts. */
#include <atlas/result/result.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <utility>

namespace atlas::tests
{
namespace
{
/// @brief A conversion may fail even when moving an already constructed object is safe.
struct conversion
{
    /// @brief Conversion may unwind.
    explicit conversion(int) noexcept(false);
};

/// @brief Unreliable payload transfer must fail substitution.
struct unsafe_move
{
    /// @brief Transfer may unwind.
    unsafe_move(unsafe_move&&) noexcept(false);
};

/// @brief Destruction must be safe on both branches.
struct unsafe_cleanup
{
    /// @brief Cleanup may unwind.
    ~unsafe_cleanup() noexcept(false);
};

/// @brief Probe payload constraints.
template <class T, class E>
concept accepted = requires { typename result<T, E>; };

/// @brief Probe value construction.
template <class T>
concept from_integer = requires { T::success(1); };

/// @brief Probe failure construction.
template <class T>
concept error_from_integer = requires { T::failure(1); };

static_assert(accepted<conversion, int> && accepted<void, conversion>);
static_assert(from_integer<result<int, int>> && error_from_integer<result<void, int>>);
static_assert(!accepted<int&, int> && !accepted<void, void>);
static_assert(!accepted<unsafe_move, int> && !accepted<void, unsafe_move>);
static_assert(!accepted<unsafe_cleanup, int> && !accepted<int, unsafe_cleanup>);
static_assert(!from_integer<result<conversion, int>>);
static_assert(!error_from_integer<result<void, conversion>>);
static_assert(!from_integer<result<void, int>>);
static_assert(!std::is_default_constructible_v<result<int, int>>);
static_assert(!std::is_move_assignable_v<result<int, int>>);
static_assert(std::is_nothrow_move_constructible_v<result<std::unique_ptr<int>, int>>);
static_assert(!std::is_copy_constructible_v<result<std::unique_ptr<int>, int>>);
static_assert(noexcept(result<int, int>::success(1)) && noexcept(result<void, int>::failure(1)));

/// @brief Count release of a unique resource independently of moved-from object lifetimes.
struct owner
{
    int* releases; ///< Cleared on transfer.

    /// @brief Track one resource.
    explicit owner(int& count) noexcept : releases(&count)
    {
    }

    /// @brief Transfer the release obligation.
    owner(owner&& other) noexcept : releases(std::exchange(other.releases, nullptr))
    {
    }

    /// @brief Unique ownership.
    owner(const owner&) = delete;
    /// @brief No copying.
    owner& operator=(const owner&) = delete;
    /// @brief Move construction alone suffices.
    owner& operator=(owner&&) = delete;

    /// @brief Release once.
    ~owner() noexcept
    {
        if (releases)
        {
            ++*releases;
        }
    }
};

/// @brief Exercise both active alternatives with the same move-only type.
class result_lifetime : public ::testing::TestWithParam<bool>
{
};

/// @brief The source remains destructible and the destination owns exactly one release.
TEST_P(result_lifetime, transfers_only_active_payload)
{
    int releases = 0;
    {
        /// @brief Both alternatives own the same resource type.
        using outcome = result<owner, owner>;
        auto first = GetParam() ? outcome::success(releases) : outcome::failure(releases);
        const auto second = std::move(first);
        EXPECT_EQ(second.has_value(), GetParam());
        EXPECT_EQ(second.value_if() != nullptr, GetParam());
        EXPECT_EQ(second.error_if() != nullptr, !GetParam());
        // Moving a result explicitly preserves the source discriminator.
        // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
        EXPECT_EQ(first.has_value(), GetParam());
        EXPECT_EQ(releases, 0);
    }
    EXPECT_EQ(releases, 1);
}

INSTANTIATE_TEST_SUITE_P(branches, result_lifetime, ::testing::Bool());

/// @brief Pass an exclusive error through a void completion boundary.
result<void, std::unique_ptr<int>> finish(result<int, std::unique_ptr<int>> input) noexcept
{
    /// @brief The final stage has no value.
    using completion = result<void, std::unique_ptr<int>>;
    if (auto* error = input.error_if())
    {
        return completion::failure(std::move(*error));
    }

    return completion::success();
}

/// @brief Success has no error and propagation preserves exclusive error identity.
TEST(result_contract, propagates_move_only_failure)
{
    /// @brief The first stage produces a number.
    using step = result<int, std::unique_ptr<int>>;
    auto value = step::success(42);
    ASSERT_NE(value.value_if(), nullptr);
    EXPECT_EQ(*value.value_if(), 42);
    const auto done = finish(std::move(value));
    EXPECT_TRUE(done.has_value());
    EXPECT_EQ(done.error_if(), nullptr);
    auto cause = std::make_unique<int>(7);
    auto* identity = cause.get();
    const auto failed = finish(step::failure(std::move(cause)));
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_EQ(failed.error_if()->get(), identity);
}
} // namespace
} // namespace atlas::tests
