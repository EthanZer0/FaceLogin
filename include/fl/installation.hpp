#pragma once
#include "base.hpp"

namespace fl::installation
{
inline constexpr wchar_t RegistryKey[] = L"SOFTWARE\\FaceLogin3\\Installation";
enum class PathIssue { Invalid, Volume, Redirect, MissingParent, Access, Owner, Writable };
class PathError : public std::runtime_error
{
  public:
    PathIssue issue;
    std::filesystem::path path;
    PathError(PathIssue issue, const std::filesystem::path &path)
        : std::runtime_error("deploy.untrustedInstallDirectory"), issue(issue), path(path) {}
};
const char *IssueName(PathIssue);
std::filesystem::path LegacyRoot();
std::wstring ReadInstallValue(const wchar_t *name);
bool SamePath(const std::filesystem::path &, const std::filesystem::path &);
bool MatchesRecordedPayload(const std::filesystem::path &);
std::wstring BrokerRegistration();
std::filesystem::path ProviderRegistration();
bool ProviderEnabled();
std::wstring BrokerCommand(const std::filesystem::path &);
bool RegistrationMatches(const std::filesystem::path &, const std::wstring &, bool, const std::filesystem::path &);
bool CanRepairMove(const std::filesystem::path &, const std::filesystem::path &, bool, const std::wstring &, bool,
                   const std::filesystem::path &);
bool RecordedLocationMissing(const std::filesystem::path &);
std::filesystem::path ReadInstallDir();
void Record(const std::filesystem::path &, const std::wstring &version);
void SetInstallDir(const std::filesystem::path &);
void ClearRecord(const std::filesystem::path &);
std::filesystem::path CheckDirectory(const std::filesystem::path &, bool allowMissing = false);
void CheckInstalledFiles(const std::filesystem::path &);
void CreateProtectedDirectory(const std::filesystem::path &, bool userRead);
void PrepareLayout(const std::filesystem::path &);
std::filesystem::path ConsoleProfile();
void CheckDataPaths(const std::filesystem::path &);
} // namespace fl::installation
