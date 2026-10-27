#pragma once
#include "storage.hpp"
#include "protocol.hpp"
#include "model.hpp"
#include <mutex>
#include <thread>
#include <set>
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

  public:
    Worker(const Json &, bool captureOnly = false);
    ~Worker();
    Json Next(std::atomic_bool &);
    void Continue(bool stop = false, uint64_t captureEpoch = 0);
};
class Broker
{
    Store store_;
    std::mutex storeMutex_, cameraMutex_;
    std::atomic_bool &stop_;
    std::mutex autoMutex_;
    std::set<DWORD> autoClaims_;
    std::atomic_uint64_t sessionEpoch_ = 0;
    struct Pending
    {
        std::string sid, nonce, compatibility;
        std::vector<float> embedding;
        ULONGLONG expires = 0;
        uint64_t epoch = 0;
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
    std::shared_ptr<Enrollment> enrollment_;
    std::thread enrollmentThread_;
    Json previewPerformance_ = Json::object();
    void StopEnrollment();
    void Preview(std::shared_ptr<Enrollment>, Identity, Json, uint64_t);
    Json Configuration(bool preview = false);
    Json Manage(const Peer &, Message, const Json &);
    void Authenticate(HANDLE, const Peer &, const Envelope &);
    void Serve(bool auth);

  public:
    explicit Broker(std::atomic_bool &stop) : store_(DataDir() / "accounts.sqlite"), stop_(stop)
    {
    }
    ~Broker();
    void Run();
    void SessionChanged(DWORD event, DWORD session);
};
} // namespace fl
