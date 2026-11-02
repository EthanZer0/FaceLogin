#include "fl/broker.hpp"
#include "fl/preview.hpp"
#include <wtsapi32.h>
#include <bcrypt.h>
#include <deque>
#include <cstdio>
namespace fl
{
void Broker::SessionChanged(DWORD event, DWORD session)
{
    if (event == WTS_SESSION_LOGOFF || event == WTS_SESSION_LOCK || event == WTS_REMOTE_DISCONNECT ||
        event == WTS_CONSOLE_DISCONNECT)
    {
        sessionEpoch_++;
        std::lock_guard lock(enrollmentMutex_);
        if (enrollment_ && enrollment_->session == session)
            enrollment_->cancel = true;
    }
    if (event == WTS_SESSION_LOGOFF)
    {
        std::lock_guard lock(autoMutex_);
        autoClaims_.erase(session);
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
std::string LockedOwner(DWORD session)
{
    HANDLE raw = nullptr;
    if (!WTSQueryUserToken(session, &raw))
    {
        LPWSTR user = nullptr;
        DWORD bytes = 0;
        Check(WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session, WTSUserName, &user, &bytes),
              "auth.sessionOwner");
        bool empty = !user || !*user;
        WTSFreeMemory(user);
        if (empty)
            return {};
        throw std::runtime_error("auth.sessionOwner");
    }
    Handle token(raw);
    return TokenSid(raw);
}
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
} // namespace
Json Broker::Configuration(bool preview)
{
    std::lock_guard lock(storeMutex_);
    auto j = store_.Settings();
    auto model = j.at("model").get<std::string>();
    j["modelDirectory"] = Utf8(ModelDirectory(model).wstring());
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
        config["asyncPreview"] = true;
        config["timeoutMs"] = 120000;
        Worker worker(config);
        auto deadline = GetTickCount64() + 110000;
        while (!session->cancel && !stop_ && GetTickCount64() < deadline)
        {
            auto frame = worker.Next(session->cancel);
            if (session->cancel || stop_)
                break;
            if (sessionEpoch_ != epoch || LockedOwner(session->session) != session->sid)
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
                            if (session->cancel || sessionEpoch_ != epoch)
                                throw std::runtime_error("enrollment.sessionChanged");
                            pending_ = Pending{
                                identity.sid,           nonce,
                                manifest.compatibility, frame.at("embedding").get<std::vector<float>>(),
                                now + 120000,           epoch};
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
                        Log("enrollment.captured");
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
Json Broker::Manage(const Peer &p, Message type, const Json &body)
{
    if (type == Message::ListCameras)
    {
        auto config = Configuration();
        config["probe"] = true;
        config["enumerateOnly"] = true;
        Worker probe(config);
        return {{"cameras", probe.Next(stop_).at("devices")}};
    }
    if (type == Message::StartPreview)
    {
        auto identity = ResolveToken(p.token.get());
        {
            std::lock_guard lock(enrollmentMutex_);
            if (enrollment_ && !enrollment_->finished && enrollment_->sid != p.sid)
                throw std::runtime_error("camera.busy");
        }
        StopEnrollment();
        auto config = Configuration(true);
        ModelManifest::Load(Wide(config.at("modelDirectory").get<std::string>()));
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
        enrollmentThread_ = std::thread([this, session, identity, config, epoch = sessionEpoch_.load()] {
            Preview(session, identity, config, epoch);
        });
        return {{"token", session->token}};
    }
    if (type == Message::EnrollmentStatus || type == Message::CaptureEnrollment ||
        type == Message::CancelEnrollment)
    {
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
    if (type == Message::Health || type == Message::Diagnostics)
    {
        auto settings = Configuration();
        Json status{{"version", "3.0.0"},
                    {"model", settings["model"]},
                    {"liveness", settings["liveness"]},
                    {"identity", p.system ? Json::object() : Json(ResolveToken(p.token.get()))},
                    {"modelReady", false}};
        try
        {
            auto m = ModelManifest::Load(Wide(settings.at("modelDirectory").get<std::string>()));
            status["modelReady"] = true;
            status["compatibility"] = m.compatibility;
        }
        catch (const std::exception &e)
        {
            status["modelError"] = e.what();
        }
        if (type == Message::Diagnostics)
        {
            std::ifstream input(DataDir() / "logs" / "broker.jsonl");
            std::string line;
            std::deque<Json> lines;
            while (std::getline(input, line))
            {
                auto parsed = Json::parse(line, nullptr, false);
                if (!parsed.is_discarded())
                    lines.push_back(parsed);
                if (lines.size() > 100)
                    lines.pop_front();
            }
            status["events"] = lines;
            {
                std::lock_guard lock(enrollmentMutex_);
                status["previewPerformance"] = previewPerformance_;
            }
            std::unique_lock lease(cameraMutex_, std::try_to_lock);
            if (lease.owns_lock())
            {
                try
                {
                    settings["probe"] = true;
                    settings["validateInference"] = status.value("modelReady", false);
                    settings["validateCapture"] = body.value("validateCapture", false);
                    Worker probe(settings);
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
        auto epoch = sessionEpoch_.load();
        std::unique_lock lease(cameraMutex_, std::try_to_lock);
        if (!lease.owns_lock())
            throw std::runtime_error("camera.busy");
        auto identity = ResolveToken(p.token.get());
        auto config = Configuration(true);
        auto manifest = ModelManifest::Load(Wide(config.at("modelDirectory").get<std::string>()));
        Worker worker(config);
        ULONGLONG end = GetTickCount64() + 20000;
        Json last;
        int good = 0;
        while (GetTickCount64() < end && !stop_)
        {
            if (LockedOwner(p.session) != p.sid)
                throw std::runtime_error("enrollment.sessionChanged");
            last = worker.Next(stop_);
            if (sessionEpoch_ != epoch)
                throw std::runtime_error("enrollment.sessionChanged");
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
                               epoch};
        }
        Json result{{"nonce", nonce}, {"identity", identity}};
        if (last.contains("preview"))
        {
            auto &binary = last["preview"].get_binary();
            result["preview"] = std::vector<BYTE>(binary.begin(), binary.end());
        }
        return result;
    }
    std::lock_guard lock(storeMutex_);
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
        for (auto &f : store_.Faces())
            if (f.sid == p.sid)
                faces.push_back({{"id", f.id},
                                 {"label", f.label},
                                 {"compatible", f.compatibility == compat},
                                 {"createdAt", f.createdAt}});
        return {{"faces", faces}, {"settings", settings}};
    }
    if (type == Message::CommitEnrollment)
    {
        if (!pending_ || pending_->sid != p.sid || pending_->nonce != body.at("nonce").get<std::string>() ||
            GetTickCount64() > pending_->expires || pending_->epoch != sessionEpoch_)
            throw std::runtime_error("enrollment.expired");
        auto pending = std::move(*pending_);
        pending_.reset();
        auto identity = ResolveToken(p.token.get());
        auto secret = IncomingPassword(body);
        ValidatePassword(identity, secret);
        FaceTemplate face;
        face.sid = p.sid;
        face.label = body.value("label", "Face");
        face.compatibility = pending.compatibility;
        face.embedding = std::move(pending.embedding);
        store_.Enroll(identity, secret, secret.view().empty(), face);
        return {{"saved", true}};
    }
    if (type == Message::UpdatePassword)
    {
        auto identity = ResolveToken(p.token.get());
        auto secret = IncomingPassword(body);
        ValidatePassword(identity, secret);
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
        if (body.value("model", current.at("model").get<std::string>()) !=
            current.at("model").get<std::string>())
            throw std::runtime_error("model.useActivation");
        store_.Settings(body);
        return {{"saved", true}};
    }
    if (type == Message::ActivateModel)
    {
        auto id = body.at("model").get<std::string>();
        if (id != "buffalo_l" && id != "antelopev2")
            throw std::runtime_error("model.unsupported");
        ModelManifest::Load(ModelDirectory(id));
        auto settings = store_.Settings();
        settings["model"] = id;
        store_.Settings(settings);
        return {{"saved", true}, {"reenrollmentRequired", true}};
    }
    throw std::runtime_error("ipc.unsupported");
}
void Broker::Authenticate(HANDLE pipe, const Peer &p, const Envelope &request)
{
    auto epoch = sessionEpoch_.load();
    if (request.type != Message::BeginAuthentication)
        throw std::runtime_error("auth.notStarted");
    if (!request.attempt)
        throw std::runtime_error("auth.attempt");
    auto original = Body(request);
    auto owner = LockedOwner(p.session);
    std::unique_lock lease(cameraMutex_, std::try_to_lock);
    if (!lease.owns_lock())
        throw std::runtime_error("camera.busy");
    auto config = Configuration();
    auto manifest = ModelManifest::Load(Wide(config.at("modelDirectory").get<std::string>()));
    std::vector<FaceTemplate> faces;
    {
        std::lock_guard lock(storeMutex_);
        faces = store_.Faces();
    }
    Attempt attempt;
    attempt.Begin(request.attempt, p.session);
    attempt.Transition(request.attempt, p.session, AuthState::Capturing);
    Worker worker(config);
    int consecutive = 0;
    std::string candidate;
    ULONGLONG end = GetTickCount64() + 20000;
    Json final;
    while (GetTickCount64() < end && !stop_)
    {
        if (LockedOwner(p.session) != owner)
            throw std::runtime_error("auth.sessionChanged");
        auto frame = worker.Next(stop_);
        if (sessionEpoch_ != epoch)
            throw std::runtime_error("auth.sessionChanged");
        std::optional<Match> match;
        if (frame.contains("embedding"))
        {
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
            worker.Continue(true);
            attempt.Transition(request.attempt, p.session, AuthState::Verifying);
            Identity identity;
            Secret password;
            {
                std::lock_guard lock(storeMutex_);
                auto stored = store_.Account(candidate);
                identity = ResolveSid(candidate, &stored);
                password = store_.Password(candidate);
            }
            if (LockedOwner(p.session) != owner)
                throw std::runtime_error("auth.sessionChanged");
            attempt.Transition(request.attempt, p.session, AuthState::ReadyToSubmit);
            auto encrypted = ProtectBytes({reinterpret_cast<const BYTE *>(password.c_str()),
                                           (password.view().size() + 1) * sizeof(wchar_t)});
            Envelope result = request;
            result.type = Message::AuthenticationResult;
            SetBody(result, {{"ok", true}, {"identity", identity}, {"credential", encrypted}});
            WriteEnvelope(pipe, result, &stop_);
            attempt.Transition(request.attempt, p.session, AuthState::Submitted);
            try
            {
                auto submitted = ReadEnvelope(pipe, &stop_, 10000);
                if (submitted.type != Message::SubmissionResult || submitted.attempt != request.attempt ||
                    submitted.session != p.session || submitted.request != request.request)
                    throw std::runtime_error("auth.submission");
                attempt.Transition(request.attempt, p.session,
                                   Body(submitted).value("accepted", false) ? AuthState::Completed
                                                                            : AuthState::Failed);
                auto reported = Body(submitted);
                Log("auth.submissionReported", {{"status", reported.value("status", uint32_t(0))},
                                                {"substatus", reported.value("substatus", uint32_t(0))}});
            }
            catch (...)
            {
                Log("auth.submissionUnreported");
            }
            return;
        }
        Envelope progress = request;
        progress.type = Message::Progress;
        SetBody(progress,
                {{"status", match                         ? frame.value("status", "vision.ready")
                            : frame.contains("embedding") ? "vision.noMatch"
                                                          : frame.value("status", "vision.noFace")}});
        WriteEnvelope(pipe, progress, &stop_);
        auto ack = ReadEnvelope(pipe, &stop_, 3000);
        if (ack.attempt != request.attempt || ack.session != p.session || ack.request != request.request ||
            ack.type == Message::CancelAuthentication)
            throw std::runtime_error("auth.cancelled");
        if (ack.type != Message::Progress)
            throw std::runtime_error("ipc.type");
        worker.Continue();
    }
    throw std::runtime_error("vision.timeout");
}
void Broker::Serve(bool auth)
{
    while (!stop_)
    {
        try
        {
            auto pipe = Listen(auth ? AuthPipe : ManagementPipe, auth, stop_);
            Envelope request;
            bool received = false;
            bool responseSent = false;
            try
            {
                request = ReadEnvelope(pipe.get(), &stop_);
                received = true;
                auto peer = InspectPeer(pipe.get());
                Authorize(peer, auth, request.type, request.session);
                if (auth && request.type == Message::ClaimAutomaticAttempt)
                {
                    bool allowed = false;
                    {
                        std::scoped_lock lock(storeMutex_, autoMutex_);
                        if (store_.Settings().value("coldBootAuto", true) &&
                            LockedOwner(peer.session).empty() && !store_.Faces().empty())
                            allowed = autoClaims_.insert(peer.session).second;
                    }
                    Envelope response = request;
                    SetBody(response, {{"ok", true}, {"allowed", allowed}});
                    WriteEnvelope(pipe.get(), response, &stop_);
                    responseSent = true;
                    ReadEnvelope(pipe.get(), &stop_, 2000);
                }
                else if (auth)
                    Authenticate(pipe.get(), peer, request);
                else
                {
                    Envelope response = request;
                    SetBody(response, {{"ok", true}, {"data", Manage(peer, request.type, Body(request))}});
                    WriteEnvelope(pipe.get(), response, &stop_);
                    responseSent = true;
                    auto receipt = ReadEnvelope(pipe.get(), &stop_, 3000);
                    if (receipt.type != Message::Progress || receipt.request != request.request ||
                        receipt.session != request.session)
                        throw std::runtime_error("ipc.receipt");
                }
            }
            catch (const std::exception &e)
            {
                auto code = std::string(e.what());
                code = code.substr(0, code.find_first_of(":;"));
                Log("request.failed", {{"code", code}, {"operation", static_cast<int>(request.type)}});
                if (received && !responseSent)
                {
                    try
                    {
                        Envelope response = request;
                        response.type = auth ? Message::AuthenticationResult : request.type;
                        SetBody(response, {{"ok", false}, {"error", e.what()}});
                        WriteEnvelope(pipe.get(), response, &stop_, 2000);
                        if (!auth)
                            ReadEnvelope(pipe.get(), &stop_, 2000);
                    }
                    catch (...)
                    {
                    }
                }
            }
            DisconnectNamedPipe(pipe.get());
        }
        catch (const std::exception &)
        {
            if (!stop_)
                Sleep(100);
        }
    }
}
void Broker::Run()
{
    Log("service.started");
    std::thread auth([this] { Serve(true); });
    Serve(false);
    auth.join();
    StopEnrollment();
    Log("service.stopped");
}
} // namespace fl
