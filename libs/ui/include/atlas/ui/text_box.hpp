/**
 * @file
 * @brief Editable text authoring defaults and instance-local editing.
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

/// @brief Complete text appearance with default paragraph alignment.
struct text_box_style
{
    std::string family = "Segoe UI";                        ///< Requested face.
    std::string fallback = "Segoe UI";                      ///< Secondary installed face.
    float size = 16;                                        ///< Logical DIPs.
    std::uint32_t weight = 400;                             ///< OpenType weight.
    bool italic = false;                                    ///< Slanted face.
    bool underline = false;                                 ///< Underline every run.
    bool strike = false;                                    ///< Strike through every run.
    std::array<float, 4> color{1, 1, 1, 1};                 ///< Straight RGBA.
    paragraph_alignment alignment{};                        ///< Paragraph alignment.
    bool operator==(const text_box_style&) const = default; ///< Compare complete styles.
};

/// @brief Half-open UTF-8 byte interval, aligned to scalar boundaries.
struct text_run
{
    std::uint32_t start = 0;  ///< First styled byte.
    std::uint32_t length = 0; ///< Number of styled bytes.
    text_box_style style;     ///< Inline attributes, with alignment inherited from the paragraph.
    bool operator==(const text_run&) const = default; ///< Compare styled intervals.
};

/// @brief Layout of one LF-delimited paragraph.
struct paragraph_style
{
    paragraph_alignment alignment{};                         ///< Logical edge.
    float spacing = 0;                                       ///< Gap after this paragraph in DIPs.
    bool operator==(const paragraph_style&) const = default; ///< Compare geometry.
};

/// @brief Optional formatting layer over a text entry.
struct rich_text
{
    std::vector<text_run> runs{};              ///< Ordered overrides, gaps inherit the field style.
    std::vector<paragraph_style> paragraphs{}; ///< Empty for defaults or one per paragraph.
    bool operator==(const rich_text&) const = default; ///< Compare editable formatting.
};

/// @brief Immutable initial policy for each new text box.
struct text_box_options
{
    std::string value{};             ///< Initial UTF-8.
    std::string placeholder{};       ///< Hint shown only while empty.
    bool multiline = false;          ///< Accept line breaks.
    bool wrap = false;               ///< Wrap multiline paragraphs.
    bool read_only = false;          ///< Permit navigation and copy only.
    bool disabled = false;           ///< Exclude from input.
    text_box_style style{};          ///< Literal appearance.
    std::optional<rich_text> rich{}; ///< Present only for rich text boxes.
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
        return draft_.entry;
    } ///< Current committed scalars.

    const text_box_options& options() const
    {
        return options_;
    } ///< Original defaults.

    std::string_view font() const
    {
        return font_ ? std::string_view{*font_} : std::string_view{};
    } ///< Borrow streamed project bytes.

    const std::optional<rich_text>& formatting() const
    {
        return draft_.rich;
    } ///< Live formatting.

    const std::optional<rich_text>& display_formatting() const
    {
        return presentation().rich;
    } ///< Include transient preedit.

    const input::text_entry& display_entry() const
    {
        return presentation().entry;
    } ///< Display caret and selection.

    const std::optional<rich_text>& committed_formatting() const
    {
        return saved_.rich;
    } ///< Committed styles.

    bool
    format(const text_box_style& style); ///< Replace selected inline styles or set typing style.
    bool format_paragraph(paragraph_style style); ///< Update intersecting paragraphs.
    std::string_view display() const;             ///< Composition, draft or placeholder.
    bool insert(std::string_view value);          ///< Atomic paste or IME result.
    bool append(char32_t scalar);                 ///< One committed keyboard scalar.
    bool compose(std::string_view value);         ///< Replace preedit without touching history.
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
        return saved_.entry.value();
    } ///< Last accepted commit.
  private:
    bool editable() const
    {
        return !options_.disabled && !options_.read_only;
    } ///< Mutation policy.

    bool shortcut(input::key code, bool shift,
                  const input::text_clipboard& clipboard); ///< Apply a Control chord.

    /// @brief One coherent undo or composition state.
    struct snapshot
    {
        input::text_entry entry;                ///< Draft and selection.
        std::optional<rich_text> rich{};        ///< Matching formatting.
        std::optional<text_box_style> typing{}; ///< Explicit insertion override.
    };

    const snapshot& presentation() const
    {
        return preedit_ ? *preedit_ : draft_;
    } ///< Visible draft.

    snapshot replacement(input::text_entry next,
                         const text_box_options* pasted = nullptr) const; ///< Splice formatting.
    bool copy(const input::text_clipboard& clipboard) const;              ///< Transfer selection.
    bool paste(const input::text_clipboard& clipboard); ///< Prefer matching formatted data.
    bool publish(snapshot next);                        ///< Accept one undoable change.
    void restore(bool redo);                            ///< Transfer a snapshot between stacks.
    std::shared_ptr<const std::string> font_;           ///< Shared immutable project bytes.
    text_box_options options_;                          ///< Owned initial value and style.
    snapshot draft_;                                    ///< Current selection.
    snapshot saved_;                                    ///< Escape destination.
    std::optional<snapshot> preedit_;                   ///< Transient composition.
    std::vector<std::shared_ptr<const snapshot>> undo_, redo_; ///< Bounded snapshots.
    std::uint64_t edits_ = 0, commits_ = 0;                    ///< Observed by owning hosts.
};
} // namespace atlas::ui
