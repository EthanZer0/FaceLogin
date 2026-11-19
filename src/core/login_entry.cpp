#include "fl/login_entry.hpp"
#include <limits>
#include <string>

namespace fl::login_entry
{
namespace
{
constexpr wchar_t KeyPath[] = L"SOFTWARE\\FaceLogin3\\LoginEntry";
constexpr wchar_t MutexName[] = L"Global\\FaceLogin3.LoginEntryState.v1";

class Lock
{
    HANDLE handle_ = nullptr;
    bool owned_ = false;

  public:
    Lock()
    {
        handle_ = CreateMutexW(nullptr, FALSE, MutexName);
        if (handle_)
        {
            const DWORD wait = WaitForSingleObject(handle_, 5000);
            owned_ = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
        }
    }
    ~Lock()
    {
        if (owned_)
            ReleaseMutex(handle_);
        if (handle_)
            CloseHandle(handle_);
    }
    bool owned() const
    {
        return owned_;
    }
};

uint64_t ReadQword(HKEY key, const wchar_t *name, uint64_t fallback)
{
    uint64_t value = 0;
    DWORD size = sizeof(value), type = 0;
    if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE *>(&value), &size) ==
            ERROR_SUCCESS &&
        type == REG_QWORD && size == sizeof(value))
        return value;
    return fallback;
}

DWORD ReadDword(HKEY key, const wchar_t *name, DWORD fallback)
{
    DWORD value = 0, size = sizeof(value), type = 0;
    if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE *>(&value), &size) ==
            ERROR_SUCCESS &&
        type == REG_DWORD && size == sizeof(value))
        return value;
    return fallback;
}

State ReadUnlocked()
{
    State state;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) !=
        ERROR_SUCCESS)
        return state;
    state.generation = ReadQword(key, L"LoginEntryGeneration", 0);
    state.autoAttemptGeneration = ReadQword(key, L"AutoAttemptGeneration", 0);
    state.session = ReadQword(key, L"LoginEntrySession", 0xFFFFFFFFull);
    state.bootRecord = ReadQword(key, L"LoginEntryBootRecord", 0);
    state.active = ReadDword(key, L"LoginEntryActive", 0) != 0;
    RegCloseKey(key);
    return state;
}

bool WriteQword(HKEY key, const wchar_t *name, uint64_t value)
{
    return RegSetValueExW(key, name, 0, REG_QWORD, reinterpret_cast<const BYTE *>(&value),
                          sizeof(value)) == ERROR_SUCCESS;
}

bool WriteDword(HKEY key, const wchar_t *name, DWORD value)
{
    return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE *>(&value),
                          sizeof(value)) == ERROR_SUCCESS;
}

bool WriteState(uint64_t generation, uint64_t autoAttempt, uint64_t session, uint64_t bootRecord,
                bool active)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, nullptr, 0,
                        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    const bool ok = WriteQword(key, L"LoginEntryGeneration", generation) &&
                    WriteQword(key, L"AutoAttemptGeneration", autoAttempt) &&
                    WriteQword(key, L"LoginEntrySession", session) &&
                    WriteQword(key, L"LoginEntryBootRecord", bootRecord) &&
                    WriteDword(key, L"LoginEntryActive", active ? 1 : 0);
    RegCloseKey(key);
    return ok;
}
} // namespace

State Read()
{
    Lock lock;
    return lock.owned() ? ReadUnlocked() : State{};
}

uint64_t GetGeneration()
{
    return Read().generation;
}

uint64_t GetAutoAttemptGeneration()
{
    return Read().autoAttemptGeneration;
}

bool IsPending(uint64_t generation, DWORD session)
{
    if (!generation || session == 0xFFFFFFFF)
        return false;
    Lock lock;
    if (!lock.owned())
        return false;
    const State state = ReadUnlocked();
    return state.active && state.generation == generation && state.session == session;
}

bool TryClaim(uint64_t generation, DWORD session)
{
    if (!generation || session == 0xFFFFFFFF)
        return false;
    Lock lock;
    if (!lock.owned())
        return false;
    State state = ReadUnlocked();
    if (!state.active || state.generation != generation || state.session != session ||
        state.autoAttemptGeneration == generation)
        return false;
    state.autoAttemptGeneration = generation;
    return WriteState(state.generation, state.autoAttemptGeneration, state.session, state.bootRecord,
                      state.active);
}

uint64_t Begin(DWORD session, uint64_t bootRecord)
{
    if (session == 0xFFFFFFFF)
        return 0;
    Lock lock;
    if (!lock.owned())
        return 0;
    State state = ReadUnlocked();
    if (state.active && state.session == session && state.bootRecord == bootRecord)
        return state.generation;
    const uint64_t generation =
        state.generation == std::numeric_limits<uint64_t>::max() ? 1 : state.generation + 1;
    if (!WriteState(generation, state.autoAttemptGeneration, session, bootRecord, true))
        return 0;
    return generation;
}

bool Complete(DWORD session)
{
    if (session == 0xFFFFFFFF)
        return false;
    Lock lock;
    if (!lock.owned())
        return false;
    State state = ReadUnlocked();
    if (!state.active || state.session != session)
        return true;
    state.active = false;
    return WriteState(state.generation, state.autoAttemptGeneration, state.session, state.bootRecord,
                      state.active);
}

uint64_t LastBootRecord()
{
    Lock lock;
    if (!lock.owned())
        return 0;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) !=
        ERROR_SUCCESS)
        return 0;
    const uint64_t value = ReadQword(key, L"LastKernelBootRecord", 0);
    RegCloseKey(key);
    return value;
}

bool SetLastBootRecord(uint64_t record)
{
    Lock lock;
    if (!lock.owned())
        return false;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, nullptr, 0,
                        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    const bool ok = WriteQword(key, L"LastKernelBootRecord", record);
    RegCloseKey(key);
    return ok;
}
} // namespace fl::login_entry
