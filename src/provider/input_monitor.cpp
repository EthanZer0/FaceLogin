#include "fl/provider_input.hpp"
#include "fl/provider_thread.hpp"
#include <atomic>

namespace fl::provider
{
namespace
{
bool Reserved(int key)
{
    return key <= VK_XBUTTON2 || key == VK_TAB || key == VK_ESCAPE || key == VK_SHIFT || key == VK_CONTROL ||
           key == VK_MENU || key == VK_LSHIFT || key == VK_RSHIFT || key == VK_LCONTROL ||
           key == VK_RCONTROL || key == VK_LMENU || key == VK_RMENU || key == VK_LWIN || key == VK_RWIN ||
           key == VK_APPS;
}
bool SystemChord(const Keys &k)
{
    return k[VK_CONTROL] || k[VK_LCONTROL] || k[VK_RCONTROL] || k[VK_MENU] || k[VK_LMENU] || k[VK_RMENU] ||
           k[VK_LWIN] || k[VK_RWIN];
}
} // namespace
InputAction KeyTrigger::Observe(const Keys &keys, uint64_t now, bool active, bool mayStart, bool mayCancel)
{
    if (!active)
    {
        initialized_ = false;
        pending_ = 0;
        return InputAction::None;
    }
    if (!initialized_)
    {
        previous_ = keys;
        initialized_ = true;
        grace_ = now + 350;
        pending_ = 0;
        return InputAction::None;
    }
    const bool escape = keys[VK_ESCAPE] && !previous_[VK_ESCAPE];
    bool edge = false;
    for (int key = 1; key < 256; ++key)
        if (!Reserved(key) && keys[key] && !previous_[key])
            edge = true;
    previous_ = keys;
    if (escape)
    {
        pending_ = 0;
        return mayCancel ? InputAction::Cancel : InputAction::None;
    }
    if (!mayStart || SystemChord(keys))
    {
        pending_ = 0;
        return InputAction::None;
    }
    if (now < grace_)
        return InputAction::None;
    if (edge && !pending_)
        pending_ = now + 80;
    if (pending_ && now >= pending_)
    {
        pending_ = 0;
        return InputAction::Start;
    }
    return InputAction::None;
}
InputContext CheckInputContext(HWND owner)
{
    if (!owner || !IsWindow(owner))
        return {};
    HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input)
        return {};
    wchar_t active[256]{}, current[256]{};
    DWORD needed = 0;
    bool accessible = GetUserObjectInformationW(input, UOI_NAME, active, sizeof(active), &needed) &&
                      GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, current,
                                                sizeof(current), &needed);
    CloseDesktop(input);
    if (!accessible)
        return {};
    HWND foreground = GetForegroundWindow();
    DWORD pid = 0;
    if (foreground)
        GetWindowThreadProcessId(foreground, &pid);
    bool same = CompareStringOrdinal(active, -1, current, -1, TRUE) == CSTR_EQUAL;
    return {true, same && IsWindowVisible(owner) && foreground && pid == GetCurrentProcessId() &&
                      GetAncestor(foreground, GA_ROOT) == GetAncestor(owner, GA_ROOT)};
}
struct InputMonitor::State
{
    std::atomic_bool stopped = false;
    Handle wake{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
};
bool InputMonitor::Start(HWND owner, InputCallbacks callbacks, std::shared_ptr<void> lifetime)
{
    Stop();
    if (!owner || !IsWindow(owner))
        return false;
    auto state = std::make_shared<State>();
    if (!state->wake)
        return false;
    state_ = state;
    bool started = LaunchRetainedThread(
        [state, owner, callbacks = std::move(callbacks), lifetime = std::move(lifetime)] {
            KeyTrigger gate;
            InputContext previous{};
            bool first = true;
            while (!state->stopped)
            {
                auto context = CheckInputContext(owner);
                if (first || context.available != previous.available || context.active != previous.active)
                {
                    callbacks.context(context);
                    previous = context;
                    first = false;
                }
                auto [start, cancel] = callbacks.permissions();
                Keys keys{};
                if (context.active && (start || cancel))
                    for (int key = 1; key < 256; ++key)
                        keys[key] = (GetAsyncKeyState(key) & 0x8000) != 0;
                auto action =
                    gate.Observe(keys, GetTickCount64(), context.active && (start || cancel), start, cancel);
                if (action != InputAction::None && !state->stopped && CheckInputContext(owner).active)
                    callbacks.action(action);
                if (WaitForSingleObject(state->wake.get(), 40) == WAIT_OBJECT_0)
                    break;
            }
        });
    if (!started)
    {
        state_.reset();
        return false;
    }
    return true;
}
void InputMonitor::Stop()
{
    if (state_)
    {
        state_->stopped = true;
        SetEvent(state_->wake.get());
        state_.reset();
    }
}
} // namespace fl::provider
