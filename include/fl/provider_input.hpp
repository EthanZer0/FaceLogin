#pragma once
#include "base.hpp"
#include <array>
#include <functional>
#include <memory>

namespace fl::provider
{
using Keys = std::array<bool, 256>;
enum class InputAction
{
    None,
    Start,
    Cancel
};
class KeyTrigger
{
    Keys previous_{};
    bool initialized_ = false;
    uint64_t grace_ = 0, pending_ = 0;

  public:
    InputAction Observe(const Keys &keys, uint64_t now, bool active, bool mayStart, bool mayCancel);
};
struct InputContext
{
    bool available = false, active = false;
};
InputContext CheckInputContext(HWND owner);
struct InputCallbacks
{
    std::function<std::pair<bool, bool>()> permissions;
    std::function<void(InputAction)> action;
    std::function<void(InputContext)> context;
};
class InputMonitor
{
    struct State;
    std::shared_ptr<State> state_;

  public:
    ~InputMonitor()
    {
        Stop();
    }
    bool Start(HWND owner, InputCallbacks callbacks, std::shared_ptr<void> lifetime);
    void Stop();
};
} // namespace fl::provider
