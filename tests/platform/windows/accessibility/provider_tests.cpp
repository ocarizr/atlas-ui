/** @file @brief Native provider fixtures validate properties, actions, recycling and disconnect. */
#include "provider_fixture.hpp"
#include <algorithm>
#include <atlas/accessibility_host/adapter.hpp>
#include <chrono>
#include <gtest/gtest.h>
#include <thread>
#include <wrl/client.h>

namespace atlas::accessibility_host::tests
{
/// @brief Verify exposes names and advertises only supported patterns.
TEST_F(native_accessibility_test, ExposesNamesAndAdvertisesOnlySupportedPatterns)
{
    Microsoft::WRL::ComPtr<detail::provider> child;
    child.Attach(new detail::provider{endpoint, button.id});
    VARIANT name{};
    ASSERT_EQ(child->GetPropertyValue(UIA_NamePropertyId, &name), S_OK);
    EXPECT_EQ(name.vt, VT_BSTR);
    EXPECT_STREQ(name.bstrVal, L"Resume");
    VariantClear(&name);
    Microsoft::WRL::ComPtr<IUnknown> action;
    EXPECT_EQ(child->GetPatternProvider(UIA_InvokePatternId, &action), S_OK);
    EXPECT_NE(action.Get(), nullptr);
    action.Reset();
    EXPECT_EQ(child->GetPatternProvider(UIA_TextPatternId, &action), S_OK);
    EXPECT_EQ(action.Get(), nullptr);
}

/// @brief Empty text still exposes Value and reflects policy changes in later snapshots.
TEST_F(native_accessibility_test, TextBoxPublishesValueAndReadOnlyState)
{
    button.kind = accessibility::role::edit;
    button.invoke = false;
    button.read_only = false;
    ASSERT_TRUE(channel->publish({button}).has_value());
    Microsoft::WRL::ComPtr<detail::provider> field;
    field.Attach(new detail::provider{endpoint, button.id});
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_EQ(field->GetPatternProvider(UIA_ValuePatternId, &pattern), S_OK);
    ASSERT_NE(pattern.Get(), nullptr);
    BOOL policy = TRUE;
    ASSERT_EQ(field->get_IsReadOnly(&policy), S_OK);
    EXPECT_EQ(policy, FALSE);
    button.enabled = false;
    button.value = "東京🙂";
    ASSERT_TRUE(channel->publish({button}).has_value());
    ASSERT_EQ(field->get_IsReadOnly(&policy), S_OK);
    EXPECT_EQ(policy, TRUE);
    BSTR value = nullptr;
    ASSERT_EQ(field->get_Value(&value), S_OK);
    EXPECT_STREQ(value, L"東京🙂");
    SysFreeString(value);
}

/// @brief Verify native invoke queues and old providers cannot hit recycled controls.
TEST_F(native_accessibility_test, NativeInvokeQueuesAndOldProvidersCannotHitRecycledControls)
{
    Microsoft::WRL::ComPtr<detail::provider> child;
    child.Attach(new detail::provider{endpoint, button.id});
    EXPECT_EQ(child->Invoke(), S_OK);
    const auto admitted = channel->take_requests();
    ASSERT_TRUE(admitted.has_value());
    EXPECT_EQ(admitted.value_if()->size(), 1);
    ++button.id.generation;
    ASSERT_TRUE(channel->publish({button}).has_value());
    EXPECT_EQ(child->Invoke(), UIA_E_ELEMENTNOTAVAILABLE);
    const auto pending = channel->take_requests();
    ASSERT_TRUE(pending.has_value());
    EXPECT_TRUE(pending.value_if()->empty());
}

/// @brief Verify retained providers disconnect and reject null outputs.
TEST_F(native_accessibility_test, RetainedProvidersDisconnectAndRejectNullOutputs)
{
    Microsoft::WRL::ComPtr<detail::provider> child;
    child.Attach(new detail::provider{endpoint, button.id});
    EXPECT_EQ(child->GetPropertyValue(UIA_NamePropertyId, nullptr), E_POINTER);
    endpoint->connected.store(false);
    UiaRect area{};
    EXPECT_EQ(child->get_BoundingRectangle(&area), UIA_E_ELEMENTNOTAVAILABLE);
    EXPECT_EQ(child->SetFocus(), UIA_E_ELEMENTNOTAVAILABLE);
}

/// @brief Verify fragment navigation uses semantic parents.
TEST_F(native_accessibility_test, FragmentNavigationUsesSemanticParents)
{
    Microsoft::WRL::ComPtr<detail::provider> root;
    root.Attach(new detail::provider{endpoint});
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> child;
    ASSERT_EQ(root->Navigate(NavigateDirection_FirstChild, &child), S_OK);
    ASSERT_NE(child.Get(), nullptr);
    EXPECT_EQ(child->SetFocus(), S_OK);
    const auto admitted = channel->take_requests();
    ASSERT_TRUE(admitted.has_value());
    ASSERT_EQ(admitted.value_if()->size(), 1);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> parent;
    EXPECT_EQ(child->Navigate(NavigateDirection_Parent, &parent), S_OK);
    EXPECT_NE(parent.Get(), nullptr);
}

/// @brief Failed attachment keeps the channel and window available for a subsequent owner.
TEST_F(native_accessibility_test, RejectsMissingSourceWithoutAttaching)
{
    adapter rejected{target, {}};
    EXPECT_EQ(rejected.status(), adapter_status::missing_channel);
    EXPECT_EQ(rejected.notify(), adapter_status::missing_channel);
    const auto origin = rejected.coordinates();
    ASSERT_NE(origin.error_if(), nullptr);
    EXPECT_EQ(*origin.error_if(), adapter_status::missing_channel);
    adapter attached{target, channel};
    EXPECT_EQ(attached.status(), adapter_status::ready);
}

/// @brief Reject non-owner reads and dispatch before inspecting native resources.
TEST_F(native_accessibility_test, RejectsForeignDispatchWithoutChangingPublication)
{
    adapter host{target, channel};
    ASSERT_EQ(host.status(), adapter_status::ready);
    const auto prior = channel->read();
    std::thread other{[&]
                      {
                          EXPECT_EQ(host.notify(), adapter_status::wrong_thread);
                          const auto origin = host.coordinates();
                          ASSERT_NE(origin.error_if(), nullptr);
                          EXPECT_EQ(*origin.error_if(), adapter_status::wrong_thread);
                      }};
    other.join();
    EXPECT_EQ(prior, channel->read());
    EXPECT_EQ(host.notify(), adapter_status::ready);
}

/// @brief Conversion rejects malformed text before publishing a COM string.
TEST(accessibility_text_test, RejectsInvalidUtf8AndAcceptsEmptyText)
{
    BSTR output{};
    EXPECT_EQ(detail::text("\xff", output), E_INVALIDARG);
    EXPECT_EQ(output, nullptr);
    ASSERT_EQ(detail::text({}, output), S_OK);
    EXPECT_EQ(SysStringLen(output), 0U);
    SysFreeString(output);
}

/// @brief Verify adapter attaches publishes and restores native dispatch.
TEST_F(native_accessibility_test, AdapterAttachesPublishesAndRestoresNativeDispatch)
{
    const auto original = target.state();
    adapter host{target, channel};
    const auto coordinates = host.coordinates();
    ASSERT_TRUE(coordinates.has_value());
    EXPECT_GT(coordinates.value_if()->scale, 0);
    EXPECT_EQ(host.notify(), adapter_status::ready);
    button.focused = true;
    ASSERT_TRUE(channel->publish({button}).has_value());
    EXPECT_EQ(host.notify(), adapter_status::ready);
    EXPECT_EQ(target.state().width, original.width);
    ASSERT_TRUE(channel->close().has_value());
    EXPECT_EQ(host.notify(), adapter_status::ready);
}

/// @brief Bounds changes construct complete old/new COM arrays and retain the new snapshot.
TEST_F(native_accessibility_test, BoundsChangeNotificationPreservesPublishedCoordinates)
{
    adapter host{target, channel};
    EXPECT_EQ(host.notify(), adapter_status::ready);
    button.bounds = {12, 24, 48, 36};
    ASSERT_TRUE(channel->publish({button}).has_value());
    EXPECT_EQ(host.notify(), adapter_status::ready);
    Microsoft::WRL::ComPtr<detail::provider> child;
    child.Attach(new detail::provider{endpoint, button.id});
    UiaRect bounds{};
    ASSERT_EQ(child->get_BoundingRectangle(&bounds), S_OK);
    EXPECT_DOUBLE_EQ(bounds.left, 12);
    EXPECT_DOUBLE_EQ(bounds.top, 24);
    EXPECT_DOUBLE_EQ(bounds.width, 48);
    EXPECT_DOUBLE_EQ(bounds.height, 36);
}

/// @brief A real UIA client discovers the custom HWND fragment and queues its Invoke pattern.
TEST_F(native_accessibility_test, UiAutomationClientFindsAndInvokesThePublishedButton)
{
    adapter host{target, channel};
    std::atomic<HRESULT> result{E_PENDING};
    std::thread client(
        [&]
        {
            const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(initialized))
            {
                result.store(initialized);
                return;
            }

            HRESULT status = E_FAIL;
            {
                Microsoft::WRL::ComPtr<IUIAutomation2> automation;
                status = CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                                          IID_PPV_ARGS(automation.GetAddressOf()));
                if (SUCCEEDED(status))
                {
                    automation->put_ConnectionTimeout(1000);
                    automation->put_TransactionTimeout(1000);
                    Microsoft::WRL::ComPtr<IUIAutomationElement> root;
                    status = automation->ElementFromHandle(endpoint->window, &root);
                    if (SUCCEEDED(status))
                    {
                        VARIANT name{};
                        name.vt = VT_BSTR;
                        name.bstrVal = SysAllocString(L"Resume");
                        Microsoft::WRL::ComPtr<IUIAutomationCondition> condition;
                        status = automation->CreatePropertyCondition(UIA_NamePropertyId, name,
                                                                     &condition);
                        VariantClear(&name);
                        Microsoft::WRL::ComPtr<IUIAutomationElement> element;
                        if (SUCCEEDED(status))
                        {
                            status =
                                root->FindFirst(TreeScope_Descendants, condition.Get(), &element);
                        }

                        if (SUCCEEDED(status) && !element)
                        {
                            status = E_FAIL;
                        }

                        if (SUCCEEDED(status))
                        {
                            Microsoft::WRL::ComPtr<IUIAutomationInvokePattern> invoke;
                            status = element->GetCurrentPatternAs(
                                UIA_InvokePatternId, IID_PPV_ARGS(invoke.GetAddressOf()));
                            if (SUCCEEDED(status))
                            {
                                status = invoke->Invoke();
                            }
                        }
                    }
                }
            }
            CoUninitialize();
            result.store(status);
        });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (result.load() == E_PENDING && std::chrono::steady_clock::now() < deadline)
    {
        target.poll_events();
        EXPECT_TRUE(target.wait_for_events(1).ok());
    }

    EXPECT_NE(result.load(), E_PENDING) << "UIA client exceeded the diagnostic deadline";
    client.join();
    EXPECT_EQ(result.load(), S_OK);
    const auto pending = channel->take_requests();
    ASSERT_TRUE(pending.has_value());
    EXPECT_EQ(std::ranges::count(*pending.value_if(), accessibility::action::invoke,
                                 &accessibility::request::operation),
              1);
    for (const auto& request : *pending.value_if())
    {
        EXPECT_EQ(request.target, button.id);
        EXPECT_TRUE(request.operation == accessibility::action::invoke ||
                    request.operation == accessibility::action::focus);
    }
}
} // namespace atlas::accessibility_host::tests
