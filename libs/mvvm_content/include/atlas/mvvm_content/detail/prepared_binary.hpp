/**
 * @file
 * @brief Internal little-endian scalars and sequences shared by prepared content codecs.
 */
#pragma once
#include <algorithm>
#include <array>
#include <atlas/mvvm_content/prepared.hpp>
#include <bit>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <type_traits>
#include <utility>

namespace atlas::mvvm_content::detail
{
/// @brief Upper bound for a prepared content payload.
inline constexpr std::size_t max_prepared_bytes = std::size_t{16} * 1024 * 1024;

/// @brief An intact borrowed body with its verified encoding revision.
struct prepared_body
{
    std::span<const std::byte> bytes; ///< Suffix of the original envelope.
    std::uint16_t version;            ///< Confirmed supported wire version.
};

using prepared_payload = result<prepared_body, prepared_error>; ///< Verified envelope or failure.
inline constexpr std::size_t prepared_header_size = 14; ///< Signature, version, size, checksum.

/// @brief Move bounded chunks into or out of an owned, endian-explicit payload.
template <bool Reading> class binary
{
  public:
    static constexpr bool reading = Reading; ///< Compile-time codec direction.

    explicit binary(std::span<const std::byte> bytes = {}) : remaining_{bytes}
    {
    } ///< Borrow input on decode; start empty on encode.

    /// @brief Keep the envelope error or start reading immediately after the header.
    explicit binary(const prepared_payload& payload)
        requires Reading
    {
        if (const auto* data = payload.value_if())
        {
            remaining_ = data->bytes;
            position_ = prepared_header_size;
        }
        else
        {
            failure_ = *payload.error_if();
        }
    }

    [[nodiscard]] const std::optional<prepared_error>& error() const noexcept
    {
        return failure_;
    } ///< Retain only the first failure.

    [[nodiscard]] std::size_t position() const noexcept
    {
        return position_;
    } ///< Next absolute wire byte.

    /// @brief Retain a domain record violation at the current wire position.
    void reject() noexcept
    {
        fail(prepared_errc::invalid_record, position_, 0);
    }

    /// @brief Keep the entire payload within the v1 byte budget.
    void raw(std::span<std::byte> bytes)
    {
        if (failure_)
        {
            return;
        }

        if constexpr (Reading)
        {
            if (bytes.size() > remaining_.size())
            {
                return fail(prepared_errc::truncated, position_, remaining_.size());
            }

            std::ranges::copy(remaining_.first(bytes.size()), bytes.begin());
            remaining_ = remaining_.subspan(bytes.size());
        }
        else
        {
            if (bytes.size() > max_prepared_bytes - output.size())
            {
                return fail(prepared_errc::byte_limit, position_, max_prepared_bytes);
            }

            output.insert(output.end(), bytes.begin(), bytes.end());
        }

        position_ += bytes.size();
    }

    /// @brief Encode supported scalars without persisting native object layout.
    template <class T> void field(T& value)
    {
        if (failure_)
        {
            return;
        }

        const auto start = position_;
        if constexpr (std::is_same_v<T, bool>)
        {
            std::uint8_t byte = value ? 1 : 0;
            field(byte);
            if (byte > 1)
            {
                return fail(prepared_errc::invalid_boolean, start, 1);
            }

            value = byte != 0;
        }
        else if constexpr (std::is_floating_point_v<T>)
        {
            /// @brief Preserve IEEE binary32 and binary64 bits exactly.
            using bits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
            static_assert(std::numeric_limits<T>::is_iec559);
            auto encoded = std::bit_cast<bits>(value);
            field(encoded);
            value = std::bit_cast<T>(encoded);
            if (!std::isfinite(value))
            {
                return fail(prepared_errc::invalid_number, start, sizeof(T));
            }
        }
        else
        {
            integer(value);
        }
    }

    /// @brief Apply consecutive scalar fields in the documented wire order.
    template <class... T> void fields(T&... values)
    {
        (field(values), ...);
    }

    /// @brief Encode bounded UTF-8 text using a 32-bit byte count.
    void field(std::string& text)
    {
        const auto size = count(text.size(), 65536);
        if (failure_)
        {
            return;
        }

        const auto start = position_;
        if constexpr (Reading)
        {
            text.resize(size);
        }

        raw(std::as_writable_bytes(std::span{text}));
        if (const auto invalid = mvvm::invalid_text_byte(text))
        {
            fail(prepared_errc::invalid_text, start + *invalid, size);
        }
    }

    /// @brief Restrict byte-sized wire enums before casting into the authored vocabulary.
    template <class T> void choice(T& value, T last)
    {
        const auto start = position_;
        auto encoded = static_cast<std::uint8_t>(value);
        field(encoded);
        if (failure_)
        {
            return;
        }

        if (encoded > static_cast<std::uint8_t>(last))
        {
            return fail(prepared_errc::invalid_choice, start, static_cast<std::uint8_t>(last));
        }

        value = static_cast<T>(encoded);
    }

    /// @brief Encode ordered bounded records, checking their count before allocation.
    template <class T, class Codec>
    void sequence(std::vector<T>& items, std::size_t maximum, Codec codec)
    {
        const auto size = count(items.size(), maximum);
        if (failure_)
        {
            return;
        }

        if constexpr (Reading)
        {
            items.resize(size);
        }

        for (auto& item : items)
        {
            codec(*this, item);
            if (failure_)
            {
                return;
            }
        }
    }

    /// @brief Preserve the distinction between an absent record and explicit default values.
    template <class T, class Codec> void optional(std::optional<T>& item, Codec codec)
    {
        bool present = item.has_value();
        field(present);
        if (!failure_ && present)
        {
            if constexpr (Reading)
            {
                item.emplace();
            }

            if (item)
            {
                codec(*this, *item);
            }
        }
    }

    [[nodiscard]] bool exhausted() const noexcept
    {
        return !failure_ && remaining_.empty();
    } ///< Detect trailing data after the expected record.

    std::vector<std::byte> output; ///< Owned encoded bytes.

  private:
    /// @brief Later codec calls cannot obscure the first failed field.
    void fail(prepared_errc code, std::size_t offset, std::size_t limit) noexcept
    {
        if (!failure_)
        {
            failure_ = prepared_error{code, offset, limit};
        }
    }

    /// @brief Bound string and record counts before narrowing or reserving memory.
    std::uint32_t count(std::size_t size, std::size_t maximum)
    {
        const auto start = position_;
        if (size > maximum)
        {
            fail(prepared_errc::count_limit, start, maximum);
            return 0;
        }

        auto result = static_cast<std::uint32_t>(size);
        field(result);
        if (result > maximum || (Reading && result > remaining_.size()))
        {
            if (result > maximum)
            {
                fail(prepared_errc::count_limit, start, maximum);
            }
            else
            {
                fail(prepared_errc::truncated, position_, remaining_.size());
            }

            return 0;
        }

        return result;
    }

    /// @brief Use fixed-width byte order for arithmetic fields, including signed values.
    template <class T> void integer(T& value)
    {
        using unsigned_type = std::make_unsigned_t<T>; ///< Width-matched bits for shifts.
        auto bits = static_cast<std::uint64_t>(std::bit_cast<unsigned_type>(value));
        std::array<std::byte, sizeof(T)> bytes{};
        if constexpr (!Reading)
        {
            for (std::size_t index = 0; index < bytes.size(); ++index)
            {
                bytes.at(index) = static_cast<std::byte>((bits >> (index * 8)) & 255U);
            }
        }

        raw(bytes);
        if (failure_)
        {
            return;
        }

        if constexpr (Reading)
        {
            bits = 0;
            for (std::size_t index = 0; index < bytes.size(); ++index)
            {
                bits |= std::to_integer<std::uint64_t>(bytes.at(index)) << (index * 8);
            }

            value = std::bit_cast<T>(static_cast<unsigned_type>(bits));
        }
    }

    std::optional<prepared_error> failure_; ///< First wire error.
    std::size_t position_ = 0;              ///< Absolute offset of the next field.
    std::span<const std::byte> remaining_;  ///< Unconsumed input, empty for encoders.
};

} // namespace atlas::mvvm_content::detail
