#include "fl/capture.hpp"
#include <opencv2/imgproc.hpp>
// Trusted device host: no inference, face templates, account identity or passwords.
// Only broker-created handles are accepted. A kill-on-close Job owns its lifetime.
int wmain(int argc, wchar_t **argv)
{
    fl::Handle pipe, mapping;
    BYTE *pixels = nullptr;
    struct Unmap
    {
        BYTE *&pixels;
        ~Unmap() { if (pixels) UnmapViewOfFile(pixels); }
    } unmap{pixels};
    try
    {
        if (argc != 3 || std::wstring_view(argv[2]) != L"--ipc")
            return 2;
        pipe.reset(reinterpret_cast<HANDLE>(_wcstoui64(argv[1], nullptr, 10)));
        auto config = fl::Body(fl::ReadEnvelope(pipe.get()));
        mapping.reset(reinterpret_cast<HANDLE>(config.at("frameHandle").get<uintptr_t>()));
        pixels = static_cast<BYTE *>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0,
                                                   fl::CaptureFrameCapacity));
        fl::Check(pixels != nullptr, "capture.mapWrite");
        fl::Camera camera;
        camera.Open(config.value("camera", ""));
        for (;;)
        {
            fl::ReadEnvelope(pipe.get(), nullptr, 30000);
            cv::Mat frame;
            auto end = GetTickCount64() + 10000;
            do
            {
                frame = camera.Frame();
                if (!frame.empty())
                    break;
                Sleep(10);
            } while (GetTickCount64() < end);
            if (frame.empty())
                throw std::runtime_error("camera.timeout");
            if (frame.cols > 1920 || frame.rows > 1080)
            {
                double scale = std::min(1920.0 / frame.cols, 1080.0 / frame.rows);
                cv::resize(frame, frame, {}, scale, scale, cv::INTER_AREA);
            }
            if (frame.type() != CV_8UC3 || frame.total() * 3 > fl::CaptureFrameCapacity)
                throw std::runtime_error("camera.format");
            for (int y = 0; y < frame.rows; ++y)
                memcpy(pixels + static_cast<size_t>(y) * frame.cols * 3, frame.ptr(y), frame.cols * 3);
            fl::Envelope response;
            fl::SetBody(response, {{"width", frame.cols}, {"height", frame.rows}});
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
            catch (...) {}
        return 1;
    }
}
