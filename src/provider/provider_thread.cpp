#include "fl/provider_thread.hpp"
namespace fl::provider
{
namespace
{
struct Work
{
    HMODULE pin = nullptr;
    std::function<void()> run;
};
DWORD WINAPI ThreadMain(void *raw)
{
    HMODULE pin = static_cast<Work *>(raw)->pin;
    {
        std::unique_ptr<Work> work(static_cast<Work *>(raw));
        try
        {
            work->run();
        }
        catch (...)
        {
        }
    }
    if (pin)
        FreeLibraryAndExitThread(pin, 0);
    return 0;
}
} // namespace
bool LaunchRetainedThread(std::function<void()> callback)
{
    HMODULE pin = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&ThreadMain),
                            &pin))
        return false;
    if (pin == GetModuleHandleW(nullptr))
        pin = nullptr; // Unit-test executable cannot be unloaded.
    std::unique_ptr<Work> work;
    try
    {
        work = std::make_unique<Work>();
        work->pin = pin;
        work->run = std::move(callback);
    }
    catch (...)
    {
        if (pin)
            FreeLibrary(pin);
        return false;
    }
    HANDLE thread = CreateThread(nullptr, 0, ThreadMain, work.get(), 0, nullptr);
    if (!thread)
    {
        if (pin)
            FreeLibrary(pin);
        return false;
    }
    work.release();
    CloseHandle(thread);
    return true;
}
} // namespace fl::provider
