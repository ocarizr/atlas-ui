/**
 * @file
 * @brief Plain text authoring defaults and instance-local editing.
 */
#pragma once
#include <array>
#include <atlas/input/key.hpp>
#include <atlas/input/text_clipboard.hpp>
#include <atlas/input/text_entry.hpp>
#include <memory>
#include <vector>

namespace atlas::ui
{
/// @brief Paragraph position within the available width.
enum class paragraph_alignment : std::uint8_t
{
    start,  ///< Leading edge.
    center, ///< Center each line.
    end     ///< Trailing edge.
};

/// @brief Uniform style independent of the editable value.
struct text_box_style
{
    std::string family = "Segoe UI";        ///< Requested face.
    std::string fallback = "Segoe UI";      ///< Secondary installed face.
    float size = 16;                        ///< Logical DIPs.
    std::uint32_t weight = 400;             ///< OpenType weight.
    bool italic = false;                    ///< Slanted face.
    bool underline = false;                 ///< Underline every run.
    bool strike = false;                    ///< Strike through every run.
    std::array<float, 4> color{1, 1, 1, 1}; ///< Straight RGBA.
    paragraph_alignment alignment{};        ///< Paragraph alignment.
};

/// @brief Immutable initial policy for each new text box.
struct text_box_options
{
    std::string value{};       ///< Initial UTF-8.
    std::string placeholder{}; ///< Hint shown only while empty.
    bool multiline = false;    ///< Accept line breaks.
    bool wrap = false;         ///< Wrap multiline paragraphs.
    bool read_only = false;    ///< Permit navigation and copy only.
    bool disabled = false;     ///< Exclude from input.
    text_box_style style{};    ///< Literal appearance.
};

/// @brief Validate all authored data before replacing a live registration.
bool valid_text_box(const text_box_options& options);

/// @brief Owner-local selection, composition and bounded undo history.
class text_box
{
  public:
    explicit text_box(
        text_box_options options,
        std::shared_ptr<const std::string> font = {}); ///< Initialize from admitted defaults.

    const input::text_entry& entry() const
    {
        return draft_;
    } ///< Current committed scalars.

    const text_box_options& options() const
    {
        return options_;
    } ///< Original defaults.

    std::string_view font() const
    {
        return font_ ? std::string_view{*font_} : std::string_view{};
    } ///< Borrow streamed project bytes.

    std::string_view display() const;     ///< Composition, draft or placeholder.
    bool insert(std::string_view value);  ///< Atomic paste or IME result.
    bool append(char32_t scalar);         ///< One committed keyboard scalar.
    bool compose(std::string_view value); ///< Replace preedit without touching history.
    bool key(input::key code, bool shift = false, bool control = false,
             const input::text_clipboard& clipboard = {}); ///< True for consumed keys.
    void commit();                                         ///< Finish a focus transaction.

    std::uint64_t edits() const
    {
        return edits_;
    } ///< Monotonic change notification.

    std::uint64_t commits() const
    {
        return commits_;
    } ///< Monotonic commit notification.

    std::string_view committed() const
    {
        return saved_.value();
    } ///< Last accepted commit.
  private:
    bool editable() const
    {
        return !options_.disabled && !options_.read_only;
    } ///< Mutation policy.

    bool shortcut(input::key code, bool shift,
                  const input::text_clipboard& clipboard); ///< Apply a Control chord.
    bool publish(input::text_entry next);                  ///< Accept one undoable change.
    void restore(bool redo);                               ///< Transfer a snapshot between stacks.
    std::shared_ptr<const std::string> font_;              ///< Shared immutable project bytes.
    text_box_options options_;                             ///< Owned initial value and style.
    input::text_entry draft_;                              ///< Current selection.
    input::text_entry saved_;                              ///< Escape destination.
    std::optional<input::text_entry> preedit_;             ///< Transient composition.
    std::vector<input::text_entry> undo_, redo_;           ///< Bounded snapshots.
    std::uint64_t edits_ = 0, commits_ = 0;                ///< Observed by owning hosts.
};
} // namespace atlas::ui
