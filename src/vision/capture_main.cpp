#include "fl/capture.hpp"
#include "fl/preview.hpp"
#include <opencv2/imgproc.hpp>
#include <thread>
namespace
{
struct Frame
{
    uint64_t id = 0, captured = 0;
    cv::Mat image;
    double fps = 0;
};
struct CaptureState
{
    fl::preview::Latest<Frame> latest;
    std::atomic_bool stop = false;
    fl::Handle finished{CreateEventW(nullptr, TRUE, TRUE, nullptr)};
    std::mutex mutex;
    std::string failure;
};
} // namespace
// Device host owns acquisition; model/Console processes never receive device or database handles.
int wmain(int argc, wchar_t **argv)
{
    fl::Handle pipe, mapping;
    BYTE *pixels = nullptr;
    struct Unmap
    {
        BYTE *&p;
        ~Unmap()
        {
            if (p)
                UnmapViewOfFile(p);
        }
    } unmap{pixels};
    auto state = std::make_shared<CaptureState>();
    struct Stop
    {
        std::shared_ptr<CaptureState> state;
        ~Stop()
        {
            state->stop = true;
            state->latest.Close();
            WaitForSingleObject(state->finished.get(), 1000);
        }
    } stop{state};
    try
    {
        if (argc != 3 || std::wstring_view(argv[2]) != L"--ipc")
            return 2;
        pipe.reset(reinterpret_cast<HANDLE>(_wcstoui64(argv[1], nullptr, 10)));
        auto config = fl::Body(fl::ReadEnvelope(pipe.get()));
        mapping.reset(reinterpret_cast<HANDLE>(config.at("frameHandle").get<uintptr_t>()));
        pixels =
            static_cast<BYTE *>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, fl::CaptureFrameCapacity));
        fl::Check(pixels != nullptr, "capture.mapWrite");
        bool continuous = config.value("continuous", false);
        if (!continuous)
        {
            const bool measureAuth = config.value("measureAuth", false);
            const auto startupStarted = measureAuth ? GetTickCount64() : 0;
            fl::Camera camera;
            fl::CameraOpenTiming openTiming;
            const auto openStarted = measureAuth ? GetTickCount64() : 0;
            camera.Open(config.value("camera", ""), false, measureAuth ? &openTiming : nullptr);
            const auto opened = measureAuth ? GetTickCount64() : 0;
            uint64_t id = 0;
            for (;;)
            {
                if (fl::Body(fl::ReadEnvelope(pipe.get(), nullptr, 30000)).value("stop", false))
                    return 0;
                const auto readStarted = measureAuth && !id ? GetTickCount64() : 0;
                cv::Mat frame;
                auto deadline = GetTickCount64() + 10000;
                do
                {
                    frame = camera.Frame();
                    if (!frame.empty())
                        break;
                    Sleep(10);
                } while (GetTickCount64() < deadline);
                if (frame.empty())
                    throw std::runtime_error("camera.timeout");
                const auto firstRead = readStarted ? GetTickCount64() : 0;
                if (frame.cols > 1920 || frame.rows > 1080)
                {
                    double scale = std::min(1920.0 / frame.cols, 1080.0 / frame.rows);
                    cv::resize(frame, frame, {}, scale, scale, cv::INTER_AREA);
                }
                if (frame.type() != CV_8UC3 || frame.total() * 3 > fl::CaptureFrameCapacity)
                    throw std::runtime_error("camera.format");
                for (int y = 0; y < frame.rows; ++y)
                    memcpy(pixels + size_t(y) * frame.cols * 3, frame.ptr(y), size_t(frame.cols) * 3);
                fl::Envelope response;
                fl::Json body{{"width", frame.cols}, {"height", frame.rows}, {"frameId", ++id},
                              {"capturedAt", GetTickCount64()}};
                if (readStarted)
                {
                    fl::Json capture{{"cameraStartupMs", openStarted - startupStarted},
                                     {"cameraOpenMs", opened - openStarted},
                                     {"firstReadMs", firstRead - readStarted},
                                     {"openToFirstFrameMs", firstRead - openStarted},
                                     {"backend", openTiming.backend == fl::CameraOpenTiming::DirectShow
                                                     ? "directShow" : "mediaFoundation"}};
                    auto add = [&](const char *name, const std::optional<double> &ms) {
                        if (ms)
                            capture[name] = *ms;
                    };
                    add("mfAttemptMs", openTiming.mfAttempt);
                    add("mfEnumerateMs", openTiming.mfEnumerate);
                    add("mfSelectMs", openTiming.mfSelect);
                    add("mfActivateMs", openTiming.mfActivate);
                    add("mfReaderMs", openTiming.mfReader);
                    add("mfFormatMs", openTiming.mfFormat);
                    add("mfCleanupMs", openTiming.mfCleanup);
                    add("directShowOpenMs", openTiming.directShow);
                    body["authCapture"] = std::move(capture);
                }
                fl::SetBody(response, body);
                fl::WriteEnvelope(pipe.get(), response, nullptr, 2000);
            }
        }
        ResetEvent(state->finished.get());
        std::thread([state, config, continuous] {
            try
            {
                fl::Camera camera;
                camera.Open(config.value("camera", ""), continuous);
                uint64_t count = 0, start = GetTickCount64(), last = start;
                while (!state->stop)
                {
                    auto frame = camera.Frame();
                    if (frame.empty())
                    {
                        if (GetTickCount64() - last > 10000)
                            throw std::runtime_error("camera.timeout");
                        Sleep(3);
                        continue;
                    }
                    last = GetTickCount64();
                    if (frame.cols > 1920 || frame.rows > 1080)
                    {
                        double scale = std::min(1920.0 / frame.cols, 1080.0 / frame.rows);
                        cv::resize(frame, frame, {}, scale, scale, cv::INTER_AREA);
                    }
                    if (frame.type() != CV_8UC3 || frame.total() * 3 > fl::CaptureFrameCapacity)
                        throw std::runtime_error("camera.format");
                    ++count;
                    state->latest.Publish(Frame{count, camera.CapturedAt(), std::move(frame),
                                                1000.0 * count / std::max<uint64_t>(1, last - start)});
                    // Non-preview callers retain one requested frame per round-trip.
                }
            }
            catch (const std::exception &error)
            {
                std::lock_guard lock(state->mutex);
                state->failure = error.what();
            }
            state->latest.Close();
            SetEvent(state->finished.get());
        }).detach();
        for (;;)
        {
            auto request = fl::Body(fl::ReadEnvelope(pipe.get(), nullptr, 30000));
            if (request.value("stop", false))
                return 0;
            auto frame = state->latest.Wait(request.value("after", uint64_t(0)), 12000);
            if (!frame)
            {
                std::lock_guard lock(state->mutex);
                throw std::runtime_error(state->failure.empty() ? "camera.timeout" : state->failure);
            }
            for (int y = 0; y < frame->image.rows; ++y)
                memcpy(pixels + size_t(y) * frame->image.cols * 3, frame->image.ptr(y),
                       size_t(frame->image.cols) * 3);
            fl::Envelope response;
            fl::SetBody(response, {{"width", frame->image.cols},
                                   {"height", frame->image.rows},
                                   {"frameId", frame->id},
                                   {"capturedAt", frame->captured},
                                   {"performance", {{"captureFps", frame->fps}}}});
            fl::WriteEnvelope(pipe.get(), response, nullptr, 2000);
        }
    }
    catch (const std::exception &error)
    {
        if (pipe)
            try
            {
                fl::Envelope response;
                fl::SetBody(response, {{"error", error.what()}});
                fl::WriteEnvelope(pipe.get(), response, nullptr, 2000);
            }
            catch (...)
            {
            }
        return 1;
    }
}
