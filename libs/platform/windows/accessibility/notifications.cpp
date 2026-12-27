/** @file @brief UIA property notifications after immutable owner publication, outside locks. */
#include "provider.hpp"
#include <array>
#include <wrl/client.h>

namespace atlas::accessibility_host::detail
{
namespace
{
/// @brief Construct a property-change payload with explicit COM ownership.
HRESULT property(const accessibility::node& source, PROPERTYID id, VARIANT& output)
{
    switch (id)
    {
        case UIA_BoundingRectanglePropertyId:
        {
            auto* array = SafeArrayCreateVector(VT_R8, 0, 4);
            if (!array)
            {
                return E_OUTOFMEMORY;
            }

            std::array values{source.bounds.x, source.bounds.y, source.bounds.width,
                              source.bounds.height};
            for (LONG i = 0; i < 4; ++i)
            {
                const auto status =
                    SafeArrayPutElement(array, &i, &values[static_cast<std::size_t>(i)]);
                if (FAILED(status))
                {
                    SafeArrayDestroy(array);
                    return status;
                }
            }

            output.parray = array;
            output.vt = VT_ARRAY | VT_R8;
            break;
        }
        case UIA_NamePropertyId:
        case UIA_HelpTextPropertyId:
        case UIA_ValueValuePropertyId:
        {
            const auto& content = id == UIA_NamePropertyId       ? source.name
                                  : id == UIA_HelpTextPropertyId ? source.description
                                                                 : source.value;
            const auto status = text(content, output.bstrVal);
            if (SUCCEEDED(status))
            {
                output.vt = VT_BSTR;
            }

            return status;
        }
        case UIA_RangeValueValuePropertyId:
            output.vt = VT_R8;
            output.dblVal = source.number;
            break;
        case UIA_ToggleToggleStatePropertyId:
            output.vt = VT_I4;
            output.lVal = source.checked ? ToggleState_On : ToggleState_Off;
            break;
        case UIA_IsEnabledPropertyId:
            output.vt = VT_BOOL;
            output.boolVal = source.enabled ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_IsOffscreenPropertyId:
            output.vt = VT_BOOL;
            output.boolVal = source.offscreen ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_SelectionItemIsSelectedPropertyId:
            output.vt = VT_BOOL;
            output.boolVal = source.selected ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        default:
            break;
    }

    return S_OK;
}
} // namespace

/// @brief Payload cleanup happens even if allocating a later property fails.
HRESULT notify_changes(IRawElementProviderSimple* child, const accessibility::node& old,
                       const accessibility::node& value)
{
    constexpr std::array properties{UIA_BoundingRectanglePropertyId,
                                    UIA_NamePropertyId,
                                    UIA_HelpTextPropertyId,
                                    UIA_ValueValuePropertyId,
                                    UIA_IsEnabledPropertyId,
                                    UIA_IsOffscreenPropertyId,
                                    UIA_SelectionItemIsSelectedPropertyId,
                                    UIA_ToggleToggleStatePropertyId,
                                    UIA_RangeValueValuePropertyId};
    const std::array changed{old.bounds != value.bounds,
                             old.name != value.name,
                             old.description != value.description,
                             old.value != value.value,
                             old.enabled != value.enabled,
                             old.offscreen != value.offscreen,
                             old.selected != value.selected,
                             old.checked != value.checked,
                             old.number != value.number};
    for (std::size_t i = 0; i < properties.size(); ++i)
    {
        if (!changed[i])
        {
            continue;
        }

        VARIANT before{}, after{};
        auto status = property(old, properties[i], before);
        if (SUCCEEDED(status))
        {
            status = property(value, properties[i], after);
        }

        if (SUCCEEDED(status))
        {
            UiaRaiseAutomationPropertyChangedEvent(child, properties[i], before, after);
        }

        VariantClear(&before);
        VariantClear(&after);
        if (FAILED(status))
        {
            return status;
        }
    }

    if (old.selected != value.selected && value.select)
    {
        UiaRaiseAutomationEvent(child, value.selected
                                           ? UIA_SelectionItem_ElementSelectedEventId
                                           : UIA_SelectionItem_ElementRemovedFromSelectionEventId);
    }

    return S_OK;
}
} // namespace atlas::accessibility_host::detail
