#pragma once
#include "base.hpp"
#include "analysis_timings.hpp"
#include <condition_variable>
#include <mutex>
#include <memory>
#include <chrono>
#include <cctype>
#include <bit>
#include <thread>
#include <wincrypt.h>
namespace fl::preview
{
inline constexpr uint64_t FrameIntervalMs = 40, AnalysisIntervalMs = 160;
template <class T> class Latest
{
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::shared_ptr<const T> value_;
    bool closed_ = false;

  public:
    bool Publish(T value)
    {
        std::lock_guard lock(mutex_);
        if (closed_)
            return false;
        value_ = std::make_shared<const T>(std::move(value));
        changed_.notify_all();
        return true;
    }
    std::shared_ptr<const T> Get() const
    {
        std::lock_guard lock(mutex_);
        return value_;
    }
    std::shared_ptr<const T> Wait(uint64_t after, uint32_t timeout)
    {
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, std::chrono::milliseconds(timeout),
                          [&] { return closed_ || (value_ && value_->id > after); });
        return value_ && value_->id > after ? value_ : nullptr;
    }
    void Close()
    {
        std::lock_guard lock(mutex_);
        closed_ = true;
        changed_.notify_all();
    }
};
inline int InferenceThreads(unsigned processors)
{
    return processors <= 2 ? 1 : processors < 8 ? 2 : 4;
}
inline unsigned AvailableProcessors()
{
    DWORD_PTR process = 0, system = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process)
        return static_cast<unsigned>(std::popcount(static_cast<uint64_t>(process)));
    return std::max(1u, std::thread::hardware_concurrency());
}
inline Json PublicPerformance(const Json &value)
{
    Json out = Json::object();
    if (!value.is_object())
        return out;
    for (auto key : {"captureFps", "previewFps", "analysisFps", "analysisP50Ms", "analysisP95Ms",
                     "analysisSkippedFrames", "inferenceThreads"})
        if (value.contains(key) && value[key].is_number())
        {
            double number = value[key].get<double>();
            if (std::isfinite(number) && number >= 0 && number <= 1e9)
                out[key] = number;
        }
    return out;
}
inline void AttachOverlay(Json &visible, const Json &analysis, uint64_t id, uint64_t captured,
                          double interval, uint64_t now)
{
    visible["overlayFrameId"] = id;
    visible["overlayCapturedAt"] = captured;
    visible["overlayAgeMs"] = captured && now >= captured ? now - captured : 10000;
    visible["overlayIntervalMs"] = interval;
    visible["overlayAnalysisMs"] = analysis.value("analysisMs", uint64_t(0));
    visible["overlayCaptureWaitMs"] = analysis.value("captureToAnalysisMs", uint64_t(0));
    visible["overlayFreshWaitMs"] = analysis.value("freshFrameWaitMs", uint64_t(0));
    visible["overlaySendWaitMs"] = analysis.value("analysisSendWaitMs", uint64_t(0));
    visible["overlayTransportMs"] = analysis.value("transportMs", uint64_t(0));
    visible["overlayBrokerAt"] = analysis.value("brokerAt", uint64_t(0));
    visible["overlayAnalysisTimings"] =
        PublicAnalysisTimings(analysis.value("analysisTimings", Json::object()));
    visible["overlayWidth"] = analysis.value("width", 0);
    visible["overlayHeight"] = analysis.value("height", 0);
    for (auto key : {"boxes", "landmarks"})
        visible[key] = analysis.value(key, Json::array());
}
inline Json PublicLatency(const Json &value)
{
    Json out = Json::object();
    if (!value.is_object())
        return out;
    for (const std::string stage :
         {"captureToAnalysis", "overlayInference", "analysisSendWait", "analysisTransport", "brokerToPoll",
          "previewQueue", "previewRoundTrip", "overlayPresentWait", "overlayAgeUpper", "trackingProcess",
          "trackingSourceAge", "previewImageAge", "freshFrameWait"})
        for (const std::string percentile : {"P50Ms", "P95Ms", "Samples"})
        {
            auto key = stage + percentile;
            if (value.contains(key) && value[key].is_number())
            {
                double number = value[key].get<double>();
                if (std::isfinite(number) && number >= 0 && number <= (percentile == "Samples" ? 128 : 60000))
                    out[key] = number;
            }
        }
    for (const std::string mode : {"preview", "capture"})
        for (auto stage : AnalysisStages)
        {
            std::string name(stage);
            name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
            for (const std::string suffix : {"P50Ms", "P95Ms", "Samples"})
            {
                auto key = mode + name + suffix;
                if (value.contains(key) && value[key].is_number())
                {
                    double number = value[key].get<double>();
                    if (std::isfinite(number) && number >= 0 && number <= (suffix == "Samples" ? 128 : 60000))
                        out[key] = number;
                }
            }
        }
    return out;
}
inline bool EligibleSample(const Json &frame, uint64_t requested, uint64_t previous,
                           uint64_t now = GetTickCount64())
{
    for (auto key : {"captureEpoch", "capturedAt", "frameId"})
        if (!frame.contains(key) || !(frame[key].is_number_unsigned() ||
                                      (frame[key].is_number_integer() && frame[key].get<int64_t>() > 0)))
            return false;
    return requested && frame.value("captureEpoch", uint64_t(0)) == requested &&
           frame.value("capturedAt", uint64_t(0)) > requested &&
           frame.value("capturedAt", uint64_t(0)) <= now && frame.value("frameId", uint64_t(0)) > previous;
}
inline std::string JpegUrl(const std::vector<BYTE> &bytes)
{
    if (bytes.empty() || bytes.size() > 150000)
        throw std::runtime_error("ipc.tooLarge");
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out = "data:image/jpeg;base64,";
    out.reserve(out.size() + 4 * ((bytes.size() + 2) / 3));
    for (size_t i = 0; i < bytes.size(); i += 3)
    {
        uint32_t n = uint32_t(bytes[i]) << 16;
        size_t left = bytes.size() - i;
        if (left > 1)
            n |= uint32_t(bytes[i + 1]) << 8;
        if (left > 2)
            n |= bytes[i + 2];
        out += alphabet[n >> 18];
        out += alphabet[(n >> 12) & 63];
        out += left > 1 ? alphabet[(n >> 6) & 63] : '=';
        out += left > 2 ? alphabet[n & 63] : '=';
    }
    return out;
}
inline std::vector<BYTE> JpegBytes(const std::string &url)
{
    constexpr std::string_view prefix = "data:image/jpeg;base64,";
    if (!url.starts_with(prefix) || url.size() > 200023)
        throw std::runtime_error("ipc.tooLarge");
    auto encoded = url.substr(prefix.size());
    DWORD size = 0;
    Check(CryptStringToBinaryA(encoded.c_str(), static_cast<DWORD>(encoded.size()),
                               CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT, nullptr, &size, nullptr, nullptr),
          "ipc.preview");
    if (!size || size > 150000)
        throw std::runtime_error("ipc.tooLarge");
    std::vector<BYTE> bytes(size);
    Check(CryptStringToBinaryA(encoded.c_str(), static_cast<DWORD>(encoded.size()),
                               CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT, bytes.data(), &size, nullptr,
                               nullptr),
          "ipc.preview");
    return bytes;
} // Aggregate only; never includes image bytes, embeddings or account data.
class Timings
{
    uint64_t start_ = GetTickCount64(), frames_ = 0, analyses_ = 0, skipped_ = 0;
    std::vector<double> analysis_;

  public:
    void Frame()
    {
        ++frames_;
    }
    void Analysis(double ms, uint64_t skipped)
    {
        ++analyses_;
        skipped_ += skipped;
        analysis_.push_back(ms);
        if (analysis_.size() > 128)
            analysis_.erase(analysis_.begin());
    }
    Json Summary() const
    {
        double seconds = std::max(0.001, (GetTickCount64() - start_) / 1000.0);
        auto sorted = analysis_;
        std::sort(sorted.begin(), sorted.end());
        auto percentile = [&](double p) {
            return sorted.empty() ? 0.0
                                  : sorted[std::min(sorted.size() - 1, size_t(p * (sorted.size() - 1)))];
        };
        return {{"previewFps", frames_ / seconds},
                {"analysisFps", analyses_ / seconds},
                {"analysisP50Ms", percentile(.5)},
                {"analysisP95Ms", percentile(.95)},
                {"analysisSkippedFrames", skipped_}};
    }
};
} // namespace fl::preview
