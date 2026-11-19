#include "fl/preview_worker.hpp"
#include "fl/display_tracker.hpp"
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <thread>
namespace fl
{
void RunPreviewEngine(const Json &config, const PreviewBackend &backend, int analysisPriority)
{
    const int originalPriority = GetThreadPriority(GetCurrentThread());
    struct RestorePriority
    {
        int priority;
        ~RestorePriority()
        {
            if (priority != THREAD_PRIORITY_ERROR_RETURN)
                SetThreadPriority(GetCurrentThread(), priority);
        }
    } restorePriority{originalPriority};
    // Small OpenCV work must not create a second unrestricted CPU thread pool.
    cv::setNumThreads(1);
    preview::Latest<PreviewInput> latest;
    preview::Latest<preview::DisplayDetection> detections;
    preview::DisplayHistory history;
    std::atomic_bool stopped = false;
    std::atomic_uint64_t captureEpoch = 0;
    std::atomic_uint64_t capturePeriod = 33;
    std::mutex outputMutex, errorMutex, metricsMutex;
    std::string failure;
    preview::Timings timings;
    auto send = [&](Json value) {
        std::lock_guard lock(outputMutex);
        if (stopped)
            return;
        if (value.value("kind", "") == "analysis")
        {
            auto sent = GetTickCount64();
            auto completed = value.value("analysisCompletedAt", sent);
            value["analysisSentAt"] = sent;
            value["analysisSendWaitMs"] = sent >= completed ? sent - completed : 0;
        }
        auto command = backend.exchange(value, stopped);
        captureEpoch = command.value("captureEpoch", uint64_t(0));
        if (command.value("stop", false))
        {
            stopped = true;
            latest.Close();
        }
    };
    auto fail = [&](const std::string &error) {
        std::lock_guard lock(errorMutex);
        if (failure.empty())
            failure = error;
        stopped = true;
        latest.Close();
    };
    std::thread acquisition([&] {
        try
        {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
            uint64_t previous = 0;
            uint64_t previousCaptured = 0;
            auto deadline = GetTickCount64() + config.value("timeoutMs", 120000);
            while (!stopped && GetTickCount64() < deadline)
            {
                auto input = backend.next(stopped);
                auto frame = input.pixels;
                if (frame.empty())
                    continue;
                uint64_t id = input.id;
                if (id <= previous)
                    continue;
                previous = id;
                if (previousCaptured && input.captured > previousCaptured)
                    capturePeriod = input.captured - previousCaptured;
                previousCaptured = input.captured;
                int rotation = config.value("rotation", 0);
                if (rotation)
                    cv::rotate(frame, frame,
                               rotation == 90    ? cv::ROTATE_90_CLOCKWISE
                               : rotation == 180 ? cv::ROTATE_180
                                                 : cv::ROTATE_90_COUNTERCLOCKWISE);
                history.Add(id, input.captured, frame);
                latest.Publish(PreviewInput{id, input.captured, frame, input.metrics});
            }
            if (!stopped)
                fail("enrollment.expired");
        }
        catch (const std::exception &error)
        {
            if (!stopped)
                fail(error.what());
        }
    });
    std::thread presentation([&] {
        try
        {
            preview::DisplayTracker tracker;
            uint64_t previous = 0;
            while (!stopped)
            {
                auto start = GetTickCount64();
                auto input = latest.Wait(previous, 100);
                if (!input || stopped)
                    continue;
                previous = input->id;
                const auto &frame = input->pixels;
                auto detection = detections.Get();
                auto trackingBegin = std::chrono::steady_clock::now();
                auto tracking = tracker.Update(history.Snapshot(), input->id, detection.get());
                tracking["processingMs"] = std::chrono::duration<double, std::milli>(
                                               std::chrono::steady_clock::now() - trackingBegin)
                                               .count();
                cv::Mat small;
                double scale = std::min({1.0, 640.0 / frame.cols, 360.0 / frame.rows});
                cv::resize(frame, small, {}, scale, scale, cv::INTER_AREA);
                std::vector<BYTE> jpeg;
                if (!cv::imencode(".jpg", small, jpeg, {cv::IMWRITE_JPEG_QUALITY, 65}) || jpeg.empty())
                    throw std::runtime_error("camera.format");
                Json metrics;
                {
                    std::lock_guard lock(metricsMutex);
                    timings.Frame();
                    metrics = timings.Summary();
                }
                metrics.update(input->metrics);
                metrics["inferenceThreads"] = config.value("inferenceThreads", 0);
                send({{"kind", "preview"},
                      {"frameId", input->id},
                      {"capturedAt", input->captured},
                      {"width", frame.cols},
                      {"height", frame.rows},
                      {"preview", Json::binary(jpeg)},
                      {"performance", metrics},
                      {"tracking", std::move(tracking)}});
                auto elapsed = GetTickCount64() - start;
                if (elapsed < preview::FrameIntervalMs)
                    Sleep(static_cast<DWORD>(preview::FrameIntervalMs - elapsed));
            }
        }
        catch (const std::exception &error)
        {
            if (!stopped)
                fail(error.what());
        }
    });
    try
    {
        SetThreadPriority(GetCurrentThread(), analysisPriority);
        backend.load();
        uint64_t previous = 0;
        while (!stopped)
        {
            auto frame = latest.Wait(previous, 100);
            if (!frame || stopped)
                continue;
            // Prefer a fresh frame at normal camera rates, but never stall a slow camera.
            auto selection = GetTickCount64();
            if (capturePeriod <= 50 && frame->captured && selection >= frame->captured &&
                selection - frame->captured > 16)
                if (auto newer = latest.Wait(frame->id, 20))
                    frame = std::move(newer);
            if (stopped)
                break;
            auto freshWait = GetTickCount64() - selection;
            auto epoch = captureEpoch.load();
            // An in-flight preview analysis can never count as an enrollment sample.
            auto begin = GetTickCount64();
            if (epoch && frame->captured <= epoch)
            {
                previous = frame->id;
                continue;
            }
            auto analysis =
                backend.analyze(frame->pixels, epoch ? config.value("liveness", "none") : "none", epoch != 0);
            analysis["kind"] = "analysis";
            analysis["frameId"] = frame->id;
            analysis["capturedAt"] = frame->captured;
            analysis["captureEpoch"] = epoch;
            auto end = GetTickCount64();
            analysis["analysisMs"] = end - begin;
            analysis["captureToAnalysisMs"] = begin >= frame->captured ? begin - frame->captured : 0;
            analysis["freshFrameWaitMs"] = freshWait;
            analysis["analysisCompletedAt"] = end;
            // Tracker receives only raw display geometry, never samples or embeddings.
            detections.Publish({frame->id, frame->captured, PreviewPresentation(analysis)});
            {
                std::lock_guard lock(metricsMutex);
                timings.Analysis(double(end - begin),
                                 previous && frame->id > previous ? frame->id - previous - 1 : 0);
            }
            previous = frame->id;
            send(std::move(analysis));
            auto elapsed = GetTickCount64() - begin;
            if (elapsed < preview::AnalysisIntervalMs)
                Sleep(static_cast<DWORD>(preview::AnalysisIntervalMs - elapsed));
        }
    }
    catch (const std::exception &error)
    {
        if (!stopped)
            fail(error.what());
    }
    stopped = true;
    latest.Close();
    acquisition.join();
    presentation.join();
    std::lock_guard lock(errorMutex);
    if (!failure.empty())
        throw std::runtime_error(failure);
}
void RunPreview(HANDLE pipe, const Json &config)
{
    CapturedFrames frames(config);
    std::unique_ptr<Pipeline> pipeline;
    auto engineConfig = config;
    const int threads = preview::InferenceThreads(preview::AvailableProcessors());
    engineConfig["inferenceThreads"] = threads;
    RunPreviewEngine(engineConfig, {[&](std::atomic_bool &stop) {
                                        auto pixels = frames.Next(&stop);
                                        return PreviewInput{frames.FrameId(), frames.CapturedAt(),
                                                            std::move(pixels), frames.Metrics()};
                                    },
                                    [&] {
                                        pipeline = std::make_unique<Pipeline>(
                                            Wide(config.at("modelDirectory").get<std::string>()), threads,
                                            config.value("liveness", std::string("none")),
                                            config.value("antispoofThreshold", DefaultAntiSpoofThreshold),
                                            config.value("livenessThreshold", DefaultLivenessProbability));
                                    },
                                    [&](const cv::Mat &frame, const std::string &liveness, bool identity) {
                                        return pipeline->Analyze(frame, liveness, identity, true);
                                    },
                                    [&](const Json &value, std::atomic_bool &stop) {
                                        Envelope response;
                                        response.payload = Json::to_cbor(value);
                                        WriteEnvelope(pipe, response, &stop, 2000);
                                        return Body(ReadEnvelope(pipe, &stop, 5000));
                                    }});
}
} // namespace fl
