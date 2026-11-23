#pragma once
#include "session_epochs.hpp"
#include "storage.hpp"
#include "protocol.hpp"
#include "model.hpp"
#include <array>
#include <mutex>
#include <thread>
#include <set>
#include <condition_variable>
#include <functional>
#include <map>
namespace fl
{
class Worker
{
    struct DesktopResources
    {
        HWINSTA station = nullptr;
        HDESK desktop = nullptr;
        ~DesktopResources()
        {
            if (desktop)
                CloseDesktop(desktop);
            if (station)
                CloseWindowStation(station);
        }
    } desktop_;
    Handle pipe_, process_, job_, frame_;
    std::unique_ptr<Worker> capture_;
    bool captureOnly_ = false;
    bool resident_ = false;
    std::atomic_uint64_t residentSession_ = 0;
    std::atomic_bool unusable_ = false;
    std::wstring workerSid_;

  public:
    Worker(const Json &, bool captureOnly = false, ULONGLONG deadline = 0, std::atomic_bool *stop = nullptr);
    ~Worker();
    Json Next(std::atomic_bool &, DWORD timeout = 30000);
    void Continue(bool stop = false, uint64_t captureEpoch = 0, DWORD timeout = 2000,
                  std::atomic_bool *cancel = nullptr);
    void WaitReady(DWORD timeout, std::atomic_bool *stop);
    void StartSession(Worker &capture, uint64_t generation, int rotation, DWORD timeout, std::atomic_bool *stop);
    void EndSession(ULONGLONG deadline = 0);
    void Invalidate() noexcept;
    bool Alive() const;
    bool Active() const
    {
        return residentSession_.load() != 0;
    }
    const std::wstring &Sid() const
    {
        return workerSid_;
    }
};
class Broker
{
    Store store_;
    std::mutex storeMutex_, cameraMutex_;
    std::mutex residentMutex_;
    std::condition_variable residentChanged_;
    struct ModelFileStamp
    {
        std::wstring name;
        ULONGLONG volume;
        std::array<BYTE, 16> id;
        LONGLONG size, written, changed;
        bool operator==(const ModelFileStamp &) const = default;
    };
    using ModelFileStamps = std::vector<ModelFileStamp>;
    struct ResidentModel
    {
        std::shared_ptr<Worker> worker;
        Json settings;
        ModelManifest manifest;
        std::optional<ModelFileStamps> files;
    };
    std::shared_ptr<const ResidentModel> resident_;
    std::optional<Json> residentPreparingSettings_;
    struct PreparingVision
    {
        std::wstring sid;
        std::string compatibility;
    };
    std::optional<PreparingVision> residentPreparingVision_;
    bool residentPreparing_ = false;
    bool residentRefreshPending_ = true;
    uint64_t residentSessionSequence_ = 0;
    std::atomic_bool &stop_;
    std::mutex sessionEpochMutex_, bootEvidenceMutex_;
    std::map<DWORD, SessionEpochs> sessionEpochs_;
    uint64_t SessionEpoch(DWORD session, SessionScope scope = SessionScope::Enrollment);
    struct Pending
    {
        std::string sid, nonce, compatibility;
        std::vector<float> embedding;
        ULONGLONG expires = 0;
        uint64_t epoch = 0;
        DWORD session = 0;
    };
    std::optional<Pending> pending_;
    struct Enrollment
    {
        std::string token, sid, nonce;
        DWORD session = 0;
        bool compactPreview = false;
        std::atomic_bool cancel = false, capture = false, finished = false;
        std::atomic_uint64_t heartbeat = GetTickCount64();
        std::atomic_uint64_t captureRequested = 0;
        std::atomic<double> displayFps = 0;
        std::mutex mutex;
        Json displayLatency = Json::object();
        Json latest{{"state", "preparing"}, {"status", "camera.warming"}, {"sequence", 0}};
    };
    std::mutex enrollmentMutex_;
    std::mutex enrollmentCommands_;
    std::shared_ptr<Enrollment> enrollment_;
    std::thread enrollmentThread_;
    Json previewPerformance_ = Json::object();
    std::mutex diagnosticModelMutex_;
    std::filesystem::path diagnosticModelPath_;
    std::optional<ModelManifest> diagnosticModel_;
    Json diagnosticFileStamps_;
    ULONGLONG diagnosticRetryAt_ = 0;
    std::optional<ModelManifest> DiagnosticModel(const std::filesystem::path &directory);
    void StopEnrollment();
    void Preview(std::shared_ptr<Enrollment>, Identity, Json, uint64_t);
    Json Configuration(bool preview = false);
    Json Manage(const Peer &, Message, const Json &);
    void Authenticate(HANDLE, const Peer &, const Envelope &, bool &terminalStarted);
    void Serve(HANDLE, bool auth);
    void RefreshBootEvidence(const char *reason, DWORD session);
    void ScheduleResidentRefresh();
    void RunResidentMaintenance();
    static std::optional<ModelFileStamps> ReadModelFileStamps(const std::filesystem::path &, const Json &) noexcept;
    static bool ResidentFilesMatch(const ResidentModel &) noexcept;
    std::shared_ptr<const ResidentModel> WaitForResident(const Json &settings, ULONGLONG deadline,
        const std::function<void(const PreparingVision &)> &onPreparing);
    std::shared_ptr<Worker> FindVerifiedResident(const Json &settings, const ModelManifest &);
    std::string ResidentStatus(bool configured, const std::optional<Json> &expected);

  public:
    explicit Broker(std::atomic_bool &stop) : store_(DataDir() / "accounts.sqlite"), stop_(stop)
    {
    }
    ~Broker();
    void InitializeLoginEntry();
    void PowerResume();
    void Run();
    void SessionChanged(DWORD event, DWORD session, ULONGLONG receivedTick = 0);
};
} // namespace fl
