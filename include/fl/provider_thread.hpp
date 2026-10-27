#pragma once
#include "base.hpp"
#include <functional>
#include <memory>

namespace fl::provider
{
// Pins a DLL until all captures are destroyed, then exits the thread atomically.
bool LaunchRetainedThread(std::function<void()> work);
} // namespace fl::provider
