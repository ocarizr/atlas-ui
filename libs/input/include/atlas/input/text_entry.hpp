/**
 * @file
 * @brief Bounded committed-text editing independent of windows, widgets and navigation.
 */
#pragma once
#include <cstddef>
#include <string>
#include <string_view>

namespace atlas::input
{
/// @brief Logical editing motions in scalar order.
enum class text_motion : unsigned char
{
    left,  ///< Previous scalar or leading edge of selection.
    right, ///< Next scalar or trailing edge of selection.
    start, ///< Start of the draft.
    end    ///< End of the draft.
};

/// @brief Line-break policy for newly admitted text.
enum class text_lines : unsigned char
{
    single,  ///< Reject newline and other control characters.
    multiple ///< Admit tabs and line breaks; normalize CRLF and CR to LF.
};

/// @brief Admission outcome for an entire UTF-8 draft.
enum class text_status : unsigned char
{
    ok,                ///< The entire draft and its editing policy were accepted.
    invalid_capacity,  ///< A byte limit must be positive.
    capacity_exceeded, ///< The original UTF-8 source exceeds the requested bound.
    invalid_utf8,      ///< Invalid scalar, overlong encoding or incomplete byte sequence.
    invalid_control    ///< The line policy rejects a control character.
};

/// @brief Bounded UTF-8 draft with a scalar-aligned caret and selection.
class text_entry
{
  public:
    text_entry() = default; ///< Empty single-line draft bounded to 1024 bytes.

    /// @brief Construct an empty field with a statically verified capacity.
    template <std::size_t Capacity>
        requires(Capacity > 0)
    [[nodiscard]] static text_entry bounded(text_lines lines = text_lines::single)
    {
        return text_entry{Capacity, lines};
    }

    /// @brief Admit a replacement with the existing byte and line policy.
    [[nodiscard]] text_status begin(std::string_view value);
    /// @brief Publish a new policy and value together after checking the entire input.
    [[nodiscard]] text_status begin(std::string_view value, std::size_t max_bytes,
                                    text_lines lines);
    void clear() noexcept;        ///< Reset value and selection while retaining the field policy.
    bool append(char32_t scalar); ///< Insert at the caret or replace the current selection.
    void backspace();             ///< Delete the selection or preceding scalar.
    void erase();                 ///< Delete the selection or following scalar.
    void move(text_motion motion, bool extend = false) noexcept; ///< Move or extend selection.
    void select_all() noexcept;                                  ///< Select the entire draft.
    bool replace_selection(std::string_view text); ///< Validate paste before modifying the draft.
    std::size_t caret() const noexcept;            ///< Scalar-aligned UTF-8 byte offset.
    std::string_view selection() const noexcept;   ///< Borrow the selected UTF-8 range.
    std::string_view value() const noexcept;       ///< Borrow while no edit operation runs.
  private:
    /// @brief The caller has established positive capacity.
    text_entry(std::size_t max_bytes, text_lines lines) : max_bytes_{max_bytes}, lines_{lines}
    {
    }

    bool replace(std::string_view valid_text); ///< Apply a validated insertion within capacity.
    std::size_t max_bytes_ = 1024; ///< Hard bound, including complete multibyte sequences.
    text_lines lines_ =
        text_lines::single;  ///< Retain the same admission policy for paste and reset.
    std::string text_;       ///< Owned local draft; never aliases authored source values.
    std::size_t caret_ = 0;  ///< Trailing endpoint of the active selection.
    std::size_t anchor_ = 0; ///< Fixed endpoint while extending the selection.
};
} // namespace atlas::input
