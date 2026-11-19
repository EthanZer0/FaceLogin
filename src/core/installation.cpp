#include "fl/installation.hpp"
#include "fl/identity.hpp"
#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>
#include <memory>
#include <cwctype>

namespace fl::installation
{
namespace
{
using LocalMemory = std::unique_ptr<void, decltype(&LocalFree)>;

class Key
{
  public:
    HKEY value = nullptr;
    ~Key()
    {
        if (value)
            RegCloseKey(value);
    }
};

[[noreturn]] void Reject()
{
    throw std::runtime_error("deploy.untrustedInstallDirectory");
}

DWORD Attributes(const std::filesystem::path &path)
{
    auto attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        Reject();
    return attributes;
}

bool TrustedSid(PSID sid)
{
    if (!sid || !IsValidSid(sid))
        return false;
    if (IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid))
        return true;
    // Windows Modules Installer. It owns Program Files on a default Windows installation.
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(sid, &text))
        return false;
    LocalMemory cleanup(text, LocalFree);
    return std::wstring_view(text) == L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464";
}

void CheckAccess(const std::filesystem::path &path, DWORD denied, bool checkOwner = true)
{
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    PSID owner = nullptr;
    PACL acl = nullptr;
    const auto result = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT,
                                             OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                             &owner, nullptr, &acl, nullptr, &descriptor);
    LocalMemory cleanup(descriptor, LocalFree);
    if (result != ERROR_SUCCESS || !acl || (checkOwner && !TrustedSid(owner)))
        Reject();
    GENERIC_MAPPING mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
    for (DWORD i = 0; i < acl->AceCount; ++i)
    {
        void *raw = nullptr;
        if (!GetAce(acl, i, &raw))
            Reject();
        auto *header = static_cast<ACE_HEADER *>(raw);
        if ((header->AceFlags & INHERIT_ONLY_ACE) || header->AceType == ACCESS_DENIED_ACE_TYPE)
            continue;
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE)
            Reject();
        auto *ace = static_cast<ACCESS_ALLOWED_ACE *>(raw);
        auto mask = ace->Mask;
        MapGenericMask(&mask, &mapping);
        if ((mask & denied) && !TrustedSid(&ace->SidStart))
            Reject();
    }
}

constexpr DWORD Mutate = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES |
                         FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER;

bool Same(const std::filesystem::path &a, const std::filesystem::path &b)
{
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

void CreateWithAcl(const std::filesystem::path &path, const wchar_t *sddl)
{
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    Check(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &descriptor, nullptr),
          "deploy.acl");
    LocalMemory cleanup(descriptor, LocalFree);
    SECURITY_ATTRIBUTES sa{sizeof(sa), descriptor, FALSE};
    if (!CreateDirectoryW(path.c_str(), &sa) && GetLastError() != ERROR_ALREADY_EXISTS)
        Check(false, "deploy.directory");
    const auto attrs = Attributes(path);
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY))
        Reject();
}

void WriteString(HKEY key, const wchar_t *name, const std::wstring &value)
{
    if (RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(value.c_str()),
                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) != ERROR_SUCCESS)
        throw std::runtime_error("deploy.installRecord");
}
} // namespace

std::filesystem::path LegacyRoot()
{
    PWSTR raw = nullptr;
    Check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &raw)), "deploy.programData");
    std::filesystem::path result(raw);
    CoTaskMemFree(raw);
    return result / L"FaceLogin3";
}

std::filesystem::path ReadInstallDir()
{
    Key key;
    auto status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, RegistryKey, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key.value);
    if (status == ERROR_FILE_NOT_FOUND)
        return {};
    if (status != ERROR_SUCCESS)
        throw std::runtime_error("deploy.installRecord");
    std::wstring value(32768, L'\0');
    DWORD size = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    status = RegGetValueW(key.value, nullptr, L"InstallDir", RRF_RT_REG_SZ, nullptr, value.data(), &size);
    if (status == ERROR_FILE_NOT_FOUND)
        return {};
    if (status != ERROR_SUCCESS || size < 2 * sizeof(wchar_t) || size % sizeof(wchar_t))
        throw std::runtime_error("deploy.installRecord");
    value.resize(size / sizeof(wchar_t) - 1);
    if (value.find(L'\0') != std::wstring::npos)
        throw std::runtime_error("deploy.installRecord");
    return value;
}

void Record(const std::filesystem::path &directory, const std::wstring &version)
{
    Key key;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, RegistryKey, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY,
                        nullptr, &key.value, nullptr) != ERROR_SUCCESS)
        throw std::runtime_error("deploy.installRecord");
    WriteString(key.value, L"Version", version);
    WriteString(key.value, L"InstallDir", directory.wstring());
}

void ClearRecord(const std::filesystem::path &directory)
{
    if (!Same(ReadInstallDir(), directory))
        return;
    if (RegDeleteKeyExW(HKEY_LOCAL_MACHINE, RegistryKey, KEY_WOW64_64KEY, 0) != ERROR_SUCCESS)
        throw std::runtime_error("deploy.installRecord");
}

std::filesystem::path CheckDirectory(const std::filesystem::path &requested, bool allowMissing)
{
    auto path = requested;
    while (path.has_relative_path() && !path.has_filename())
        path = path.parent_path();
    const auto root = path.root_path();
    const auto drive = path.root_name().wstring();
    if (!path.is_absolute() || !path.has_relative_path() || drive.size() != 2 || drive[1] != L':' ||
        !std::iswalpha(drive[0]) || GetDriveTypeW(root.c_str()) != DRIVE_FIXED)
        Reject();

    wchar_t filesystem[32]{};
    if (!GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr, filesystem,
                               static_cast<DWORD>(std::size(filesystem))) ||
        _wcsicmp(filesystem, L"NTFS") != 0)
        Reject();
    CheckAccess(root, FILE_DELETE_CHILD | WRITE_DAC | WRITE_OWNER);
    auto current = root;
    for (const auto &part : path.relative_path())
    {
        const auto name = part.wstring();
        if (name.empty() || name.back() == L'.' || name.back() == L' ' ||
            name.find_first_of(L":<>\"|?*") != std::wstring::npos)
            Reject();
        current /= part;
        const auto attributes = Attributes(current);
        const bool target = Same(current, path);
        if (attributes == INVALID_FILE_ATTRIBUTES)
        {
            if (allowMissing && target && GetLastError() == ERROR_FILE_NOT_FOUND)
                return path;
            Reject();
        }
        if (!(attributes & FILE_ATTRIBUTE_DIRECTORY))
            Reject();
        CheckAccess(current, target ? Mutate : (FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER));
    }
    return path;
}

void CheckInstalledFiles(const std::filesystem::path &directory)
{
    CheckDirectory(directory);
    for (const auto &entry : std::filesystem::directory_iterator(directory))
    {
        if (_wcsicmp(entry.path().filename().c_str(), L"data") == 0)
            continue;
        const auto attributes = Attributes(entry.path());
        if (attributes == INVALID_FILE_ATTRIBUTES)
            Reject();
        CheckAccess(entry.path(), Mutate);
        if (attributes & FILE_ATTRIBUTE_DIRECTORY)
            for (const auto &child : std::filesystem::recursive_directory_iterator(entry.path()))
            {
                if (Attributes(child.path()) == INVALID_FILE_ATTRIBUTES)
                    Reject();
                CheckAccess(child.path(), Mutate);
            }
    }
}

void CreateProtectedDirectory(const std::filesystem::path &path, bool userRead)
{
    CreateWithAcl(path, userRead ? L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;GRGX;;;BU)"
                                 : L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)");
    CheckAccess(path, Mutate | (userRead ? 0 : FILE_READ_DATA | FILE_EXECUTE));
}

void CheckDataPaths(const std::filesystem::path &directory)
{
    const auto data = directory / L"data";
    if (Attributes(data) == INVALID_FILE_ATTRIBUTES)
        return;
    CheckAccess(data, Mutate);
    for (const auto &subdir : {data / L"private", data / L"models"})
    {
        if (Attributes(subdir) == INVALID_FILE_ATTRIBUTES)
            continue;
        const auto denied = Mutate | (subdir.filename() == L"private" ? FILE_READ_DATA | FILE_EXECUTE : 0);
        CheckAccess(subdir, denied);
        for (const auto &item : std::filesystem::recursive_directory_iterator(subdir))
        {
            if (Attributes(item.path()) == INVALID_FILE_ATTRIBUTES)
                Reject();
            CheckAccess(item.path(), denied);
        }
    }
}

void PrepareLayout(const std::filesystem::path &requested)
{
    const auto directory = CheckDirectory(requested, true);
    CreateProtectedDirectory(directory, true);
    CheckInstalledFiles(directory);
    CheckDataPaths(directory);
    const auto data = directory / L"data";
    CreateProtectedDirectory(data, true);
    const auto privateDir = data / L"private";
    CreateProtectedDirectory(privateDir, false);
    CreateProtectedDirectory(privateDir / L"logs", false);
    CreateProtectedDirectory(privateDir / L"backups", false);
    CreateProtectedDirectory(data / L"models", true);
    const auto profile = data / L"webview";
    CreateProtectedDirectory(profile, true);
    CreateProtectedDirectory(profile / L"admin", false);
    // Ordinary accounts can create and use their own profile only. The shared
    // parent never permits replacing or deleting another user's directory.
    CreateWithAcl(profile / L"users",
                  L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;;0x1200a4;;;BU)(A;OICIIO;FA;;;CO)");
    CheckAccess(profile / L"users", FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER);
}

std::filesystem::path ConsoleProfile()
{
    HANDLE raw = nullptr;
    Check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw), "console.token");
    Handle token(raw);
    TOKEN_ELEVATION elevation{};
    DWORD size = sizeof(elevation);
    Check(GetTokenInformation(raw, TokenElevation, &elevation, sizeof(elevation), &size), "console.elevation");
    const bool elevated = elevation.TokenIsElevated != 0;
    const auto sid = Wide(TokenSid(raw));
    const auto root = ExeDir();
    const auto registered = ReadInstallDir();
    if (registered.empty() || !Same(root, registered))
    {
        // The uninstalled build can still open for development and diagnostics.
        auto profile = root / L"data" / L"dev-webview" / (elevated ? L"admin" : L"users") / sid;
        if (elevated)
            throw std::runtime_error("console.profile");
        std::filesystem::create_directories(profile);
        return profile;
    }
    CheckDirectory(root);
    const auto profileRoot = root / L"data" / L"webview";
    for (const auto &parent : {root / L"data", profileRoot,
                               profileRoot / (elevated ? L"admin" : L"users")})
    {
        if (Attributes(parent) == INVALID_FILE_ATTRIBUTES)
            Reject();
        CheckAccess(parent, FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER);
    }
    auto profile = profileRoot / (elevated ? L"admin" : L"users") / sid;
    if (elevated)
    {
        CreateProtectedDirectory(profile, false);
        return profile;
    }
    // Reject existing directories owned by another account, and never follow
    // redirects from the profile namespace.
    if (!CreateDirectoryW(profile.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        Check(false, "console.profile");
    if (Attributes(profile) == INVALID_FILE_ATTRIBUTES)
        Reject();
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    PSID owner = nullptr, expected = nullptr;
    const auto error = GetNamedSecurityInfoW(profile.c_str(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION,
                                            &owner, nullptr, nullptr, nullptr, &descriptor);
    LocalMemory cleanup(descriptor, LocalFree);
    Check(ConvertStringSidToSidW(sid.c_str(), &expected), "console.profile");
    LocalMemory sidCleanup(expected, LocalFree);
    if (error != ERROR_SUCCESS || !owner || !EqualSid(owner, expected))
        throw std::runtime_error("console.profile");
    return profile;
}
} // namespace fl::installation
