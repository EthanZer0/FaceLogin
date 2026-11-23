#include "fl/auth_budget.hpp"
#include "fl/auth_diagnostics.hpp"
#include "fl/auth_failure.hpp"
#include "fl/auth_performance.hpp"
#include "fl/auth_session.hpp"
#include "fl/auth_terminal.hpp"
#include "fl/broker.hpp"
#include "fl/boot_evidence.hpp"
#include "fl/installation.hpp"
#include "fl/login_entry.hpp"
#include "fl/preview.hpp"
#include "fl/status_gate.hpp"
#include <wtsapi32.h>
#include <bcrypt.h>
#include <deque>
#include <cstdio>
namespace fl
{
namespace
{
void Log(const char *event, Json details);
}
uint64_t Broker::SessionEpoch(DWORD session, SessionScope scope)
{
    std::lock_guard lock(sessionEpochMutex_);
    auto found = sessionEpochs_.find(session);
    return found == sessionEpochs_.end() ? 0 : found->second.For(scope);
}
void Broker::SessionChanged(DWORD event, DWORD session, ULONGLONG receivedTick)
{
    if (!receivedTick) receivedTick = GetTickCount64();
    ULONGLONG epochChangedTick = 0;
    SessionEpochs before, after;
    {
        std::lock_guard lock(sessionEpochMutex_);
        auto &versions = sessionEpochs_[session];
        before = versions;
        versions.Observe(event);
        after = versions;
        if (before.enrollment != after.enrollment || before.authentication != after.authentication)
            epochChangedTick = GetTickCount64();
    }
    if (SessionEpochs::EndsEnrollment(event))
    {
        std::lock_guard lock(enrollmentMutex_);
        if (enrollment_ && enrollment_->session == session)
            enrollment_->cancel = true;
    }
    try {
        Log("session.notification", {{"notification", event}, {"session", session}, {"pid", GetCurrentProcessId()},
            {"receivedTick", receivedTick}, {"epochChangedTick", epochChangedTick},
            {"previousEpoch", before.enrollment}, {"observedEpoch", after.enrollment},
            {"previousAuthEpoch", before.authentication}, {"observedAuthEpoch", after.authentication},
            {"activeSession", WTSGetActiveConsoleSessionId()}});
    } catch (...) { /* Diagnostics must not change session handling. */ }
    const bool activeConsole = session != MAXDWORD && session == WTSGetActiveConsoleSessionId();
    if (event == WTS_SESSION_LOGOFF && activeConsole)
    {
        const bool enabled = [this] {
            std::lock_guard lock(storeMutex_);
            return store_.Settings().value("coldBootAuto", true);
        }();
        if (enabled)
        {
            const uint64_t generation = login_entry::Begin(session, 0);
            if (generation)
                Log("loginEntry.started", {{"reason", "logoff"}, {"session", session},
                                        {"generation", generation}});
        }
    }
    else if (event == WTS_SESSION_LOGON && activeConsole)
    {
        // A boot event observed before LogonUI created the console session is
        // retried here after the session id becomes available. Do not complete
        // the entry: the provider still has to claim it.
        RefreshBootEvidence("session-logon", session);
    }
    else if (event == WTS_SESSION_DESKTOP_READY || event == WTS_SESSION_UNLOCK)
    {
        if (login_entry::Complete(session))
            Log("loginEntry.completed", {{"reason", "desktop"}, {"session", session}});
    }
}
namespace
{
std::string Nonce()
{
    BYTE b[24];
    if (BCryptGenRandom(nullptr, b, sizeof(b), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("auth.random");
    static constexpr char hex[] = "0123456789abcdef";
    std::string s;
    for (auto c : b)
    {
        s += hex[c >> 4];
        s += hex[c & 15];
    }
    return s;
}
Secret IncomingPassword(const Json &j)
{
    auto encrypted = j.at("credential").get<std::vector<BYTE>>();
    auto bytes = UnprotectBytes(encrypted);
    if (bytes.size() < 2 || bytes.size() % 2 || bytes[bytes.size() - 1] || bytes[bytes.size() - 2])
    {
        Wipe(bytes);
        throw std::runtime_error("credential.invalid");
    }
    Secret secret(std::wstring_view(reinterpret_cast<const wchar_t *>(bytes.data()), bytes.size() / 2 - 1));
    Wipe(bytes);
    return secret;
}
std::string LockedOwner(DWORD session, bool requireVacantProof = false)
{
    HANDLE raw = nullptr;
    if (!WTSQueryUserToken(session, &raw))
    {
        const auto tokenError = GetLastError();
        if (requireVacantProof && tokenError != ERROR_NO_TOKEN)
            throw std::runtime_error("auth.sessionOwner");
        LPWSTR user = nullptr;
        DWORD bytes = 0;
        Check(WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session, WTSUserName, &user, &bytes),
              "auth.sessionOwner");
        bool empty = user && bytes >= sizeof(wchar_t) && !*user;
        WTSFreeMemory(user);
        if (empty)
            return {};
        throw std::runtime_error("auth.sessionOwner");
    }
    Handle token(raw);
    return TokenSid(raw);
}
void RequireLiveness(const ModelManifest &manifest, const std::string &mode)
{
    if (mode != "none" && mode != "blink" && mode != "antispoof")
        throw std::runtime_error("settings.liveness");
    if (!LivenessAvailable(manifest, mode))
        throw std::runtime_error("liveness.modelMissing");
}
void CheckFrameLiveness(const Json &frame, const std::string &mode)
{
    // Preview frames before capture deliberately carry no embedding or mode.
    if (!frame.contains("embedding"))
        return;
    if (frame.value("livenessMode", std::string{}) != mode)
        throw std::runtime_error("liveness.mode");
}
Json ResidentSettings(const Json &config)
{
    return {{"model", config.at("model")}, {"modelDirectory", config.at("modelDirectory")},
            {"liveness", config.at("liveness")},
            {"antispoofThreshold", config.at("antispoofThreshold")},
            {"livenessThreshold", config.at("livenessThreshold")}};
}
struct AuthWorkers
{
    Worker *active = nullptr;
    std::unique_ptr<Worker> attempt;
    std::unique_ptr<Worker> capture;
    ULONGLONG deadline;
    explicit AuthWorkers(ULONGLONG end) : deadline(end) {}
    ~AuthWorkers()
    {
        Stop();
    }
    void Stop()
    {
        if (active)
        {
            try
            {
                active->EndSession(std::min<ULONGLONG>(deadline, GetTickCount64() + 700));
            }
            catch (const std::exception &error)
            {
                Log("auth.sessionStopFailed", {{"error", error.what()}});
            }
            catch (...)
            {
                Log("auth.sessionStopFailed", {{"error", "unknown"}});
            }
        }
        if (capture)
            capture->Invalidate();
        if (attempt)
            attempt->Invalidate();
        capture.reset();
        attempt.reset();
        active = nullptr;
    }
};
void Log(const char *event, Json details = Json::object())
{
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    auto path = DataDir() / "logs" / "broker.jsonl";
    std::error_code ec;
    if (std::filesystem::exists(path, ec) && std::filesystem::file_size(path, ec) > 2 * 1024 * 1024)
    {
        auto previous = path;
        previous += ".1";
        std::filesystem::remove(previous, ec);
        std::filesystem::rename(path, previous, ec);
    }
    std::ofstream out(DataDir() / "logs" / "broker.jsonl", std::ios::app);
    details["time"] = GetTickCount64();
    SYSTEMTIME utc;
    GetSystemTime(&utc);
    char timestamp[32];
    std::snprintf(timestamp, sizeof(timestamp), "%04u-%02u-%02uT%02u:%02u:%02uZ", utc.wYear, utc.wMonth,
                  utc.wDay, utc.wHour, utc.wMinute, utc.wSecond);
    details["timestamp"] = timestamp;
    details["event"] = event;
    out << details.dump() << '\n';
}
// Emit one record after an attempt. There is no logging I/O in the frame loop or
// in LogonUI. Older Providers and Workers can omit all optional timing fields.
struct AuthPerformance
{
    const Envelope &request;
    const Peer &peer;
    ULONGLONG started;
    const char *stage = "bind";
    const char *outcome = "interrupted";
    const char *workerMode = "notStarted";
    Json durations, capture, firstAnalysis, firstIdentityAnalysis, providerStart, providerSubmission;
    uint64_t analysisCount = 0;
    double analysisMs = 0;

    void Record(const char *name, ULONGLONG since) noexcept
    {
        try { durations[name] = auth::Elapsed(since); } catch (...) {}
    }
    void ObserveWorker(const Json &frame) noexcept
    {
        try
        {
            if (auto timing = frame.find("modelInitMs"); timing != frame.end() &&
                timing->is_number_unsigned() && timing->get<uint64_t>() <= 120000)
                durations["workerModelInitMs"] = *timing;
            if (auto timing = frame.find("authCapture"); timing != frame.end())
            {
                capture = auth::TimingFields(*timing, {"cameraStartupMs", "cameraOpenMs", "firstReadMs",
                    "openToFirstFrameMs", "visionFirstFetchMs", "mfAttemptMs", "mfEnumerateMs", "mfSelectMs",
                    "mfActivateMs", "mfReaderMs", "mfFormatMs", "mfCleanupMs", "directShowOpenMs"});
                if (timing->is_object())
                    if (auto backend = timing->find("backend"); backend != timing->end() &&
                        (*backend == "mediaFoundation" || *backend == "directShow"))
                        capture["backend"] = *backend;
            }
            if (auto timing = frame.find("analysisTimings"); timing != frame.end())
            {
                const auto total = timing->is_object() ? timing->find("total") : timing->end();
                if (total == timing->end() || !total->is_number())
                    return;
                const double ms = total->get<double>();
                if (!std::isfinite(ms) || ms < 0 || ms > 60000)
                    return;
                if (++analysisCount == 1)
                {
                    firstAnalysis = PublicAnalysisTimings(*timing);
                    Record("firstAnalysisFromBeginMs", started);
                }
                if (firstIdentityAnalysis.is_null() && frame.contains("embedding"))
                    firstIdentityAnalysis = PublicAnalysisTimings(*timing);
                analysisMs += ms;
            }
        }
        catch (...) {}
    }
    ~AuthPerformance()
    {
        try
        {
            Log("auth.performance", {{"session", peer.session}, {"providerPid", peer.pid},
                {"request", request.request}, {"attempt", request.attempt}, {"startedTick", started},
                {"outcome", outcome}, {"lastStage", stage}, {"elapsedMs", auth::Elapsed(started)},
                {"workerMode", workerMode},
                {"analyzedFrames", analysisCount}, {"visionAnalyzeTotalMs", analysisMs},
                {"broker", durations}, {"capture", capture}, {"firstAnalysis", firstAnalysis},
                {"firstIdentityAnalysis", firstIdentityAnalysis},
                {"providerStart", providerStart}, {"providerSubmission", providerSubmission}});
        }
        catch (...) {}
    }
};
} // namespace
void Broker::RefreshBootEvidence(const char *reason, DWORD session)
{
    std::lock_guard refresh(bootEvidenceMutex_);
    const auto evidence = QueryLatestKernelBootEvidence();
    if (!evidence.valid)
    {
        Log("loginEntry.bootEvidence",
            {{"reason", reason}, {"ok", false}, {"error", evidence.error}});
        return;
    }
    const bool creates = evidence.kind == KernelBootKind::FullStartup ||
                         evidence.kind == KernelBootKind::FastStartup;
    if (creates && (session == MAXDWORD || session != WTSGetActiveConsoleSessionId()))
    {
        Log("loginEntry.bootEvidence",
            {{"reason", reason}, {"ok", true}, {"pending", true}, {"record", evidence.recordId},
             {"bootType", evidence.bootType}});
        return;
    }
    const uint64_t last = login_entry::LastBootRecord();
    if (last == evidence.recordId)
    {
        Log("loginEntry.bootEvidence",
            {{"reason", reason}, {"ok", true}, {"observed", false}, {"record", evidence.recordId}});
        return;
    }
    if (!login_entry::SetLastBootRecord(evidence.recordId))
    {
        Log("loginEntry.bootEvidence",
            {{"reason", reason}, {"ok", false}, {"error", "registry"}, {"record", evidence.recordId}});
        return;
    }
    if (last == 0)
    {
        Log("loginEntry.bootEvidence",
            {{"reason", reason}, {"ok", true}, {"seeded", true}, {"record", evidence.recordId},
             {"bootType", evidence.bootType}});
        return;
    }
    if (!creates)
    {
        Log("loginEntry.bootEvidence",
            {{"reason", reason}, {"ok", true}, {"coldBoot", false}, {"record", evidence.recordId},
             {"bootType", evidence.bootType}});
        return;
    }
    bool enabled = false;
    {
        std::lock_guard lock(storeMutex_);
        enabled = store_.Settings().value("coldBootAuto", true);
    }
    if (!enabled)
    {
        Log("loginEntry.bootEvidence",
            {{"reason", reason}, {"ok", true}, {"coldBootAuto", false}, {"record", evidence.recordId}});
        return;
    }
    const uint64_t generation = login_entry::Begin(session, evidence.recordId);
    Log("loginEntry.bootEvidence",
        {{"reason", reason}, {"ok", generation != 0}, {"coldBoot", true}, {"session", session},
         {"generation", generation}, {"record", evidence.recordId}, {"bootType", evidence.bootType}});
}
void Broker::InitializeLoginEntry()
{
    RefreshBootEvidence("service-start", WTSGetActiveConsoleSessionId());
}
void Broker::PowerResume()
{
    RefreshBootEvidence("power-resume", WTSGetActiveConsoleSessionId());
}
void Broker::ScheduleResidentRefresh()
{
    {
        std::lock_guard lock(residentMutex_);
        residentRefreshPending_ = true;
    }
    residentChanged_.notify_all();
}
std::optional<Broker::ModelFileStamps> Broker::ReadModelFileStamps(const std::filesystem::path &directory,
                                                                 const Json &manifest) noexcept
{
    try
    {
        const DWORD directoryAttributes = GetFileAttributesW(directory.c_str());
        if (directoryAttributes == INVALID_FILE_ATTRIBUTES || !(directoryAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (directoryAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            return {};
        ModelFileStamps stamps;
        auto append = [&](std::wstring name) {
            // Ask for read access and refuse open writers/mappings while taking
            // the stamp. Permit the installer's directory replacement.
            Handle handle(CreateFileW((directory / name).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            FILE_ID_INFO id{};
            FILE_BASIC_INFO basic{};
            FILE_STANDARD_INFO standard{};
            if (!handle || GetFileType(handle.get()) != FILE_TYPE_DISK ||
                !GetFileInformationByHandleEx(handle.get(), FileIdInfo, &id, sizeof(id)) ||
                !GetFileInformationByHandleEx(handle.get(), FileBasicInfo, &basic, sizeof(basic)) ||
                !GetFileInformationByHandleEx(handle.get(), FileStandardInfo, &standard, sizeof(standard)) ||
                standard.Directory || standard.DeletePending ||
                (basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                !basic.LastWriteTime.QuadPart || !basic.ChangeTime.QuadPart)
                return false;
            ModelFileStamp stamp{std::move(name), id.VolumeSerialNumber, {}, standard.EndOfFile.QuadPart,
                                 basic.LastWriteTime.QuadPart, basic.ChangeTime.QuadPart};
            std::copy_n(id.FileId.Identifier, stamp.id.size(), stamp.id.begin());
            stamps.push_back(std::move(stamp));
            return true;
        };
        if (!append(L"manifest.json"))
            return {};
        for (const auto &item : manifest.at("files"))
        {
            auto name = item.at("name").get<std::string>();
            if (name.empty() || name == "." || name == ".." || name.find('\0') != std::string::npos ||
                name.find_first_of("/\\:") != std::string::npos || !append(Wide(name)))
                return {};
        }
        return stamps;
    }
    catch (...) { return {}; }
}
bool Broker::ResidentFilesMatch(const ResidentModel &resident) noexcept
{
    if (!resident.files)
        return false;
    try
    {
        const std::filesystem::path directory = Wide(resident.settings.at("modelDirectory").get<std::string>());
        return ModelDirectory(resident.manifest.id) == directory &&
               ReadModelFileStamps(directory, resident.manifest.document) == resident.files;
    }
    catch (...) { return false; }
}
std::shared_ptr<const Broker::ResidentModel> Broker::WaitForResident(const Json &settings, ULONGLONG deadline,
    const std::function<void(const PreparingVision &)> &onPreparing)
{
    bool notifiedPreparing = false;
    std::unique_lock lock(residentMutex_);
    for (;;)
    {
        if (stop_)
            return {};
        if (!residentRefreshPending_ && !residentPreparing_)
            return resident_ && resident_->settings == settings && resident_->worker->Alive() ? resident_ : nullptr;
        if (!residentRefreshPending_ && residentPreparingSettings_ && *residentPreparingSettings_ != settings)
            return {};
        const auto remaining = auth::Remaining(deadline, GetTickCount64());
        if (!remaining)
            return {};
        if (!residentRefreshPending_ && !notifiedPreparing && residentPreparingVision_)
        {
            const auto preparing = *residentPreparingVision_;
            notifiedPreparing = true;
            lock.unlock();
            onPreparing(preparing);
            lock.lock();
            continue;
        }
        residentChanged_.wait_for(lock, std::chrono::milliseconds(remaining));
    }
}
std::shared_ptr<Worker> Broker::FindVerifiedResident(const Json &settings, const ModelManifest &manifest)
{
    std::lock_guard lock(residentMutex_);
    if (!residentRefreshPending_ && !residentPreparing_ && resident_ && resident_->worker->Alive() &&
        resident_->settings == settings && resident_->manifest.document == manifest.document)
        return resident_->worker;
    return {};
}
std::string Broker::ResidentStatus(bool configured, const std::optional<Json> &expected)
{
    if (!configured)
        return "off";
    std::lock_guard lock(residentMutex_);
    if (!expected)
        return "degraded";
    if (!residentRefreshPending_ && !residentPreparing_ && resident_ && resident_->worker->Alive() &&
        resident_->settings == expected->at("settings") && resident_->manifest.document == expected->at("manifest"))
        return resident_->worker->Active() ? "active" : "ready";
    return residentRefreshPending_ || residentPreparing_ ? "warming" : "degraded";
}
void Broker::RunResidentMaintenance()
{
    while (!stop_)
    {
        {
            std::unique_lock lock(residentMutex_);
            residentChanged_.wait_for(lock, std::chrono::milliseconds(500), [&] {
                return stop_ || residentRefreshPending_;
            });
            if (stop_)
                return;
            if (!residentRefreshPending_ && (!resident_ || resident_->worker->Alive()))
                continue;
            residentRefreshPending_ = false;
            residentPreparing_ = true;
            residentPreparingSettings_.reset();
            residentPreparingVision_.reset();
        }
        std::shared_ptr<const ResidentModel> replacement, retired;
        ULONGLONG prepareStarted = 0, verifiedAt = 0;
        try
        {
            auto config = Configuration();
            if (config.value("resident", false))
            {
                auto desired = ResidentSettings(config);
                {
                    std::lock_guard lock(residentMutex_);
                    residentPreparingSettings_ = desired;
                }
                residentChanged_.notify_all();
                prepareStarted = GetTickCount64();
                const std::filesystem::path directory = Wide(config.at("modelDirectory").get<std::string>());
                std::optional<ModelFileStamps> before;
                try
                {
                    installation::CheckInstalledFiles(directory);
                    before = ReadModelFileStamps(directory, ReadJson(directory / "manifest.json"));
                }
                catch (...) { /* Use the original full verification path if metadata cannot be reused. */ }
                auto manifest = ModelManifest::Load(directory);
                RequireLiveness(manifest, config.at("liveness").get<std::string>());
                verifiedAt = GetTickCount64();
                const auto deadline = GetTickCount64() + auth::WorkerTimeoutMs;
                auto worker = std::make_shared<Worker>(config, false, deadline, &stop_);
                {
                    std::lock_guard lock(residentMutex_);
                    if (!residentRefreshPending_ && !stop_)
                        residentPreparingVision_ = PreparingVision{worker->Sid(), manifest.compatibility};
                }
                residentChanged_.notify_all();
                worker->WaitReady(auth::TimeLeft(deadline), &stop_);
                auto after = ReadModelFileStamps(directory, manifest.document);
                if (before && after && before != after)
                    throw std::runtime_error("model.changed");
                replacement = std::make_shared<ResidentModel>(ResidentModel{
                    std::move(worker), std::move(desired), std::move(manifest), before ? std::move(after) : std::nullopt});
            }
        }
        catch (const std::exception &error)
        {
            Log("resident.startFailed", {{"error", error.what()}});
        }
        bool published = false;
        {
            std::lock_guard lock(residentMutex_);
            residentPreparing_ = false;
            residentPreparingSettings_.reset();
            residentPreparingVision_.reset();
            if (!residentRefreshPending_ && !stop_)
            {
                retired = std::exchange(resident_, std::move(replacement));
                published = static_cast<bool>(resident_);
            }
        }
        residentChanged_.notify_all();
        if (published)
            Log("resident.started", {{"modelVerifyMs", auth::Elapsed(prepareStarted, verifiedAt)},
                                     {"launchToReadyMs", auth::Elapsed(verifiedAt)}});
    }
}
Json Broker::Configuration(bool preview)
{
    std::lock_guard lock(storeMutex_);
    auto j = store_.Settings();
    auto model = j.at("model").get<std::string>();
    j["modelDirectory"] = Utf8(ModelDirectory(model).wstring());
    j["antispoofThreshold"] = j.value("antispoofThreshold", DefaultAntiSpoofThreshold);
    j["livenessThreshold"] = j.value("livenessThreshold", DefaultLivenessProbability);
    j["preview"] = preview;
    j["timeoutMs"] = 20000;
    return j;
}
Broker::~Broker()
{
    StopEnrollment();
}
void Broker::StopEnrollment()
{
    std::shared_ptr<Enrollment> session;
    {
        std::lock_guard lock(enrollmentMutex_);
        session = enrollment_;
        if (session)
            session->cancel = true;
    }
    if (enrollmentThread_.joinable())
        enrollmentThread_.join();
    if (session)
    {
        std::lock_guard lock(storeMutex_);
        if (pending_ && pending_->nonce == session->nonce)
            pending_.reset();
    }
    std::lock_guard lock(enrollmentMutex_);
    enrollment_.reset();
}
void Broker::Preview(std::shared_ptr<Enrollment> session, Identity identity, Json config, uint64_t epoch)
{
    uint64_t sequence = 0, lastSample = 0, analysisFrame = 0, analysisCaptured = 0, displayedFrame = 0;
    double analysisInterval = 160;
    Json visible{{"status", "model.loading"}}, overlay = Json::object(), metrics = Json::object();
    bool analysisReady = false;
    int good = 0;
    struct Finish
    {
        std::function<void()> call;
        ~Finish()
        {
            call();
        }
    } finish{[&] {
        if (!metrics.empty())
        {
            {
                std::lock_guard lock(session->mutex);
                metrics.update(session->displayLatency);
            }
            std::lock_guard lock(enrollmentMutex_);
            metrics["displayFps"] = session->displayFps.load();
            previewPerformance_ = metrics;
            Log("enrollment.performance", metrics);
        }
    }};
    try
    {
        std::unique_lock lease(cameraMutex_, std::try_to_lock);
        if (!lease.owns_lock())
            throw std::runtime_error("camera.busy");
        auto manifest = ModelManifest::Load(Wide(config.at("modelDirectory").get<std::string>()));
        auto liveness = config.value("liveness", std::string("none"));
        RequireLiveness(manifest, liveness);
        config["asyncPreview"] = true;
        config["timeoutMs"] = 120000;
        Worker worker(config);
        auto deadline = GetTickCount64() + 110000;
        while (!session->cancel && !stop_ && GetTickCount64() < deadline)
        {
            auto frame = worker.Next(session->cancel);
            if (session->cancel || stop_)
                break;
            if (SessionEpoch(session->session) != epoch || LockedOwner(session->session) != session->sid)
                throw std::runtime_error("enrollment.sessionChanged");
            auto now = GetTickCount64();
            if (now - session->heartbeat > 10000)
                throw std::runtime_error("enrollment.expired");
            auto requested = session->captureRequested.load();
            if (requested && now - requested > 20000)
                throw std::runtime_error(visible.value("status", "vision.timeout"));
            const auto kind = frame.value("kind", "");
            if (kind == "preview")
            {
                auto display = PreviewPresentation(frame);
                displayedFrame = frame.value("frameId", uint64_t(0));
                for (auto key : {"previewUrl", "width", "height"})
                    if (display.contains(key))
                        visible[key] = std::move(display[key]);
                visible["frameId"] = displayedFrame;
                visible["capturedAt"] = frame.value("capturedAt", uint64_t(0));
                visible["tracking"] = TrackingPresentation(frame.value("tracking", Json::object()));
                if (frame.contains("performance"))
                    metrics = preview::PublicPerformance(frame["performance"]);
                visible["performance"] = metrics;
            }
            else if (kind == "analysis")
            {
                analysisReady = true;
                CheckFrameLiveness(frame, liveness);
                overlay = PreviewPresentation(frame);
                analysisFrame = frame.value("frameId", uint64_t(0));
                auto captured = frame.value("capturedAt", uint64_t(0));
                if (analysisCaptured && captured > analysisCaptured)
                    analysisInterval = 0.65 * analysisInterval + 0.35 * double(captured - analysisCaptured);
                analysisCaptured = captured;
                overlay["analysisMs"] = frame.value("analysisMs", uint64_t(0));
                overlay["analysisTimings"] =
                    PublicAnalysisTimings(frame.value("analysisTimings", Json::object()));
                overlay["captureToAnalysisMs"] = frame.value("captureToAnalysisMs", uint64_t(0));
                overlay["freshFrameWaitMs"] = frame.value("freshFrameWaitMs", uint64_t(0));
                overlay["analysisSendWaitMs"] = frame.value("analysisSendWaitMs", uint64_t(0));
                auto sent = frame.value("analysisSentAt", now);
                overlay["transportMs"] = now >= sent ? now - sent : 0;
                overlay["brokerAt"] = now;
                visible["status"] = overlay.value("status", "vision.noFace");
                // Only post-click, distinct acquisition frames can advance enrollment.
                if (preview::EligibleSample(frame, requested, lastSample))
                {
                    lastSample = frame.at("frameId").get<uint64_t>();
                    if (frame.value("status", "") == "vision.ready" && frame.value("live", false))
                        ++good;
                    else
                        good = 0;
                    if (good >= 2)
                    {
                        if (frame.at("compatibility") != manifest.compatibility)
                            throw std::runtime_error("model.compatibility");
                        auto nonce = Nonce();
                        {
                            std::lock_guard lock(storeMutex_);
                            if (session->cancel || SessionEpoch(session->session) != epoch)
                                throw std::runtime_error("enrollment.sessionChanged");
                            pending_ = Pending{
                                identity.sid,           nonce,
                                manifest.compatibility, frame.at("embedding").get<std::vector<float>>(),
                                now + 120000,           epoch, session->session};
                            session->nonce = nonce;
                        }
                        preview::AttachOverlay(visible, overlay, analysisFrame, analysisCaptured,
                                               analysisInterval, now);
                        visible.update({{"state", "ready"},
                                        {"nonce", nonce},
                                        {"accepted", good},
                                        {"target", 2},
                                        {"sequence", ++sequence}});
                        worker.Continue(true, requested);
                        {
                            std::lock_guard lock(session->mutex);
                            session->latest = std::move(visible);
                            session->finished = true;
                        }
                        Log("enrollment.captured",
                            {{"liveness", liveness},
                             {"livenessScore", frame.value("livenessScore", 0.0)},
                             {"antiSpoofScore", frame.value("antiSpoofScore", 0.0)},
                             {"threshold", config.value("antispoofThreshold", DefaultAntiSpoofThreshold)},
                             {"livenessThreshold",
                              config.value("livenessThreshold", DefaultLivenessProbability)}});
                        return;
                    }
                }
            }
            else
                throw std::runtime_error("ipc.message");
            // Raw display geometry is independent of preview delivery. The Console alone
            // retains/smooths it; enrollment above only consumes the original analysis.
            preview::AttachOverlay(visible, overlay, analysisFrame, analysisCaptured, analysisInterval, now);
            visible.update({{"state", !analysisReady ? "preparing"
                                      : requested    ? "capturing"
                                                     : "preview"},
                            {"sequence", ++sequence},
                            {"accepted", good},
                            {"target", 2}});
            {
                std::lock_guard lock(session->mutex);
                session->latest = visible;
            }
            worker.Continue(false, session->captureRequested.load());
        }
        throw std::runtime_error(session->cancel || stop_ ? "auth.cancelled" : "enrollment.expired");
    }
    catch (const std::exception &error)
    {
        std::lock_guard lock(session->mutex);
        session->latest = {{"state", session->cancel ? "cancelled" : "failed"},
                           {"status", error.what()},
                           {"sequence", ++sequence}};
        session->finished = true;
    }
}
std::optional<ModelManifest> Broker::DiagnosticModel(const std::filesystem::path &directory)
{
    std::lock_guard lock(diagnosticModelMutex_);
    auto stamps = [&](const std::optional<ModelManifest> &manifest) {
        Json values = Json::object();
        auto stamp = [&](const std::string &name) {
            auto path = directory / name;
            std::error_code error;
            auto size = std::filesystem::file_size(path, error);
            if (error)
                return;
            auto time = std::filesystem::last_write_time(path, error);
            if (!error)
                values[name] = {size, time.time_since_epoch().count()};
        };
        stamp("manifest.json");
        if (manifest)
            for (const auto &item : manifest->document.at("files"))
                stamp(item.at("name").get<std::string>());
        return values;
    };
    if (diagnosticModelPath_ == directory && diagnosticFileStamps_ == stamps(diagnosticModel_) &&
        (diagnosticModel_ || GetTickCount64() < diagnosticRetryAt_))
        return diagnosticModel_;
    diagnosticModelPath_ = directory;
    try
    {
        diagnosticModel_ = ModelManifest::Load(directory);
    }
    catch (const std::exception &)
    {
        diagnosticModel_.reset();
        diagnosticRetryAt_ = GetTickCount64() + 15000;
    }
    diagnosticFileStamps_ = stamps(diagnosticModel_);
    return diagnosticModel_;
}
Json Broker::Manage(const Peer &p, Message type, const Json &body)
{
    if (type == Message::ModelCatalog)
    {
        FaceRows rows;
        {
            std::lock_guard lock(storeMutex_);
            rows = store_.ReadFaceRows(&p.sid);
        }
        Json catalog = Json::object();
        for (const auto *id : {"buffalo_l", "antelopev2"})
        {
            try
            {
                const auto manifest = LoadModelForSelection(id, ModelDirectory(id));
                const auto count = std::count_if(rows.usable.begin(), rows.usable.end(), [&](const FaceTemplate &face) {
                    return face.compatibility == manifest.compatibility;
                });
                catalog[id] = {{"state", "ready"}, {"compatible", count}, {"liveness", AvailableLiveness(manifest)}};
            }
            catch (const std::exception &error)
            {
                catalog[id] = {{"state", std::string_view(error.what()) == "model.notInstalled" ? "missing" : "repair"}};
            }
        }
        if (body.value("imported", false) && p.admin)
            ScheduleResidentRefresh();
        return catalog;
    }
    if (type == Message::ListCameras)
    {
        auto config = Configuration();
        config["resident"] = false;
        config["probe"] = true;
        config["enumerateOnly"] = true;
        Worker probe(config);
        return {{"cameras", probe.Next(stop_).at("devices")}};
    }
    if (type == Message::StartPreview)
    {
        std::lock_guard command(enrollmentCommands_);
        auto identity = ResolveToken(p.token.get());
        {
            std::lock_guard lock(enrollmentMutex_);
            if (enrollment_ && !enrollment_->finished && enrollment_->sid != p.sid)
                throw std::runtime_error("camera.busy");
        }
        StopEnrollment();
        auto config = Configuration(true);
        config["resident"] = false;
        auto manifest = ModelManifest::Load(Wide(config.at("modelDirectory").get<std::string>()));
        RequireLiveness(manifest, config.value("liveness", std::string("none")));
        auto session = std::make_shared<Enrollment>();
        auto format = body.value("previewFormat", std::string{});
        if (!format.empty() && format != "jpeg-base64-v1")
            throw std::runtime_error("ipc.version");
        session->compactPreview = format == "jpeg-base64-v1";
        session->token = Nonce();
        session->sid = p.sid;
        session->session = p.session;
        {
            std::lock_guard lock(enrollmentMutex_);
            enrollment_ = session;
        }
        enrollmentThread_ = std::thread([this, session, identity, config, epoch = SessionEpoch(p.session)] {
            Preview(session, identity, config, epoch);
        });
        return {{"token", session->token}};
    }
    if (type == Message::EnrollmentStatus || type == Message::CaptureEnrollment ||
        type == Message::CancelEnrollment)
    {
        std::lock_guard command(enrollmentCommands_);
        std::shared_ptr<Enrollment> session;
        {
            std::lock_guard lock(enrollmentMutex_);
            session = enrollment_;
        }
        if (!session || session->sid != p.sid || session->session != p.session ||
            session->token != body.value("token", ""))
            throw std::runtime_error("enrollment.expired");
        session->heartbeat = GetTickCount64();
        if (body.contains("displayFps") && body["displayFps"].is_number())
        {
            double fps = body["displayFps"].get<double>();
            if (std::isfinite(fps) && fps >= 0 && fps <= 240)
                session->displayFps = fps;
        }
        if (body.contains("previewLatency"))
        {
            std::lock_guard lock(session->mutex);
            session->displayLatency = preview::PublicLatency(body["previewLatency"]);
        }
        if (type == Message::CancelEnrollment)
        {
            StopEnrollment();
            return {{"cancelled", true}};
        }
        if (type == Message::CaptureEnrollment)
        {
            if (session->finished || session->cancel)
                throw std::runtime_error("enrollment.expired");
            uint64_t expected = 0;
            session->captureRequested.compare_exchange_strong(expected, GetTickCount64());
            session->capture = true;
        }
        std::lock_guard lock(session->mutex);
        if (body.value("afterSequence", int64_t(-1)) == session->latest.value("sequence", int64_t(0)))
            return {{"sequence", session->latest.value("sequence", 0)},
                    {"state", session->latest.value("state", "")}};
        auto latest = session->latest;
        auto captured = latest.value("overlayCapturedAt", uint64_t(0));
        auto now = GetTickCount64();
        latest["overlayAgeMs"] = captured && now >= captured ? now - captured : 10000;
        auto received = latest.value("overlayBrokerAt", uint64_t(0));
        latest["overlayBrokerWaitMs"] = received && now >= received ? now - received : 0;
        if (latest.contains("tracking"))
        {
            auto source = latest["tracking"].value("sourceCapturedAt", uint64_t(0));
            latest["tracking"]["sourceAgeMs"] = source && now >= source ? now - source : 10000;
        }
        auto imageCaptured = latest.value("capturedAt", uint64_t(0));
        latest["imageAgeMs"] = imageCaptured && now >= imageCaptured ? now - imageCaptured : 10000;
        if (!session->compactPreview && latest.contains("previewUrl"))
        {
            auto result = latest;
            result["preview"] = preview::JpegBytes(result.at("previewUrl").get<std::string>());
            result.erase("previewUrl");
            return result;
        }
        return latest;
    }
    if (type == Message::Health || type == Message::Diagnostics || type == Message::DiagnosticsSnapshot)
    {
        const bool snapshot = type == Message::DiagnosticsSnapshot;
        auto settings = Configuration();
        std::optional<Json> expectedResident;
        Json status{{"version", "3.0.0"},
                    {"dataLayout", 2},
                    {"model", settings["model"]},
                    {"liveness", settings.value("liveness", std::string("none"))},
                    {"antispoofThreshold",
                     settings.value("antispoofThreshold", DefaultAntiSpoofThreshold)},
                    {"livenessThreshold",
                     settings.value("livenessThreshold", DefaultLivenessProbability)},
                    {"resident", settings.value("resident", false)},
                    {"identity", p.system ? Json::object() : Json(ResolveToken(p.token.get()))},
                    {"modelReady", false},
                    {"livenessReady", false},
                    {"availableLiveness", Json::array({"none"})}};
        try
        {
            const auto directory = Wide(settings.at("modelDirectory").get<std::string>());
            auto cached = snapshot ? DiagnosticModel(directory) : std::optional<ModelManifest>{ModelManifest::Load(directory)};
            if (!cached)
                throw std::runtime_error("model.unavailable");
            const auto &m = *cached;
            auto mode = settings.value("liveness", std::string("none"));
            status["modelReady"] = true;
            status["compatibility"] = m.compatibility;
            status["availableLiveness"] = AvailableLiveness(m);
            status["livenessReady"] = LivenessAvailable(m, mode);
            expectedResident = Json{{"settings", ResidentSettings(settings)}, {"manifest", m.document}};
        }
        catch (const std::exception &e)
        {
            status["modelError"] = e.what();
        }
        status["residentStatus"] = ResidentStatus(status.value("resident", false), expectedResident);
        if (snapshot || type == Message::Diagnostics)
        {
            const bool privileged = p.admin || p.system;
            if (body.value("validateCapture", false) && !privileged)
                throw std::runtime_error("ipc.adminRequired");
            status["diagnosticDetail"] = privileged;
            std::ifstream input;
            input.open(DataDir() / "logs" / "broker.jsonl");
            std::string line;
            std::deque<Json> lines;
            while (std::getline(input, line))
            {
                auto parsed = Json::parse(line, nullptr, false);
                if (!parsed.is_object())
                    continue;
                if (snapshot && parsed.contains("event") && parsed["event"] == "auth.performance")
                    continue;
                if (privileged)
                    lines.push_back(std::move(parsed));
                else if (parsed.contains("event") && parsed["event"].is_string() &&
                         parsed.contains("timestamp") && parsed["timestamp"].is_string())
                {
                    const auto event = parsed["event"].get<std::string>();
                    if (event == "service.started" || event == "service.stopped" || event == "resident.started")
                        lines.push_back({{"event", event}, {"timestamp", parsed["timestamp"]}});
                }
                if (lines.size() > 100)
                    lines.pop_front();
            }
            status["events"] = lines;
            {
                std::lock_guard lock(enrollmentMutex_);
                status["previewPerformance"] = previewPerformance_;
            }
            if (snapshot)
            {
                FaceRows rows;
                if (!p.system)
                {
                    std::lock_guard lock(storeMutex_);
                    rows = store_.ReadFaceRows(&p.sid);
                }
                const auto compat = status.value("compatibility", std::string{});
                const auto compatible = compat.empty() ? 0 : std::count_if(rows.usable.begin(), rows.usable.end(),
                    [&](const FaceTemplate &face) { return face.compatibility == compat; });
                status["faceCounts"] = {{"compatible", compatible}, {"total", rows.usable.size() + rows.damaged.size()}};
                return status;
            }
            if (!privileged)
                return status;
            std::unique_lock lease(cameraMutex_, std::try_to_lock);
            if (lease.owns_lock())
            {
                try
                {
                    auto probeConfig = settings;
                    probeConfig["resident"] = false;
                    probeConfig["probe"] = true;
                    probeConfig["validateInference"] = status.value("modelReady", false);
                    probeConfig["validateCapture"] = body.value("validateCapture", false);
                    Worker probe(probeConfig);
                    auto result = probe.Next(stop_);
                    status["cameras"] = result.at("devices");
                    status["workerPrivateStoreReadable"] = result.at("privateStoreReadable");
                    status["workerModelReadable"] = result.at("modelReadable");
                    status["workerInferenceReady"] = result.at("inferenceReady");
                    status["capture"] = result.value("capture", Json::object());
                    if (body.value("validateCapture", false) &&
                        !status["capture"].value("mappingReadOnly", false) &&
                        !status["capture"].contains("error"))
                        throw std::runtime_error("worker.pixelIsolationFailed");
                    if (result.value("privateStoreReadable", true) ||
                        result.value("privateStoreError", DWORD(0)) != ERROR_ACCESS_DENIED ||
                        (status.value("modelReady", false) &&
                         (!result.value("modelReadable", false) || !result.value("inferenceReady", false))))
                        throw std::runtime_error("worker.isolationFailed");
                }
                catch (const std::exception &e)
                {
                    status["cameraError"] = e.what();
                }
            }
            else
                status["cameraError"] = "camera.busy";
        }
        return status;
    }
    if (type == Message::BeginEnrollment)
    {
        auto epoch = SessionEpoch(p.session);
        std::unique_lock lease(cameraMutex_, std::try_to_lock);
        if (!lease.owns_lock())
            throw std::runtime_error("camera.busy");
        auto identity = ResolveToken(p.token.get());
        auto config = Configuration(true);
        config["resident"] = false;
        auto manifest = ModelManifest::Load(Wide(config.at("modelDirectory").get<std::string>()));
        auto liveness = config.value("liveness", std::string("none"));
        RequireLiveness(manifest, liveness);
        Worker worker(config);
        ULONGLONG end = GetTickCount64() + 20000;
        Json last;
        int good = 0;
        while (GetTickCount64() < end && !stop_)
        {
            if (LockedOwner(p.session) != p.sid)
                throw std::runtime_error("enrollment.sessionChanged");
            auto remaining = end > GetTickCount64() ? end - GetTickCount64() : 0;
            if (!remaining)
                break;
            last = worker.Next(stop_, static_cast<DWORD>(remaining));
            if (SessionEpoch(p.session) != epoch)
                throw std::runtime_error("enrollment.sessionChanged");
            CheckFrameLiveness(last, liveness);
            if (last.value("status", "") == "vision.ready" && last.value("live", false))
                good++;
            else
                good = 0;
            if (good >= 2)
            {
                worker.Continue(true);
                break;
            }
            worker.Continue();
        }
        if (good < 2)
            throw std::runtime_error(last.value("status", "vision.timeout"));
        auto nonce = Nonce();
        {
            std::lock_guard lock(storeMutex_);
            pending_ = Pending{identity.sid,
                               nonce,
                               manifest.compatibility,
                               last.at("embedding").get<std::vector<float>>(),
                               GetTickCount64() + 120000,
                               epoch, p.session};
        }
        Json result{{"nonce", nonce}, {"identity", identity}};
        if (last.contains("preview"))
        {
            auto &binary = last["preview"].get_binary();
            result["preview"] = std::vector<BYTE>(binary.begin(), binary.end());
        }
        return result;
    }
    std::unique_lock lock(storeMutex_);
    if (type == Message::ListFaces)
    {
        auto settings = store_.Settings();
        std::string compat;
        try
        {
            compat =
                ModelManifest::Load(ModelDirectory(settings.at("model").get<std::string>())).compatibility;
        }
        catch (...)
        {
        }
        Json faces = Json::array();
        auto rows = store_.ReadFaceRows();
        for (auto &f : rows.usable)
            if (f.sid == p.sid)
                faces.push_back({{"id", f.id},
                                 {"label", f.label},
                                 {"compatible", f.compatibility == compat},
                                 {"createdAt", f.createdAt}});
        for (const auto &f : rows.damaged)
            if (f.sid == p.sid)
                faces.push_back({{"id", f.id}, {"label", f.label}, {"compatible", false},
                                 {"damaged", true}, {"createdAt", f.createdAt}});
        return {{"faces", faces}, {"settings", settings}};
    }
    if (type == Message::CommitEnrollment)
    {
        if (!pending_ || pending_->sid != p.sid || pending_->session != p.session || pending_->nonce != body.at("nonce").get<std::string>() ||
            GetTickCount64() > pending_->expires || pending_->epoch != SessionEpoch(p.session))
            throw std::runtime_error("enrollment.expired");
        auto pending = std::move(*pending_);
        pending_.reset();
        lock.unlock();
        auto identity = ResolveToken(p.token.get());
        auto secret = IncomingPassword(body);
        ValidatePassword(identity, secret);
        FaceTemplate face;
        face.sid = p.sid;
        face.label = body.value("label", "Face");
        face.compatibility = pending.compatibility;
        face.embedding = std::move(pending.embedding);
        lock.lock();
        if (SessionEpoch(p.session) != pending.epoch)
            throw std::runtime_error("enrollment.sessionChanged");
        store_.Enroll(identity, secret, secret.view().empty(), face);
        return {{"saved", true}};
    }
    if (type == Message::UpdatePassword)
    {
        const auto epoch = SessionEpoch(p.session);
        lock.unlock();
        auto identity = ResolveToken(p.token.get());
        auto secret = IncomingPassword(body);
        ValidatePassword(identity, secret);
        lock.lock();
        if (SessionEpoch(p.session) != epoch)
            throw std::runtime_error("enrollment.sessionChanged");
        store_.UpdatePassword(identity, secret, secret.view().empty());
        return {{"saved", true}};
    }
    if (type == Message::RenameFace)
    {
        store_.RenameFace(p.sid, body.at("id").get<int64_t>(), body.at("label").get<std::string>());
        return {{"saved", true}};
    }
    if (type == Message::DeleteFace)
    {
        store_.DeleteFace(p.sid, body.at("id").get<int64_t>());
        return {{"saved", true}};
    }
    if (type == Message::Settings)
    {
        if (body.empty())
            return store_.Settings();
        auto current = store_.Settings();
        const auto id = body.value("model", current.at("model").get<std::string>());
        const auto mode = body.value("liveness", current.value("liveness", std::string("none")));
        const auto manifest = LoadModelForSelection(id, ModelDirectory(id));
        RequireLiveness(manifest, mode);
        auto updated = current;
        updated.update(body);
        if (updated != current)
        {
            store_.Settings(updated);
            const auto applied = store_.Settings();
            if (applied["model"] != current["model"] || applied["resident"] != current["resident"] ||
                applied["liveness"] != current["liveness"] ||
                applied["antispoofThreshold"] != current["antispoofThreshold"] ||
                applied["livenessThreshold"] != current["livenessThreshold"])
                ScheduleResidentRefresh();
        }
        return {{"saved", true}};
    }
    if (type == Message::ActivateModel)
    {
        auto id = body.at("model").get<std::string>();
        if (id != "buffalo_l" && id != "antelopev2")
            throw std::runtime_error("model.unsupported");
        auto manifest = LoadModelForSelection(id, ModelDirectory(id));
        auto settings = store_.Settings();
        auto mode = settings.value("liveness", std::string("none"));
        RequireLiveness(manifest, mode);
        const bool changed = settings["model"] != id;
        settings["model"] = id;
        if (changed)
            store_.Settings(settings);
        if (settings.value("resident", false))
            ScheduleResidentRefresh();
        return {{"saved", true}, {"reenrollmentRequired", true}};
    }
    throw std::runtime_error("ipc.unsupported");
}
void Broker::Authenticate(HANDLE pipe, const Peer &p, const Envelope &request, bool &terminalStarted)
{
    const ULONGLONG started = GetTickCount64();
    const ULONGLONG end = started + auth::TotalMs;
    auto epoch = SessionEpoch(p.session, SessionScope::Authentication);
    if (request.type != Message::BeginAuthentication)
        throw std::runtime_error("auth.notStarted");
    if (!request.attempt)
        throw std::runtime_error("auth.attempt");
    const auto body = Body(request);
    const auto scenario = auth::ValidateScenario(body.at("scenario").get<int>());
    AuthPerformance timing{request, p, started};
    try
    {
        if (auto metrics = body.find("performance"); metrics != body.end())
        {
            timing.providerStart = auth::TimingFields(*metrics, {"selectedToTaskMs", "taskToConnectMs", "connectMs"});
            if (metrics->is_object())
            {
                if (auto automatic = metrics->find("automatic"); automatic != metrics->end() && automatic->is_boolean())
                    timing.providerStart["automatic"] = *automatic;
                for (auto key : {"selectedTick", "taskStartedTick"})
                    if (auto tick = metrics->find(key); tick != metrics->end() &&
                        tick->is_number_unsigned() && tick->get<uint64_t>() <= started)
                        timing.providerStart[key] = *tick;
            }
        }
    }
    catch (...) {}
    const auth::SessionTraceContext context{request.request, request.attempt, p.session, epoch,
                                            static_cast<int>(scenario), started};
    auto trace = [&](const char *event, const char *stage, const char *reason,
                     uint64_t observedEpoch, DWORD activeSession) noexcept {
        try { Log(event, auth::SessionTrace(context, stage, reason, observedEpoch, activeSession, GetTickCount64())); }
        catch (...) { /* Diagnostic failures must not alter authentication. */ }
    };
    trace("auth.contextStarted", "bind", "begin", epoch, WTSGetActiveConsoleSessionId());
    auto rejectSession = [&](const char *stage, const char *reason, uint64_t observedEpoch, DWORD activeSession) {
        trace("auth.contextInvalidated", stage, reason, observedEpoch, activeSession);
        throw std::runtime_error("auth.sessionChanged");
    };
    auto readOwner = [&](const char *stage) {
        const auto activeSession = WTSGetActiveConsoleSessionId();
        const auto observedEpoch = SessionEpoch(p.session, SessionScope::Authentication);
        if (p.session == MAXDWORD)
            rejectSession(stage, "invalidSession", observedEpoch, activeSession);
        if (p.session != activeSession)
            rejectSession(stage, "activeConsoleChanged", observedEpoch, activeSession);
        if (observedEpoch != epoch)
            rejectSession(stage, "epochChanged", observedEpoch, activeSession);
        try { return auth::BoundOwner(scenario, LockedOwner(p.session, true)); }
        catch (...) {
            trace("auth.contextInvalidated", stage, "ownerQueryFailed", observedEpoch, activeSession);
            throw;
        }
    };
    auto owner = readOwner("bind");
    timing.Record("bindMs", started);
    trace("auth.contextBound", "bind", owner.empty() ? "vacantOwner" : "ownerPresent", epoch, WTSGetActiveConsoleSessionId());
    std::unique_lock lease(cameraMutex_, std::try_to_lock);
    if (!lease.owns_lock())
        throw std::runtime_error("camera.busy");
    auto sendProgress = [&](const std::string &status) {
        Envelope progress = request;
        progress.type = Message::Progress;
        SetBody(progress, {{"status", status}});
        try
        {
            WriteEnvelope(pipe, progress, &stop_, auth::TimeLeft(end, auth::ProgressAckMs));
            auto ack = ReadEnvelope(pipe, &stop_, auth::TimeLeft(end, auth::ProgressAckMs));
            if (ack.attempt != request.attempt || ack.request != request.request || ack.session != p.session)
                throw std::runtime_error("ipc.correlation");
            if (ack.type == Message::CancelAuthentication)
                throw std::runtime_error("auth.cancelled");
            if (ack.type != Message::Progress)
                throw std::runtime_error("ipc.type");
        }
        catch (const std::exception &error)
        {
            if (std::string_view(error.what()).starts_with("ipc.timeout") && !auth::Remaining(end, GetTickCount64()))
                throw std::runtime_error("vision.timeout");
            throw;
        }
    };
    timing.stage = "preparing";
    const auto prepareStarted = GetTickCount64();
    sendProgress("provider.preparing");
    auto config = Configuration();
    config["timeoutMs"] = auth::WorkerTimeoutMs;
    config["measureAuth"] = true;
    timing.Record("prepareMs", prepareStarted);
    const bool useResident = config.value("resident", false);
    std::shared_ptr<const ResidentModel> verifiedModel;
    std::shared_ptr<Worker> resident;
    AuthWorkers workers(end);
    std::wstring earlyCaptureSid;
    auto readFaces = [&]() {
        std::lock_guard lock(storeMutex_);
        return store_.ReadFaceRows();
    };
    auto startCapture = [&](const std::wstring &sid, ULONGLONG deadline) {
        auto captureConfig = config;
        captureConfig["frameAclSid"] = Utf8(sid);
        return std::make_unique<Worker>(captureConfig, true, deadline, &stop_);
    };
    if (useResident)
    {
        // The sign-in thread is already running in Broker. If prewarm is
        // close to finishing, let it publish before starting a second model.
        constexpr DWORD ResidentWaitMs = 1200;
        timing.stage = "waitResident";
        const auto waitStarted = GetTickCount64();
        const ULONGLONG waitDeadline = std::min(end, waitStarted + ResidentWaitMs);
        auto candidate = WaitForResident(ResidentSettings(config), waitDeadline, [&](const PreparingVision &preparing) {
            const auto rowsStarted = GetTickCount64();
            const auto rows = readFaces();
            timing.Record("earlyCaptureFaceRowsMs", rowsStarted);
            if (stop_ || !rows.CanMatch(preparing.compatibility, owner) ||
                std::none_of(rows.usable.begin(), rows.usable.end(), [&](const FaceTemplate &face) {
                    return face.compatibility == preparing.compatibility && (owner.empty() || face.sid == owner);
                }) || !auth::Remaining(waitDeadline, GetTickCount64()))
                return;
            if (readOwner("beforeEarlyCapture") != owner)
                rejectSession("beforeEarlyCapture", "ownerChanged", SessionEpoch(p.session, SessionScope::Authentication),
                              WTSGetActiveConsoleSessionId());
            const auto captureStarted = GetTickCount64();
            try
            {
                earlyCaptureSid = preparing.sid;
                workers.capture = startCapture(earlyCaptureSid, waitDeadline);
                timing.Record("earlyCaptureLaunchedFromBeginMs", started);
            }
            catch (const std::exception &error)
            {
                earlyCaptureSid.clear();
                try { Log("auth.earlyCaptureFailed", {{"attempt", request.attempt}, {"error", error.what()}}); }
                catch (...) {}
            }
            timing.Record("earlyCaptureLaunchMs", captureStarted);
        });
        timing.Record("residentWaitMs", waitStarted);
        if (candidate)
            timing.Record("residentReadyObservedFromBeginMs", started);
        if (stop_)
            throw std::runtime_error("service.stopping");
        if (candidate && candidate->files)
        {
            timing.stage = "checkModelFiles";
            const auto checkStarted = GetTickCount64();
            if (ResidentFilesMatch(*candidate))
            {
                resident = candidate->worker;
                verifiedModel = std::move(candidate);
            }
            else
                ScheduleResidentRefresh();
            timing.Record("modelIdentityCheckMs", checkStarted);
        }
    }
    if (workers.capture && (!resident || resident->Sid() != earlyCaptureSid))
    {
        workers.capture->Invalidate();
        workers.capture.reset();
        timing.Record("earlyCaptureDiscardedFromBeginMs", started);
    }
    const auto liveness = config.value("liveness", std::string("none"));
    ModelManifest manifest;
    auto verifyModel = [&] {
        timing.stage = "verifyModel";
        const auto verifyStarted = GetTickCount64();
        manifest = ModelManifest::Load(Wide(config.at("modelDirectory").get<std::string>()));
        RequireLiveness(manifest, liveness);
        timing.Record("modelVerifyMs", verifyStarted);
    };
    if (verifiedModel)
        manifest = verifiedModel->manifest;
    else
    {
        verifyModel();
        if (useResident)
            resident = FindVerifiedResident(ResidentSettings(config), manifest);
    }
    try { timing.durations["modelVerification"] = verifiedModel ? "residentVerified" : "full"; } catch (...) {}
    timing.stage = "readFaceRows";
    const auto facesStarted = GetTickCount64();
    const auto rows = readFaces();
    timing.Record("readFaceRowsMs", facesStarted);
    if (!rows.damaged.empty())
        Log("store.facesDamaged", {{"count", rows.damaged.size()}});
    if (!rows.CanMatch(manifest.compatibility, owner))
        throw std::runtime_error("store.facesDamaged");
    const auto &faces = rows.usable;
    Attempt attempt;
    attempt.Begin(request.attempt, p.session);
    attempt.Transition(request.attempt, p.session, AuthState::Capturing);
    timing.stage = "startWorker";
    const auto workerStarted = GetTickCount64();
    timing.workerMode = resident ? "resident" : useResident ? "coldNoResident" : "cold";
    if (resident)
    {
        try
        {
            const bool early = static_cast<bool>(workers.capture);
            if (!early)
                workers.capture = startCapture(resident->Sid(), end);
            resident->StartSession(*workers.capture, ++residentSessionSequence_, config.value("rotation", 0),
                                   auth::TimeLeft(end, 2000), &stop_);
            workers.active = resident.get();
            if (early)
                timing.Record("earlyCaptureAttachedFromBeginMs", started);
        }
        catch (const std::exception &error)
        {
            timing.workerMode = "coldAfterResidentFailure";
            Log("resident.sessionFailed", {{"error", error.what()}});
            resident->Invalidate();
            if (workers.capture)
                workers.capture->Invalidate();
            workers.capture.reset();
            resident.reset();
            ScheduleResidentRefresh();
        }
    }
    if (!workers.active)
    {
        if (verifiedModel)
        {
            // The cached manifest belongs to the resident that failed.
            // Validate the on-disk model again before using a fresh worker.
            const auto previous = manifest.document;
            verifyModel();
            if (manifest.document != previous)
                throw std::runtime_error("model.changed");
            verifiedModel.reset();
            try { timing.durations["modelVerification"] = "fullAfterResidentFailure"; } catch (...) {}
            timing.stage = "startWorker";
        }
        auto fallback = config;
        fallback["resident"] = false;
        workers.attempt = std::make_unique<Worker>(fallback, false, end, &stop_);
        workers.active = workers.attempt.get();
    }
    Worker &worker = *workers.active;
    timing.Record("workerSetupMs", workerStarted);
    int consecutive = 0;
    std::string candidate;
    ProgressStatusGate progressGate;
    double lastLivenessScore = 0, lastAntiSpoofScore = 0;
    timing.stage = "frames";
    while (GetTickCount64() < end && !stop_)
    {
        if (readOwner("beforeFrame") != owner)
            rejectSession("beforeFrame", "ownerChanged", SessionEpoch(p.session, SessionScope::Authentication), WTSGetActiveConsoleSessionId());
        auto remaining = end > GetTickCount64() ? end - GetTickCount64() : 0;
        if (!remaining)
            break;
        Json frame;
        try
        {
            frame = worker.Next(stop_, static_cast<DWORD>(std::min<uint64_t>(remaining, auth::WorkerTimeoutMs)));
        }
        catch (const std::exception &error)
        {
            const std::string message = error.what();
            if (message.starts_with("ipc.timeout") || message.starts_with("ipc.transfer") ||
                message.starts_with("ipc.disconnected") || message.starts_with("ipc.result"))
            {
                Log("auth.workerFailed", {{"error", message}});
                // If the attempt deadline itself expired, report the real
                // recognition timeout. A worker failure before that deadline is
                // a transport/service failure and must stay distinct.
                if (message.starts_with("ipc.timeout") && GetTickCount64() >= end)
                    throw std::runtime_error("vision.timeout");
                throw std::runtime_error(message);
            }
            throw;
        }
        const auto frameEpoch = SessionEpoch(p.session, SessionScope::Authentication);
        timing.ObserveWorker(frame);
        if (frameEpoch != epoch)
            rejectSession("afterFrame", "epochChanged", frameEpoch, WTSGetActiveConsoleSessionId());
        if (frame.contains("livenessScore") && frame["livenessScore"].is_number())
            lastLivenessScore = frame["livenessScore"].get<double>();
        if (frame.contains("antiSpoofScore") && frame["antiSpoofScore"].is_number())
            lastAntiSpoofScore = frame["antiSpoofScore"].get<double>();
        if ((liveness == "antispoof" || liveness == "blink") && lastAntiSpoofScore == 0)
            lastAntiSpoofScore = lastLivenessScore;
        const bool antiFailed =
            frame.contains("embedding") && frame.value("status", std::string{}) == "liveness.antispoofFailed";
        if (antiFailed)
        {
            // Stop the camera and session as soon as anti-spoofing rejects a
            // frame. A resident Vision process stays loaded for the next attempt.
            workers.Stop();
            throw std::runtime_error("liveness.antispoofFailed");
        }
        std::optional<Match> match;
        if (frame.contains("embedding"))
        {
            CheckFrameLiveness(frame, liveness);
            if (frame.at("compatibility") != manifest.compatibility)
                throw std::runtime_error("model.compatibility");
            match = MatchFace(frame.at("embedding").get<std::vector<float>>(), faces, manifest.compatibility,
                              manifest.threshold, manifest.margin, owner);
        }
        if (match && frame.value("live", false))
        {
            consecutive = candidate == match->sid ? consecutive + 1 : 1;
            candidate = match->sid;
        }
        else
            consecutive = 0;
        if (consecutive >= 2)
        {
            timing.Record("matchFromBeginMs", started);
            timing.stage = "stopCapture";
            const auto stopStarted = GetTickCount64();
            workers.Stop();
            timing.Record("stopCaptureMs", stopStarted);
            timing.stage = "sendCredential";
            const auto credentialStarted = GetTickCount64();
            attempt.Transition(request.attempt, p.session, AuthState::Verifying);
            if (verifiedModel)
            {
                timing.stage = "recheckModelFiles";
                const auto recheckStarted = GetTickCount64();
                const bool unchanged = ResidentFilesMatch(*verifiedModel);
                timing.Record("modelIdentityRecheckMs", recheckStarted);
                if (!unchanged)
                {
                    ScheduleResidentRefresh();
                    throw std::runtime_error("model.changed");
                }
            }
            timing.stage = "sendCredential";
            Identity identity;
            Secret password;
            if (readOwner("beforeCredentialRead") != owner)
                rejectSession("beforeCredentialRead", "ownerChanged", SessionEpoch(p.session, SessionScope::Authentication), WTSGetActiveConsoleSessionId());
            if (!owner.empty() && candidate != owner)
                rejectSession("beforeCredentialRead", "candidateOwnerMismatch", SessionEpoch(p.session, SessionScope::Authentication), WTSGetActiveConsoleSessionId());
            auth::TimeLeft(end);
            {
                std::lock_guard lock(storeMutex_);
                auto stored = store_.Account(candidate);
                identity = ResolveSid(candidate, &stored);
                password = store_.Password(candidate);
            }
            if (readOwner("afterCredentialRead") != owner)
                rejectSession("afterCredentialRead", "ownerChanged", SessionEpoch(p.session, SessionScope::Authentication), WTSGetActiveConsoleSessionId());
            attempt.Transition(request.attempt, p.session, AuthState::ReadyToSubmit);
            auto encrypted = ProtectBytes({reinterpret_cast<const BYTE *>(password.c_str()),
                                           (password.view().size() + 1) * sizeof(wchar_t)});
            Envelope result = request;
            result.type = Message::AuthenticationResult;
            SetBody(result, {{"ok", true}, {"identity", identity}, {"credential", encrypted}});
            if (readOwner("beforeCredentialDelivery") != owner)
                rejectSession("beforeCredentialDelivery", "ownerChanged", SessionEpoch(p.session, SessionScope::Authentication), WTSGetActiveConsoleSessionId());
            const auto deliveryTimeout = auth::TimeLeft(end, auth::TerminalAckMs);
            terminalStarted = true;
            WriteEnvelope(pipe, result, &stop_, deliveryTimeout);
            attempt.Transition(request.attempt, p.session, AuthState::Submitted);
            timing.Record("credentialHandoffMs", credentialStarted);
            timing.Record("handoffFromBeginMs", started);
            timing.stage = "submission";
            const auto submittedAt = GetTickCount64();
            try
            {
                auto submitted = ReadEnvelope(pipe, &stop_, auth::SubmissionAckMs);
                if (submitted.type != Message::SubmissionResult || submitted.attempt != request.attempt ||
                    submitted.session != p.session || submitted.request != request.request)
                    throw std::runtime_error("auth.submission");
                attempt.Transition(request.attempt, p.session,
                                   Body(submitted).value("accepted", false) ? AuthState::Completed
                                                                            : AuthState::Failed);
                auto reported = Body(submitted);
                timing.Record("submissionWaitMs", submittedAt);
                timing.outcome = reported.value("accepted", false) ? "accepted" : "rejected";
                try
                {
                    if (auto metrics = reported.find("performance"); metrics != reported.end())
                        timing.providerSubmission = auth::TimingFields(*metrics, {"taskToReadyMs", "readyToNotifyMs",
                            "readyToSerializationMs", "serializeMs", "returnToReportMs"});
                }
                catch (...) {}
                Log("auth.submissionReported",
                    {{"status", reported.value("status", uint32_t(0))},
                     {"substatus", reported.value("substatus", uint32_t(0))},
                     {"liveness", liveness},
                     {"livenessScore", lastLivenessScore},
                     {"antiSpoofScore", lastAntiSpoofScore},
                     {"threshold", config.value("antispoofThreshold", DefaultAntiSpoofThreshold)},
                     {"livenessThreshold",
                      config.value("livenessThreshold", DefaultLivenessProbability)}});
            }
            catch (...)
            {
                timing.outcome = "submissionUnreported";
                timing.Record("submissionWaitMs", submittedAt);
                Log("auth.submissionUnreported",
                    {{"liveness", liveness},
                     {"livenessScore", lastLivenessScore},
                     {"antiSpoofScore", lastAntiSpoofScore},
                     {"threshold", config.value("antispoofThreshold", DefaultAntiSpoofThreshold)},
                     {"livenessThreshold",
                      config.value("livenessThreshold", DefaultLivenessProbability)}});
            }
            return;
        }
        const auto progressStatus =
            antiFailed                            ? std::string("liveness.antispoofFailed")
            : match && frame.value("live", false) ? std::string("vision.recognizing")
            : match                               ? frame.value("status", "vision.recognizing")
            : frame.contains("embedding")          ? std::string("vision.noMatch")
                                                  : frame.value("status", "vision.noFace");
        // A match becomes terminal only after two consecutive live frames. Until
        // then show "recognizing", never a success-looking status. Also debounce
        // transient multi-face/no-face frames so the overlay does not alternate.
        sendProgress(progressGate.Update(progressStatus));
        try
        {
            worker.Continue(false, 0, auth::TimeLeft(end, 2000), &stop_);
        }
        catch (const std::exception &error)
        {
            Log("auth.workerFailed", {{"error", error.what()}});
            throw;
        }
    }
    throw std::runtime_error("vision.timeout");
}
void Broker::Serve(HANDLE pipe, bool auth)
{
    while (!stop_)
    {
        try
        {
            AcceptListener(pipe, stop_);
            Envelope request;
            bool received = false;
            bool responseSent = false;
            try
            {
                request = ReadEnvelope(pipe, &stop_, auth ? auth::ConnectMs : 1500);
                auto peer = InspectPeer(pipe);
                received = !auth;
                Authorize(peer, auth, request.type, request.session);
                received = true;
                if (auth && request.type == Message::ClaimAutomaticAttempt)
                {
                    const auto body = Body(request);
                    const uint64_t generation = body.value("generation", uint64_t(0));
                    const DWORD session = body.value("session", DWORD(0));
                    bool enabled = false;
                    {
                        std::lock_guard lock(storeMutex_);
                        enabled = store_.Settings().value("coldBootAuto", true);
                    }
                    const bool allowed =
                        enabled && session != MAXDWORD && session == peer.session &&
                        session == WTSGetActiveConsoleSessionId() && login_entry::TryClaim(generation, session);
                    Log("auth.autoClaim",
                        {{"session", peer.session},
                         {"generation", generation},
                         {"allowed", allowed}});
                    Envelope response = request;
                    SetBody(response, {{"ok", true}, {"allowed", allowed}});
                    responseSent = true;
                    WriteEnvelope(pipe, response, &stop_, 2000);
                    ReadEnvelope(pipe, &stop_, 2000);
                }
                else if (auth)
                    Authenticate(pipe, peer, request, responseSent);
                else
                {
                    Envelope response = request;
                    SetBody(response, {{"ok", true}, {"data", Manage(peer, request.type, Body(request))}});
                    responseSent = true;
                    WriteEnvelope(pipe, response, &stop_, 3000);
                    auto receipt = ReadEnvelope(pipe, &stop_, 3000);
                    if (receipt.type != Message::Progress || receipt.request != request.request ||
                        receipt.session != request.session)
                        throw std::runtime_error("ipc.receipt");
                }
            }
            catch (const std::exception &e)
            {
                const auto code = auth::FailureKey(e.what());
                Log("request.failed",
                    {{"code", code}, {"error", e.what()}, {"operation", static_cast<int>(request.type)},
                     {"attempt", request.attempt}});
                if (received && !responseSent)
                {
                    if (auth)
                    {
                        // Terminal failure is a first-class message with an explicit
                        // receipt. Do not rely on a sleep or on the provider observing
                        // the pipe close after the frame.
                        const auto delivery = auth::DeliverFailure(pipe, request, code, &stop_);
                        if (!delivery.acknowledged)
                            Log("auth.terminalAckFailed",
                                {{"attempt", request.attempt}, {"error", delivery.error}});
                        Log("auth.terminal",
                            {{"attempt", request.attempt}, {"code", code},
                             {"kind", auth::FailureKind(code)}, {"written", delivery.written},
                             {"acknowledged", delivery.acknowledged}});
                    }
                    else
                    {
                        try
                        {
                            Envelope response = request;
                            SetBody(response, {{"ok", false}, {"error", e.what()}});
                            WriteEnvelope(pipe, response, &stop_, 2000);
                            ReadEnvelope(pipe, &stop_, 2000);
                        }
                        catch (...)
                        {
                        }
                    }
                }
            }
            DisconnectNamedPipe(pipe);
        }
        catch (const std::exception &)
        {
            DisconnectNamedPipe(pipe);
            if (!stop_)
                Sleep(100);
        }
    }
}
void Broker::Run()
{
    Log("service.started");
    constexpr DWORD ManagementInstances = 4;
    auto authPipe = CreateListener(AuthPipe, true, true, 1);
    std::vector<Handle> managementPipes;
    for (DWORD index = 0; index < ManagementInstances; ++index)
        managementPipes.push_back(CreateListener(ManagementPipe, false, index == 0, ManagementInstances));
    std::vector<std::jthread> management;
    std::jthread resident;
    try
    {
        for (auto &listener : managementPipes)
            management.emplace_back([this, pipe = std::move(listener)] { Serve(pipe.get(), false); });
        resident = std::jthread([this] { RunResidentMaintenance(); });
        Serve(authPipe.get(), true);
    }
    catch (...)
    {
        stop_ = true;
        residentChanged_.notify_all();
        throw;
    }
    residentChanged_.notify_all();
    management.clear();
    resident.join();
    StopEnrollment();
    Log("service.stopped");
}
} // namespace fl
