#include "fl/provider_diagnostics.hpp"
#include <cstdio>
namespace fl::provider
{
void WriteLifecycleTrace(Json record) noexcept
{
    try
    {
        // Resolve from this DLL, not LogonUI.exe (whose directory is System32).
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&WriteLifecycleTrace), &module)) return;
        wchar_t buffer[32768];
        const auto size = GetModuleFileNameW(module, buffer, ARRAYSIZE(buffer));
        if (!size || size >= ARRAYSIZE(buffer)) return;
        auto path = std::filesystem::path(std::wstring(buffer, size)).parent_path() /
                    L"data" / L"private" / L"logs" / L"provider.jsonl";
        // Use the installed, protected data layout. Never create a directory in LogonUI.
        if (!std::filesystem::is_directory(path.parent_path())) return;
        Handle mutex(CreateMutexW(nullptr, FALSE, L"Global\\FaceLogin3.ProviderTrace.v1"));
        if (!mutex) return;
        const auto wait = WaitForSingleObject(mutex.get(), 0);
        if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) return;
        struct Unlock { HANDLE mutex; ~Unlock() { ReleaseMutex(mutex); } } unlock{mutex.get()};
        std::error_code ec;
        if (std::filesystem::exists(path, ec) && std::filesystem::file_size(path, ec) > 2 * 1024 * 1024)
        {
            auto previous = path; previous += L".1";
            std::filesystem::remove(previous, ec);
            std::filesystem::rename(path, previous, ec);
        }
        SYSTEMTIME utc; GetSystemTime(&utc);
        char timestamp[32];
        std::snprintf(timestamp, sizeof(timestamp), "%04u-%02u-%02uT%02u:%02u:%02uZ", utc.wYear, utc.wMonth,
                      utc.wDay, utc.wHour, utc.wMinute, utc.wSecond);
        record["timestamp"] = timestamp;
        auto text = record.dump() + '\n';
        Handle file(CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!file) return;
        DWORD written = 0;
        WriteFile(file.get(), text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    }
    catch (...) { /* Diagnostics must never affect LogonUI. */ }
}
} // namespace fl::provider
