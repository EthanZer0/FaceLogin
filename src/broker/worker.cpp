#include "fl/broker.hpp"
#include "fl/auth_budget.hpp"
#include <sddl.h>
#include <userenv.h>
#include <bcrypt.h>
namespace fl
{
Worker::Worker(const Json &config, bool captureOnly, ULONGLONG deadline, std::atomic_bool *stop)
{
    captureOnly_ = captureOnly;
    resident_ = !captureOnly && config.value("resident", false);
    Json startupBody = config;
    if (!captureOnly && !resident_ &&
        (!config.value("probe", false) || config.value("validateCapture", false)))
        capture_ = std::make_unique<Worker>(config, true, deadline, stop);
    if (deadline)
        auth::TimeLeft(deadline);
    // Only explicitly listed IPC/pixel handles are inherited; never database/token handles.
    static std::atomic_uint64_t sequence{0};
    auto nonce = std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(++sequence);
    auto name = L"\\\\.\\pipe\\FaceLogin3.Worker." + nonce;
    PSECURITY_DESCRIPTOR sd = nullptr;
    Check(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)", SDDL_REVISION_1, &sd,
                                                               nullptr),
          "worker.acl");
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    pipe_.reset(CreateNamedPipeW(
        name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 10000, &sa));
    LocalFree(sd);
    Check(static_cast<bool>(pipe_), "worker.pipe");
    Handle connected(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    OVERLAPPED ov{};
    ov.hEvent = connected.get();
    Check(!ConnectNamedPipe(pipe_.get(), &ov) && GetLastError() == ERROR_IO_PENDING, "worker.accept");
    sa = {sizeof(sa), nullptr, TRUE};
    Handle client(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, &sa, OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED, nullptr));
    if (!client)
    {
        CancelIoEx(pipe_.get(), &ov);
        WaitForSingleObject(connected.get(), INFINITE);
        throw std::runtime_error("worker.connect");
    }
    WaitForSingleObject(connected.get(), 10000);
    DWORD n = 0;
    Check(GetOverlappedResult(pipe_.get(), &ov, &n, FALSE), "worker.connected");
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<BYTE> attributes(size);
    auto *list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    Check(InitializeProcThreadAttributeList(list, 1, 0, &size), "worker.attributes");
    struct AttributeGuard
    {
        LPPROC_THREAD_ATTRIBUTE_LIST list;
        ~AttributeGuard()
        {
            DeleteProcThreadAttributeList(list);
        }
    } attributeGuard{list};
    std::vector<HANDLE> inherited{client.get()};
    Handle capturePipe, captureFrame;
    if (captureOnly)
    {
        PSECURITY_DESCRIPTOR mappingSd = nullptr;
        std::wstring mappingAcl = L"D:P(A;;GA;;;SY)(A;;GR;;;BU)(A;;GR;;;WD)";
        auto frameAclSid = config.value("frameAclSid", std::string{});
        if (!frameAclSid.empty())
            mappingAcl += L"(A;;GR;;;" + Wide(frameAclSid) + L")";
        Check(ConvertStringSecurityDescriptorToSecurityDescriptorW(mappingAcl.c_str(), SDDL_REVISION_1,
                                                                   &mappingSd, nullptr),
              "capture.mappingAcl");
        struct MappingDaclGuard
        {
            PSECURITY_DESCRIPTOR sd;
            ~MappingDaclGuard()
            {
                LocalFree(sd);
            }
        } mappingGuard{mappingSd};
        SECURITY_ATTRIBUTES mappingSecurity{sizeof(mappingSecurity), mappingSd, TRUE};
        frame_.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, &mappingSecurity, PAGE_READWRITE, 0,
                                        1920 * 1080 * 3, nullptr));
        Check(static_cast<bool>(frame_), "capture.mapping");
        inherited.push_back(frame_.get());
        startupBody = {{"camera", config.value("camera", "")},
                       {"continuous", config.value("asyncPreview", false)},
                       {"measureAuth", config.value("measureAuth", false)},
                       {"frameHandle", reinterpret_cast<uintptr_t>(frame_.get())}};
    }
    if (capture_)
    {
        HANDLE rawPipe = nullptr, rawFrame = nullptr;
        Check(DuplicateHandle(GetCurrentProcess(), capture_->pipe_.get(), GetCurrentProcess(), &rawPipe, 0,
                              TRUE, DUPLICATE_SAME_ACCESS),
              "capture.pipeHandle");
        capturePipe.reset(rawPipe);
        Check(DuplicateHandle(GetCurrentProcess(), capture_->frame_.get(), GetCurrentProcess(), &rawFrame,
                              FILE_MAP_READ, TRUE, 0),
              "capture.frameHandle");
        captureFrame.reset(rawFrame);
        inherited.push_back(capturePipe.get());
        inherited.push_back(captureFrame.get());
        startupBody["capturePipe"] = reinterpret_cast<uintptr_t>(capturePipe.get());
        startupBody["captureFrame"] = reinterpret_cast<uintptr_t>(captureFrame.get());
    }
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(),
                                   inherited.size() * sizeof(HANDLE), nullptr, nullptr))
    {
        throw std::runtime_error("worker.handles");
    }
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = list;
    PROCESS_INFORMATION pi{};
    auto exe = ExeDir() / (captureOnly ? L"FaceLoginCapture.exe" : L"FaceLoginVision.exe");
    auto command = L"\"" + exe.wstring() + L"\" " +
                   std::to_wstring(reinterpret_cast<uintptr_t>(client.get())) + L" --ipc";
    HANDLE raw = nullptr;
    Check(OpenProcessToken(GetCurrentProcess(),
                           TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &raw),
          "worker.token");
    Handle token(raw);
    HANDLE restrictedRaw = nullptr;
    BYTE usersSid[SECURITY_MAX_SID_SIZE];
    DWORD sidSize = sizeof(usersSid);
    Check(CreateWellKnownSid(WinBuiltinUsersSid, nullptr, usersSid, &sidSize), "worker.restrictedSid");
    BYTE worldSid[SECURITY_MAX_SID_SIZE];
    DWORD worldSize = sizeof(worldSid);
    Check(CreateWellKnownSid(WinWorldSid, nullptr, worldSid, &worldSize), "worker.worldSid");
    std::vector<SID_AND_ATTRIBUTES> restrictions{{usersSid, 0}, {worldSid, 0}};
    DWORD random[3];
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(random), sizeof(random),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("worker.randomSid");
    auto workerSidText = L"S-1-5-21-" + std::to_wstring(random[0]) + L"-" + std::to_wstring(random[1]) +
                         L"-" + std::to_wstring(random[2]) + L"-1001";
    workerSid_ = workerSidText;
    PSID workerSid = nullptr;
    Check(ConvertStringSidToSidW(workerSidText.c_str(), &workerSid), "worker.sid");
    struct LocalGuard
    {
        HLOCAL memory;
        ~LocalGuard()
        {
            LocalFree(memory);
        }
    } sidGuard{workerSid};
    restrictions.push_back({workerSid, 0});
    Check(CreateRestrictedToken(token.get(), DISABLE_MAX_PRIVILEGE, 0, nullptr, 0, nullptr,
                                captureOnly ? 0 : static_cast<DWORD>(restrictions.size()),
                                captureOnly ? nullptr : restrictions.data(), &restrictedRaw),
          "worker.restrict");
    Handle restricted(restrictedRaw);
    // A private desktop avoids changing permissions on the broker's service desktop.
    // New worker-created kernel objects are accessible only to SYSTEM and its random SID.
    auto desktopAcl = L"D:P(A;;GA;;;SY)(A;;GA;;;" + workerSidText + L")";
    PSECURITY_DESCRIPTOR desktopSd = nullptr;
    Check(ConvertStringSecurityDescriptorToSecurityDescriptorW(desktopAcl.c_str(), SDDL_REVISION_1,
                                                               &desktopSd, nullptr),
          "worker.desktopAcl");
    LocalGuard desktopGuard{desktopSd};
    BOOL present = FALSE, defaulted = FALSE;
    PACL acl = nullptr;
    Check(GetSecurityDescriptorDacl(desktopSd, &present, &acl, &defaulted), "worker.defaultDacl");
    TOKEN_DEFAULT_DACL defaultDacl{acl};
    Check(SetTokenInformation(restricted.get(), TokenDefaultDacl, &defaultDacl, sizeof(defaultDacl)),
          "worker.defaultDacl");
    SECURITY_ATTRIBUTES desktopSecurity{sizeof(desktopSecurity), desktopSd, FALSE};
    auto stationName = L"FaceLogin3.Worker." + nonce;
    // The process window station is global, including asynchronous preview launches.
    static std::timed_mutex desktopMutex;
    std::unique_lock desktopLock(desktopMutex, std::defer_lock);
    if (deadline)
    {
        if (!desktopLock.try_lock_for(std::chrono::milliseconds(auth::TimeLeft(deadline))))
            throw std::runtime_error("vision.timeout");
    }
    else
        desktopLock.lock();
    auto originalStation = GetProcessWindowStation();
    auto originalDesktop = GetThreadDesktop(GetCurrentThreadId());
    struct RestoreDesktop
    {
        HWINSTA station;
        HDESK desktop;
        ~RestoreDesktop()
        {
            SetProcessWindowStation(station);
            SetThreadDesktop(desktop);
        }
    } restore{originalStation, originalDesktop};
    desktop_.station =
        CreateWindowStationW(stationName.c_str(), CWF_CREATE_ONLY, WINSTA_ALL_ACCESS, &desktopSecurity);
    Check(desktop_.station != nullptr, "worker.windowStation");
    Check(SetProcessWindowStation(desktop_.station), "worker.windowStation");
    desktop_.desktop = CreateDesktopW(L"Default", nullptr, nullptr, 0, GENERIC_ALL, &desktopSecurity);
    Check(desktop_.desktop != nullptr, "worker.desktop");
    Check(SetProcessWindowStation(originalStation), "worker.restoreStation");
    Check(SetThreadDesktop(originalDesktop), "worker.restoreDesktop");
    auto desktopName = stationName + L"\\Default";
    startup.StartupInfo.lpDesktop = desktopName.data();
    BOOL created = CreateProcessAsUserW(restricted.get(), exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                        EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_NO_WINDOW,
                                        nullptr, ExeDir().c_str(), &startup.StartupInfo, &pi);
    Check(created, "worker.launch");
    process_.reset(pi.hProcess);
    Handle thread(pi.hThread);
    job_.reset(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    if (!job_ ||
        !SetInformationJobObject(job_.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
        !AssignProcessToJobObject(job_.get(), process_.get()))
    {
        TerminateProcess(process_.get(), 1);
        throw std::runtime_error("worker.job");
    }
    Check(ResumeThread(thread.get()) != DWORD(-1), "worker.resume");
    Envelope startupConfig;
    SetBody(startupConfig, startupBody);
    WriteEnvelope(pipe_.get(), startupConfig, stop, deadline ? auth::TimeLeft(deadline, 2000) : 10000);
}
Worker::~Worker()
{
    // Let drivers release the camera normally; the Job remains a bounded crash/hang fallback.
    if (!unusable_ && process_ && WaitForSingleObject(process_.get(), 0) == WAIT_TIMEOUT)
    {
        try
        {
            Envelope stop;
            SetBody(stop, {{"stop", true}});
            WriteEnvelope(pipe_.get(), stop, nullptr, 200);
        }
        catch (...)
        {
        }
        WaitForSingleObject(process_.get(), captureOnly_ ? 1200 : 350);
    }
    job_.reset();
    if (process_)
        WaitForSingleObject(process_.get(), unusable_ ? 200 : 3000);
}
void Worker::Invalidate() noexcept
{
    unusable_ = true;
    pipe_.reset();
    job_.reset();
}
void Worker::WaitReady(DWORD timeout, std::atomic_bool *stop)
{
    if (!resident_)
        return;
    auto response = ReadEnvelope(pipe_.get(), stop, timeout);
    auto body = Json::from_cbor(response.payload);
    if (body.contains("error"))
        throw std::runtime_error(body.at("error").get<std::string>());
    if (!body.value("residentReady", false))
        throw std::runtime_error("worker.residentProtocol");
}
void Worker::StartSession(Worker &capture, uint64_t generation, int rotation, DWORD timeout,
                          std::atomic_bool *stop)
{
    if (!resident_ || unusable_ || residentSession_ || !generation || !capture.captureOnly_)
        throw std::runtime_error("worker.sessionState");
    HANDLE targetPipe = nullptr, targetFrame = nullptr;
    Check(DuplicateHandle(GetCurrentProcess(), capture.pipe_.get(), process_.get(), &targetPipe, 0, FALSE,
                          DUPLICATE_SAME_ACCESS),
          "worker.sessionPipe");
    if (!DuplicateHandle(GetCurrentProcess(), capture.frame_.get(), process_.get(), &targetFrame,
                         FILE_MAP_READ, FALSE, 0))
    {
        // The target process will be torn down by the caller on this failure.
        TerminateProcess(process_.get(), 1);
        throw std::runtime_error("worker.sessionFrame");
    }
    Envelope begin;
    SetBody(begin, {{"beginSession", true}, {"residentSession", generation}, {"rotation", rotation},
                    {"measureAuth", true},
                    {"capturePipe", reinterpret_cast<uintptr_t>(targetPipe)},
                    {"captureFrame", reinterpret_cast<uintptr_t>(targetFrame)}});
    WriteEnvelope(pipe_.get(), begin, stop, timeout);
    residentSession_ = generation;
}
void Worker::EndSession(ULONGLONG deadline)
{
    if (unusable_)
        return;
    if (!deadline)
        deadline = GetTickCount64() + 3000;
    try
    {
        if (!resident_)
        {
            Continue(true, 0, auth::TimeLeft(deadline, 200));
            return;
        }
        if (!residentSession_)
            return;
        Envelope end;
        const auto generation = residentSession_.load();
        SetBody(end, {{"endSession", true}, {"residentSession", generation}});
        WriteEnvelope(pipe_.get(), end, nullptr, auth::TimeLeft(deadline, 500));
        for (;;)
        {
            const auto response = ReadEnvelope(pipe_.get(), nullptr, auth::TimeLeft(deadline));
            const auto body = Json::from_cbor(response.payload);
            if (body.value("sessionEnded", false))
            {
                if (body.value("residentSession", uint64_t(0)) != generation)
                    throw std::runtime_error("worker.sessionAck");
                residentSession_ = 0;
                return;
            }
            // An analysis may already be in flight when the session ends.
            if (!body.is_object() || body.contains("error") || !body.contains("status"))
                throw std::runtime_error("worker.sessionAck");
        }
    }
    catch (...)
    {
        Invalidate();
        throw;
    }
}
bool Worker::Alive() const
{
    if (unusable_ || !process_)
        return false;
    DWORD code = STILL_ACTIVE;
    return GetExitCodeProcess(process_.get(), &code) && code == STILL_ACTIVE;
}
Json Worker::Next(std::atomic_bool &stop, DWORD timeout)
{
    try
    {
        auto e = ReadEnvelope(pipe_.get(), &stop, timeout);
        auto body = Json::from_cbor(e.payload);
        if (body.contains("error"))
            throw std::runtime_error(body.at("error").get<std::string>());
        return body;
    }
    catch (const std::exception &error)
    {
        DWORD code = STILL_ACTIVE;
        GetExitCodeProcess(process_.get(), &code);
        throw std::runtime_error(std::string(error.what()) + ";worker.exit=" + std::to_string(code));
    }
}
void Worker::Continue(bool stop, uint64_t captureEpoch, DWORD timeout, std::atomic_bool *cancel)
{
    Envelope e;
    SetBody(e, {{"stop", stop}, {"captureEpoch", captureEpoch}});
    try
    {
        WriteEnvelope(pipe_.get(), e, cancel, timeout);
    }
    catch (const std::exception &error)
    {
        DWORD code = STILL_ACTIVE;
        GetExitCodeProcess(process_.get(), &code);
        throw std::runtime_error(std::string(error.what()) + ";worker.exit=" + std::to_string(code));
    }
}
} // namespace fl
