#pragma once
#include "camera.hpp"
#include "protocol.hpp"
namespace fl
{
// The inference process receives only a read-only pixel mapping and a private pipe.
// Camera drivers remain outside the model process and never receive model/template data.
inline constexpr size_t CaptureFrameCapacity = 1920 * 1080 * 3;
inline cv::Mat CopyCapturedPixels(const BYTE *pixels, int width, int height)
{
    if (!pixels || width <= 0 || height <= 0 || width > 1920 || height > 1080)
        throw std::runtime_error("camera.dimensions");
    return cv::Mat(height, width, CV_8UC3, const_cast<BYTE *>(pixels)).clone();
}
class CapturedFrames
{
    Handle pipe_, mapping_;
    const BYTE *pixels_ = nullptr;
    uint64_t id_ = 0, captured_ = 0;
    Json metrics_ = Json::object();
    Json authCapture_;

  public:
    explicit CapturedFrames(const Json &config)
        : pipe_(reinterpret_cast<HANDLE>(config.at("capturePipe").get<uintptr_t>())),
          mapping_(reinterpret_cast<HANDLE>(config.at("captureFrame").get<uintptr_t>()))
    {
        pixels_ = static_cast<const BYTE *>(
            MapViewOfFile(mapping_.get(), FILE_MAP_READ, 0, 0, CaptureFrameCapacity));
        Check(pixels_ != nullptr, "capture.mapRead");
    }
    ~CapturedFrames()
    {
        if (pixels_)
            UnmapViewOfFile(pixels_);
    }
    bool ReadOnly() const
    {
        auto writable = MapViewOfFile(mapping_.get(), FILE_MAP_WRITE, 0, 0, CaptureFrameCapacity);
        if (writable)
        {
            UnmapViewOfFile(writable);
            return false;
        }
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    uint64_t FrameId() const
    {
        return id_;
    }
    uint64_t CapturedAt() const
    {
        return captured_;
    }
    Json Metrics() const
    {
        return metrics_;
    }
    const Json &AuthCapture() const { return authCapture_; }
    cv::Mat Next(std::atomic_bool *stop = nullptr)
    {
        Envelope request;
        SetBody(request, {{"after", id_}});
        WriteEnvelope(pipe_.get(), request, stop, 2000);
        auto reply = Body(ReadEnvelope(pipe_.get(), stop, 12000));
        if (reply.contains("error"))
            throw std::runtime_error(reply.at("error").get<std::string>());
        id_ = reply.value("frameId", id_ + 1);
        captured_ = reply.value("capturedAt", GetTickCount64());
        metrics_ = reply.value("performance", Json::object());
        if (auto timing = reply.find("authCapture"); timing != reply.end())
            authCapture_ = std::move(*timing);
        int width = reply.at("width"), height = reply.at("height");
        return CopyCapturedPixels(pixels_, width, height);
    }
};
} // namespace fl
