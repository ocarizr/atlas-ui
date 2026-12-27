/** @file @brief Structured logging, category admission and bounded producer/backend lifecycle. */
#include "logging_state.hpp"

#include <algorithm>
#include <limits>
#include <new>

namespace atlas::diagnostics
{
/// @brief Reject invalid limits and ambiguous category overrides before backend startup.
bool validate(const logging_options& options) noexcept
{
    if (options.level > log_level::off || !options.queue_capacity || !options.max_categories ||
        options.queue_capacity >
            std::numeric_limits<std::ptrdiff_t>::max() / sizeof(detail::message) ||
        !options.max_message_bytes || options.category_levels.size() > options.max_categories ||
        (options.rotation_bytes && !options.retained_files))
    {
        return false;
    }

    for (std::size_t index = 0; index < options.category_levels.size(); ++index)
    {
        const auto& [name, level] = options.category_levels[index];
        if (name.empty() || name.size() > 256 || level > log_level::off)
        {
            return false;
        }

        for (std::size_t previous = 0; previous < index; ++previous)
        {
            if (options.category_levels[previous].first == name)
            {
                return false;
            }
        }
    }

    return true;
}

/// @brief C11 thread creation reports startup refusal without unwinding the caller.
logger::impl::impl(logging_options configuration, std::shared_ptr<log_output> destination)
    : options{std::move(configuration)}, output{std::move(destination)}
{
    if (!validate(options) || (options.rotation_bytes && (!output || !output->supports_rotation())))
    {
        return;
    }

    accepting = true;
    if (options.asynchronous)
    {
        ring.reset(new (std::nothrow) detail::message[options.queue_capacity]);
        const auto run = [](void* context) noexcept
        {
            static_cast<impl*>(context)->consume();
            return 0;
        };
        if (!ring || thrd_create(&worker, run, this) != thrd_success)
        {
            accepting = false;
            return;
        }
    }
}

/// @brief Avoid recursive destruction even for unusually large category limits.
void logger::impl::release_storage() noexcept
{
    ring.reset();
    while (categories)
    {
        auto current = std::move(categories);
        categories = std::move(current->next);
    }
}

/// @brief Keep the internal diagnostics name usable independently of the user category limit.
bool logger::impl::admit_category(std::string_view name) noexcept
{
    if (name == "diagnostics")
    {
        return true;
    }

    for (auto* item = categories.get(); item; item = item->next.get())
    {
        if (name == std::string_view{item->bytes, item->size})
        {
            return true;
        }
    }

    if (category_count >= options.max_categories)
    {
        return false;
    }

    std::unique_ptr<detail::category> added{new (std::nothrow) detail::category};
    if (!added)
    {
        return false;
    }

    std::copy(name.begin(), name.end(), added->bytes);
    added->size = name.size();
    added->next = std::move(categories);
    categories = std::move(added);
    ++category_count;
    return true;
}

/// @brief Build an independent backend whose initialization outcome is observable through valid().
logger::logger(logging_options options, std::shared_ptr<log_output> output)
    : impl_{new(std::nothrow) impl{std::move(options), std::move(output)}}
{
    if (impl_ && !impl_->accepting)
    {
        impl_.reset();
    }
}

/// @brief Join the backend before destroying shared state.
logger::~logger()
{
    shutdown();
}

/// @brief Detect initialization failure before accepting any records.
bool logger::valid() const noexcept
{
    return impl_ != nullptr;
}

/// @brief Check immutable thresholds without touching write statistics.
bool logger::enabled(log_level level, std::string_view category) const noexcept
{
    if (!valid() || level >= log_level::off || category.empty() || category.size() > 256)
    {
        return false;
    }

    for (const auto& [name, minimum] : impl_->options.category_levels)
    {
        if (category == name)
        {
            return level >= minimum;
        }
    }

    return level >= impl_->options.level;
}

/// @brief Own the new record before evicting anything from a full ring.
bool logger::write(log_level level, std::string_view category, std::string_view message) noexcept
{
    if (!valid())
    {
        return false;
    }

    if (detail::inside_output())
    {
        ++impl_->errors;
        return false;
    }

    const std::lock_guard lock{impl_->admission};
    if (!impl_->accepting)
    {
        return false;
    }

    if (impl_->flushing)
    {
        ++impl_->dropped;
        return false;
    }

    if (level > log_level::off || category.empty() || category.size() > 256 ||
        message.size() > impl_->options.max_message_bytes)
    {
        ++impl_->errors;
        return false;
    }

    if (!enabled(level, category))
    {
        ++impl_->filtered;
        return false;
    }

    detail::message record;
    if (!record.assign(level, category, message) || !impl_->admit_category(category))
    {
        ++impl_->errors;
        return false;
    }

    ++impl_->submitted;
    if (!impl_->ring)
    {
        impl_->deliver(record);
        return true;
    }

    const auto capacity = impl_->options.queue_capacity;
    impl_->ring[(impl_->head + impl_->size) % capacity] = std::move(record);
    if (impl_->size == capacity)
    {
        impl_->head = (impl_->head + 1) % capacity;
        ++impl_->dropped;
    }
    else
    {
        ++impl_->size;
    }

    impl_->pending.notify_one();
    return true;
}

/// @brief Release admission before each potentially blocking destination call.
void logger::impl::consume() noexcept
{
    std::unique_lock lock{admission};
    for (;;)
    {
        pending.wait(lock,
                     [this]
                     {
                         return size || flushing;
                     });
        if (size)
        {
            auto record = std::move(ring[head]);
            head = (head + 1) % options.queue_capacity;
            --size;
            lock.unlock();
            deliver(record);
            lock.lock();
            continue;
        }

        lock.unlock();
        flush_output();
        lock.lock();
        flushing = false;
        drained.notify_one();
        if (!accepting)
        {
            return;
        }
    }
}

/// @brief Flush outside the admission mutex. Shutdown also closes admission and joins.
bool logger::impl::drain(bool stop) noexcept
{
    if (detail::inside_output(stop ? this : nullptr))
    {
        ++errors;
        return false;
    }

    const std::lock_guard control{lifecycle};
    std::unique_lock lock{admission};
    if (!accepting)
    {
        return true;
    }

    const auto before = errors.load();
    accepting = !stop;
    flushing = true;
    if (ring)
    {
        pending.notify_one();
        drained.wait(lock,
                     [this]
                     {
                         return !flushing;
                     });
        if (stop)
        {
            lock.unlock();
            if (thrd_join(worker, nullptr) != thrd_success)
            {
                ++errors;
            }
        }
    }
    else
    {
        lock.unlock();
        flush_output();
        lock.lock();
        flushing = false;
    }

    if (stop)
    {
        release_storage();
    }

    return errors.load() == before;
}

/// @brief Wait for the configured delivery path to finish earlier admitted work.
bool logger::flush() noexcept
{
    return valid() && impl_->drain(false);
}

/// @brief The final barrier stops producers and releases the worker.
void logger::shutdown() noexcept
{
    if (valid())
    {
        (void)impl_->drain(true);
    }
}

/// @brief Atomic counters also allow observation during an output callback.
log_statistics logger::statistics() const noexcept
{
    if (!valid())
    {
        return {0, 0, 0, 0, 1};
    }

    return {impl_->submitted.load(), impl_->filtered.load(), impl_->written.load(),
            impl_->dropped.load(), impl_->errors.load()};
}
} // namespace atlas::diagnostics
