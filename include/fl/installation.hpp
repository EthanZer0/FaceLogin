#pragma once
#include "base.hpp"

namespace fl::installation
{
inline constexpr wchar_t RegistryKey[] = L"SOFTWARE\\FaceLogin3\\Installation";
std::filesystem::path LegacyRoot();
std::filesystem::path ReadInstallDir();
void Record(const std::filesystem::path &, const std::wstring &version);
void ClearRecord(const std::filesystem::path &);
std::filesystem::path CheckDirectory(const std::filesystem::path &, bool allowMissing = false);
void CheckInstalledFiles(const std::filesystem::path &);
void CreateProtectedDirectory(const std::filesystem::path &, bool userRead);
void PrepareLayout(const std::filesystem::path &);
std::filesystem::path ConsoleProfile();
void CheckDataPaths(const std::filesystem::path &);
} // namespace fl::installation
