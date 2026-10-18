#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <span>
#include <stdexcept>
#include <filesystem>
#include <fstream>
#include <utility>
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
namespace fl
{
using Json = nlohmann::json;
inline constexpr wchar_t ServiceName[] = L"FaceLoginBroker3";
inline constexpr wchar_t AuthPipe[] = L"\\\\.\\pipe\\FaceLogin3.Auth";
inline constexpr wchar_t ManagementPipe[] = L"\\\\.\\pipe\\FaceLogin3.Management";
inline constexpr wchar_t ProviderGuidText[] = L"{CA82F593-3B1A-4F3E-B5E0-626A30300001}";
inline constexpr GUID ProviderGuid{
    0xca82f593, 0x3b1a, 0x4f3e, {0xb5, 0xe0, 0x62, 0x6a, 0x30, 0x30, 0x00, 0x01}};
inline void Check(bool value, const char *operation)
{
    if (!value)
        throw std::runtime_error(std::string(operation) + ": " + std::to_string(GetLastError()));
}
class Handle
{
    HANDLE value_ = nullptr;

  public:
    Handle() = default;
    explicit Handle(HANDLE h) : value_(h) {}
    ~Handle()
    {
        reset();
    }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    Handle(Handle &&h) noexcept : value_(h.release()) {}
    Handle &operator=(Handle &&h) noexcept
    {
        reset(h.release());
        return *this;
    }
    HANDLE get() const
    {
        return value_;
    }
    explicit operator bool() const
    {
        return value_ && value_ != INVALID_HANDLE_VALUE;
    }
    HANDLE release()
    {
        return std::exchange(value_, nullptr);
    }
    void reset(HANDLE h = nullptr)
    {
        if (*this)
            CloseHandle(value_);
        value_ = h;
    }
};
template <class T> void Wipe(std::vector<T> &value)
{
    if (!value.empty())
        SecureZeroMemory(value.data(), value.size() * sizeof(T));
    value.clear();
}
inline void Wipe(std::wstring &value)
{
    if (!value.empty())
        SecureZeroMemory(value.data(), value.size() * sizeof(wchar_t));
    value.clear();
}
class Secret
{
    std::vector<wchar_t> data_;

  public:
    Secret() = default;
    explicit Secret(std::wstring_view s) : data_(s.begin(), s.end())
    {
        data_.push_back(0);
    }
    ~Secret()
    {
        Wipe(data_);
    }
    Secret(const Secret &) = delete;
    Secret &operator=(const Secret &) = delete;
    Secret(Secret &&) = default;
    Secret &operator=(Secret &&other) noexcept
    {
        Wipe(data_);
        data_ = std::move(other.data_);
        return *this;
    }
    const wchar_t *c_str() const
    {
        return data_.empty() ? L"" : data_.data();
    }
    std::wstring_view view() const
    {
        return {c_str(), data_.empty() ? 0 : data_.size() - 1};
    }
};
inline std::string Utf8(std::wstring_view s)
{
    if (s.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr,
                                0, nullptr, nullptr);
    Check(n > 0, "UTF8");
    std::string r(n, 0);
    Check(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), r.data(),
                              n, nullptr, nullptr) > 0,
          "UTF8");
    return r;
}
inline std::wstring Wide(std::string_view s)
{
    if (s.empty())
        return {};
    int n =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    Check(n > 0, "UTF16");
    std::wstring r(n, 0);
    Check(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), r.data(),
                              n) > 0,
          "UTF16");
    return r;
}
inline std::filesystem::path ExeDir()
{
    std::vector<wchar_t> b(32768);
    DWORD n = GetModuleFileNameW(nullptr, b.data(), static_cast<DWORD>(b.size()));
    Check(n > 0 && n < b.size(), "module path");
    return std::filesystem::path(std::wstring(b.data(), n)).parent_path();
}
inline std::filesystem::path DataDir()
{
    wchar_t p[32768];
    Check(GetEnvironmentVariableW(L"ProgramData", p, 32768) > 0, "ProgramData");
    return std::filesystem::path(p) / L"FaceLogin3";
}
inline Json ReadJson(const std::filesystem::path &p)
{
    std::ifstream in(p);
    if (!in)
        throw std::runtime_error("file.unavailable");
    return Json::parse(in);
}
inline std::string Locale(const std::string &key, std::string language = "auto")
{
    if (language == "auto")
    {
        wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
        GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH);
        auto tag = Utf8(name);
        language = tag.starts_with("zh") ? "zh-CN" : tag.starts_with("ko") ? "ko-KR" : "en-US";
    }
    try
    {
        HMODULE module = nullptr;
        Check(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                     GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                 reinterpret_cast<LPCWSTR>(&Locale), &module),
              "locale.module");
        std::vector<wchar_t> modulePath(32768);
        DWORD length = GetModuleFileNameW(module, modulePath.data(), static_cast<DWORD>(modulePath.size()));
        Check(length > 0 && length < modulePath.size(), "locale.path");
        auto directory = std::filesystem::path(std::wstring(modulePath.data(), length)).parent_path();
        auto catalog = ReadJson(directory / "locales" / (language + ".json"));
        if (catalog.contains(key))
            return catalog.at(key).get<std::string>();
        auto base = key.substr(0, key.find(':'));
        if (catalog.contains(base))
            return catalog.at(base).get<std::string>();
    }
    catch (...)
    {
    }
    return key;
}
} // namespace fl
