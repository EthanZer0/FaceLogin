#include "fl/vision.hpp"
#include "fl/protocol.hpp"
#include "fl/capture.hpp"
#include "fl/preview_worker.hpp"
#include "fl/resident_vision.hpp"
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <iostream>
int wmain(int argc, wchar_t **argv)
{
    fl::Handle pipe;
    try
    {
        if (argc == 2 && std::wstring_view(argv[1]) == L"--capture-probe")
        {
            fl::Camera camera;
            camera.Open("");
            auto end = GetTickCount64() + 10000;
            while (GetTickCount64() < end)
            {
                auto frame = camera.Frame();
                if (!frame.empty())
                {
                    std::cout
                        << fl::Json{{"captured", true}, {"width", frame.cols}, {"height", frame.rows}}.dump()
                        << '\n';
                    return 0;
                }
                Sleep(10);
            }
            throw std::runtime_error("camera.timeout");
        }
        if (argc == 2 && std::wstring_view(argv[1]) == L"--cameras")
        {
            fl::Camera camera;
            fl::Json devices = fl::Json::array();
            for (auto &d : fl::Camera::Devices())
                devices.push_back({{"id", d.id}, {"name", d.name}});
            std::cout << devices.dump() << '\n';
            return 0;
        }
        if (argc >= 4 && std::wstring_view(argv[1]) == L"--image")
        {
            auto liveness = argc == 5 ? fl::Utf8(argv[4]) : "none";
            fl::Pipeline pipeline(argv[3], 2, liveness);
            auto bytes = std::ifstream(argv[2], std::ios::binary);
            std::vector<BYTE> imageBytes((std::istreambuf_iterator<char>(bytes)), {});
            auto frame = cv::imdecode(imageBytes, cv::IMREAD_COLOR);
            if (frame.empty())
                throw std::runtime_error("image.unavailable");
            auto result = pipeline.Analyze(frame, liveness);
            std::cout << result.dump() << '\n';
            return 0;
        }
        if ((argc == 4 || argc == 5) && std::wstring_view(argv[1]) == L"--profile-image")
        {
            int iterations = argc == 5 ? std::stoi(argv[4]) : 8;
            if (iterations < 1 || iterations > 64)
                throw std::runtime_error("profile.iterations");
            auto bytes = std::ifstream(argv[2], std::ios::binary);
            std::vector<BYTE> imageBytes((std::istreambuf_iterator<char>(bytes)), {});
            auto frame = cv::imdecode(imageBytes, cv::IMREAD_COLOR);
            if (frame.empty())
                throw std::runtime_error("image.unavailable");
            fl::Pipeline pipeline(argv[3], 2, "none");
            for (int i = 0; i < iterations; ++i)
            {
                auto result = pipeline.Analyze(frame, "none", false, true);
                std::cout << fl::Json{{"iteration", i}, {"firstRun", i == 0},
                                     {"status", result.value("status", "")},
                                     {"analysisTimings", fl::PublicAnalysisTimings(result.at("analysisTimings"))}}.dump()
                          << '\n';
            }
            return 0;
        }
        if (argc != 3)
            return 2;
        pipe.reset(reinterpret_cast<HANDLE>(_wcstoui64(argv[1], nullptr, 10)));
        if (std::wstring_view(argv[2]) != L"--ipc")
            return 2;
        auto config = fl::Body(fl::ReadEnvelope(pipe.get()));
        if (config.value("resident", false))
            return fl::RunResidentVision(pipe.get(), config);
        fl::Camera camera;
        if (config.value("probe", false))
        {
            fl::Json devices = fl::Json::array();
            for (auto &d : fl::Camera::Devices())
                devices.push_back({{"id", d.id}, {"name", d.name}});
            fl::Envelope e;
            fl::Handle privateFile(CreateFileW((fl::DataDir() / "accounts.sqlite").c_str(), GENERIC_READ,
                                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                                               nullptr));
            DWORD privateError = privateFile ? ERROR_SUCCESS : GetLastError();
            if (config.value("enumerateOnly", false))
            {
                fl::Envelope response;
                response.payload = fl::Json::to_cbor(fl::Json{{"devices", devices}});
                fl::WriteEnvelope(pipe.get(), response);
                return 0;
            }
            bool modelReadable = false;
            try
            {
                fl::ModelManifest::Load(fl::Wide(config.at("modelDirectory").get<std::string>()));
                modelReadable = true;
            }
            catch (...)
            {
            }
            bool inferenceReady = false;
            fl::Json capture = fl::Json::object();
            cv::Mat capturedFrame;
            if (config.value("validateCapture", false))
            {
                try
                {
                    fl::CapturedFrames frames(config);
                    capture["mappingReadOnly"] = frames.ReadOnly();
                    auto end = GetTickCount64() + 10000;
                    int count = 0;
                    while (GetTickCount64() < end)
                    {
                        auto frame = frames.Next();
                        if (!frame.empty())
                        {
                            capturedFrame = std::move(frame);
                            if (++count == 3)
                            {
                                capture.update({{"captured", true},
                                                {"frames", count},
                                                {"width", capturedFrame.cols},
                                                {"height", capturedFrame.rows}});
                                break;
                            }
                        }
                        Sleep(10);
                    }
                    if (!capture.value("captured", false))
                        capture["error"] = "camera.timeout";
                }
                catch (const std::exception &error)
                {
                    capture["error"] = error.what();
                }
            }
            if (config.value("validateInference", false))
            {
                fl::Pipeline pipeline(fl::Wide(config.at("modelDirectory").get<std::string>()), 2,
                                      config.value("liveness", std::string("none")),
                                      config.value("antispoofThreshold", fl::DefaultAntiSpoofThreshold),
                                      config.value("livenessThreshold", fl::DefaultLivenessProbability));
                auto result = pipeline.Analyze(cv::Mat::zeros(640, 640, CV_8UC3), "none");
                inferenceReady = result.value("status", "") == "vision.noFace";
                if (!capturedFrame.empty())
                    capture["inferenceStatus"] = pipeline.Analyze(capturedFrame, "none").at("status");
            }
            auto bytes = fl::Json::to_cbor(fl::Json{{"devices", devices},
                                                    {"privateStoreReadable", static_cast<bool>(privateFile)},
                                                    {"privateStoreError", privateError},
                                                    {"modelReadable", modelReadable},
                                                    {"inferenceReady", inferenceReady},
                                                    {"capture", capture}});
            e.payload.assign(bytes.begin(), bytes.end());
            fl::WriteEnvelope(pipe.get(), e);
            return 0;
        }
        if (config.value("asyncPreview", false))
        {
            fl::RunPreview(pipe.get(), config);
            return 0;
        }
        const bool measureAuth = config.value("measureAuth", false);
        auto stage = [&](const char *status, ULONGLONG modelInitMs = 0) {
            fl::Envelope response;
            fl::Json body{{"status", status}};
            if (measureAuth && std::string_view(status) == "camera.warming")
                body["modelInitMs"] = modelInitMs;
            response.payload = fl::Json::to_cbor(body);
            fl::WriteEnvelope(pipe.get(), response);
            return fl::Body(fl::ReadEnvelope(pipe.get())).value("stop", false);
        };
        if (stage("model.loading"))
            return 0;
        auto liveness = config.value("liveness", std::string("none"));
        const auto modelStarted = measureAuth ? GetTickCount64() : 0;
        fl::Pipeline pipeline(fl::Wide(config.at("modelDirectory").get<std::string>()), 2, liveness,
                              config.value("antispoofThreshold", fl::DefaultAntiSpoofThreshold),
                              config.value("livenessThreshold", fl::DefaultLivenessProbability));
        if (stage("camera.warming", measureAuth ? GetTickCount64() - modelStarted : 0))
            return 0;
        fl::CapturedFrames frames(config);
        ULONGLONG end = GetTickCount64() + config.value("timeoutMs", 20000);
        while (GetTickCount64() < end)
        {
            const auto fetchStarted = measureAuth && !frames.FrameId() ? GetTickCount64() : 0;
            auto frame = frames.Next();
            const auto fetched = fetchStarted ? GetTickCount64() : 0;
            if (frame.empty())
                continue;
            int rotation = config.value("rotation", 0);
            if (rotation)
                cv::rotate(frame, frame,
                           rotation == 90    ? cv::ROTATE_90_CLOCKWISE
                           : rotation == 180 ? cv::ROTATE_180
                                             : cv::ROTATE_90_COUNTERCLOCKWISE);
            auto analysis = pipeline.Analyze(frame, liveness, true, measureAuth);
            if (fetchStarted)
            {
                auto capture = frames.AuthCapture().is_object() ? frames.AuthCapture() : fl::Json::object();
                capture["visionFirstFetchMs"] = fetched - fetchStarted;
                analysis["authCapture"] = std::move(capture);
            }
            if (config.value("preview", false))
            {
                cv::Mat preview;
                double scale = std::min(640.0 / frame.cols, 360.0 / frame.rows);
                cv::resize(frame, preview, {}, scale, scale);
                std::vector<BYTE> jpeg;
                cv::imencode(".jpg", preview, jpeg, {cv::IMWRITE_JPEG_QUALITY, 65});
                analysis["preview"] = fl::Json::binary(jpeg);
            }
            // CBOR transports preview bytes without exposing images on disk.
            fl::Envelope e;
            auto bytes = fl::Json::to_cbor(analysis);
            e.payload.assign(bytes.begin(), bytes.end());
            fl::WriteEnvelope(pipe.get(), e);
            auto command = fl::ReadEnvelope(pipe.get());
            if (fl::Body(command).value("stop", false))
                break;
        }
        return 0;
    }
    catch (const std::exception &error)
    {
        if (pipe)
        {
            try
            {
                fl::Envelope response;
                auto bytes = fl::Json::to_cbor(fl::Json{{"error", error.what()}});
                response.payload.assign(bytes.begin(), bytes.end());
                fl::WriteEnvelope(pipe.get(), response, nullptr, 2000);
            }
            catch (...)
            {
            }
        }
        std::cerr << error.what() << '\n';
        return 1;
    }
}
