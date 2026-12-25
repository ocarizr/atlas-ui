/** @file @brief Bounded pugixml output shared by checked XML serialization. */
#pragma once
#include <pugixml.hpp>
#include <string>

namespace atlas::mvvm_content::detail
{
/// @brief Check the byte budget before each pugixml output chunk.
class xml_writer final : public pugi::xml_writer
{
  public:
    bool exhausted = false; ///< No subsequent chunk can repair a truncated document.
    std::string text;       ///< Owned output bytes.
    std::size_t maximum;    ///< Caller-validated byte bound.

    explicit xml_writer(std::size_t limit) : maximum(limit)
    {
    } ///< No filesystem destination.

    void write(const void* data, std::size_t size) override
    {
        if (exhausted || size > maximum - text.size())
        {
            exhausted = true;
            return;
        }

        text.append(static_cast<const char*>(data), size);
    } ///< Enforce the output byte budget for every writer chunk.
};

} // namespace atlas::mvvm_content::detail
