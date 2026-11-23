#include "fl/resident_vision.hpp"
#include "fl/capture.hpp"
#include "fl/vision.hpp"
#include <opencv2/imgproc.hpp>
namespace fl
{
namespace
{
void Send(HANDLE pipe, Json value)
{
    Envelope response;
    auto bytes = Json::to_cbor(value);
    response.payload.assign(bytes.begin(), bytes.end());
    WriteEnvelope(pipe, response, nullptr, 10000);
}
} // namespace
int RunResidentVision(HANDLE pipe, const Json &config)
{
    try
    {
        auto liveness = config.value("liveness", std::string("none"));
        Pipeline pipeline(Wide(config.at("modelDirectory").get<std::string>()), 2, liveness,
                         config.value("antispoofThreshold", DefaultAntiSpoofThreshold),
                         config.value("livenessThreshold", DefaultLivenessProbability));
        Send(pipe, {{"residentReady", true}});
        std::unique_ptr<CapturedFrames> frames;
        for (;;)
        {
            Json command;
            for (;;)
            {
                try
                {
                    command = Body(ReadEnvelope(pipe, nullptr, 30000));
                    break;
                }
                catch (const std::exception &error)
                {
                    // Idle must not make the resident model process exit.
                    if (std::string(error.what()).starts_with("ipc.timeout"))
                        continue;
                    throw;
                }
            }
            if (command.value("stop", false))
                return 0;
            if (!command.value("beginSession", false))
                throw std::runtime_error("vision.sessionProtocol");
            auto generation = command.at("residentSession").get<uint64_t>();
            auto rotation = command.at("rotation").get<int>();
            const bool measureAuth = command.value("measureAuth", false);
            if (!generation || (rotation != 0 && rotation != 90 && rotation != 180 && rotation != 270))
                throw std::runtime_error("vision.sessionProtocol");
            pipeline.ResetAttempt();
            Json session = config;
            session["capturePipe"] = command.at("capturePipe").get<uintptr_t>();
            session["captureFrame"] = command.at("captureFrame").get<uintptr_t>();
            frames = std::make_unique<CapturedFrames>(session);
            for (;;)
            {
                const auto fetchStarted = measureAuth && !frames->FrameId() ? GetTickCount64() : 0;
                auto frame = frames->Next();
                const auto fetched = fetchStarted ? GetTickCount64() : 0;
                if (frame.empty())
                    continue;
                if (rotation)
                    cv::rotate(frame, frame,
                               rotation == 90    ? cv::ROTATE_90_CLOCKWISE
                               : rotation == 180 ? cv::ROTATE_180
                                                 : cv::ROTATE_90_COUNTERCLOCKWISE);
                auto analysis = pipeline.Analyze(frame, liveness, true, measureAuth);
                if (fetchStarted)
                {
                    auto capture = frames->AuthCapture().is_object() ? frames->AuthCapture() : Json::object();
                    capture["visionFirstFetchMs"] = fetched - fetchStarted;
                    analysis["authCapture"] = std::move(capture);
                }
                Send(pipe, analysis);
                auto next = Body(ReadEnvelope(pipe, nullptr, 30000));
                if (next.value("stop", false))
                    return 0;
                if (next.value("endSession", false))
                {
                    if (next.value("residentSession", uint64_t(0)) != generation)
                        throw std::runtime_error("vision.sessionProtocol");
                    frames.reset();
                    pipeline.ResetAttempt();
                    Send(pipe, {{"sessionEnded", true}, {"residentSession", generation}});
                    break;
                }
            }
        }
    }
    catch (const std::exception &error)
    {
        try
        {
            Send(pipe, {{"error", error.what()}});
        }
        catch (...)
        {
        }
        return 1;
    }
}
} // namespace fl
