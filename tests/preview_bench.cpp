#include "fl/preview_worker.hpp"
#include "fl/display_tracker.hpp"
#include <opencv2/imgproc.hpp>
#include <iostream>
#include <thread>
#include <numeric>
using namespace fl;
int wmain(int argc, wchar_t **argv)
{
    try
    {
        if (argc < 2)
            return 2;
        if (std::wstring_view(argv[1]) == L"--tracking")
        {
            if (argc == 3 && std::wstring_view(argv[2]) == L"--one-core")
            {
                DWORD_PTR mask = 0, system = 0;
                Check(GetProcessAffinityMask(GetCurrentProcess(), &mask, &system), "benchmark.affinity");
                Check(SetProcessAffinityMask(GetCurrentProcess(), mask & (~mask + 1)), "benchmark.affinity");
            }
            cv::setNumThreads(1);
            cv::Mat image(240, 320, CV_8UC3, cv::Scalar(20, 20, 20));
            cv::RNG random(9012);
            random.fill(image(cv::Rect(80, 60, 100, 120)), cv::RNG::UNIFORM, 50, 220);
            auto shift = [](uint64_t id) { return 20 * std::sin(double(id) * .06); };
            preview::DisplayHistory history;
            preview::DisplayTracker tracker;
            preview::DisplayDetection detection;
            std::vector<double> time, error, staleError;
            for (uint64_t id = 1; id <= 120; ++id)
            {
                cv::Mat moved;
                cv::Mat transform = (cv::Mat_<double>(2, 3) << 1, 0, shift(id), 0, 1, 0);
                cv::warpAffine(image, moved, transform, image.size());
                history.Add(id, 1000 + id * 33, moved);
                if (id >= 8 && (id - 8) % 6 == 0)
                {
                    auto source = id - 7;
                    auto dx = shift(source);
                    detection = {source,
                                 1000 + source * 33,
                                 {{"width", 320},
                                  {"height", 240},
                                  {"boxes", {{80 + dx, 60, 100, 120}}},
                                  {"landmarks",
                                   {{105 + dx, 95},
                                    {155 + dx, 95},
                                    {130 + dx, 120},
                                    {110 + dx, 150},
                                    {150 + dx, 150}}}}};
                }
                auto begin = std::chrono::steady_clock::now();
                auto result = tracker.Update(history.Snapshot(), id, detection.id ? &detection : nullptr);
                double ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin)
                        .count();
                if (id >= 8)
                {
                    if (!result.at("valid").get<bool>())
                        throw std::runtime_error("tracking.syntheticLost");
                    time.push_back(ms);
                    error.push_back(std::abs(result["boxes"][0][0].get<double>() - (80 + shift(id))));
                    staleError.push_back(std::abs(shift(detection.id) - shift(id)));
                }
            }
            auto mean = [](const std::vector<double> &v) {
                return std::accumulate(v.begin(), v.end(), 0.0) / v.size();
            };
            std::sort(time.begin(), time.end());
            std::cout << Json{{"scope",
                               "synthetic textured motion; no camera, human face or actual detector"},
                              {"frames", time.size()},
                              {"sourceDelayMs", 231},
                              {"correctionIntervalMs", 198},
                              {"availableProcessors", preview::AvailableProcessors()},
                              {"trackingP50Ms", time[(time.size() - 1) / 2]},
                              {"trackingP95Ms", time[size_t((time.size() - 1) * .95)]},
                              {"trackedMeanErrorPixels", mean(error)},
                              {"heldMeanErrorPixels", mean(staleError)}}
                             .dump(2)
                      << '\n';
            return 0;
        }
        Json results = Json::array();
        const bool quietOnly = argc == 3 && std::wstring_view(argv[2]) == L"--quiet";
        cv::Mat frame(720, 1280, CV_8UC3);
        cv::RNG random(41032);
        random.fill(frame, cv::RNG::UNIFORM, 40, 180);
        for (bool concurrent : {false, true})
        {
            if (quietOnly && concurrent)
                continue;
            for (int priority : {THREAD_PRIORITY_BELOW_NORMAL, THREAD_PRIORITY_NORMAL})
                for (int threads : {1, 2, 4})
                {
                    Pipeline pipeline(argv[1], threads);
                    std::vector<double> inference, age;
                    int analyses = 0, previews = 0;
                    uint64_t id = 0;
                    auto begin = GetTickCount64();
                    FILETIME creation{}, exit{}, kernelBefore{}, userBefore{}, kernelAfter{}, userAfter{};
                    GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernelBefore, &userBefore);
                    if (!concurrent)
                    {
                        SetThreadPriority(GetCurrentThread(), priority);
                        for (int i = 0; i < 10; ++i)
                        {
                            auto result = pipeline.Analyze(frame, "none", false, true);
                            if (i >= 2)
                                inference.push_back(result["analysisTimings"]["detectInference"]);
                        }
                        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
                    }
                    else
                        RunPreviewEngine(
                            {{"timeoutMs", 15000}},
                            {[&](std::atomic_bool &) {
                                 std::this_thread::sleep_for(std::chrono::milliseconds(33));
                                 return PreviewInput{++id, GetTickCount64(), frame, Json::object()};
                             },
                             [] {},
                             [&](const cv::Mat &pixels, const std::string &, bool) {
                                 return pipeline.Analyze(pixels, "none", false, true);
                             },
                             [&](const Json &value, std::atomic_bool &) {
                                 if (value.at("kind") == "preview")
                                     ++previews;
                                 else if (++analyses > 2)
                                 {
                                     inference.push_back(value["analysisTimings"]["detectInference"]);
                                     age.push_back(value.value("captureToAnalysisMs", 0.0));
                                 }
                                 return Json{{"stop", analyses >= 10}};
                             }},
                            priority);
                    GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernelAfter, &userAfter);
                    auto ticks = [](FILETIME value) {
                        return (uint64_t(value.dwHighDateTime) << 32) | value.dwLowDateTime;
                    };
                    double cpu = double(ticks(kernelAfter) - ticks(kernelBefore) + ticks(userAfter) -
                                        ticks(userBefore)) /
                                 10000;
                    auto p = [](std::vector<double> samples, double percentile) {
                        std::sort(samples.begin(), samples.end());
                        return samples.empty() ? 0.0 : samples[size_t((samples.size() - 1) * percentile)];
                    };
                    double seconds = (GetTickCount64() - begin) / 1000.0;
                    Json result{{"previewLoad", concurrent},
                                {"priority", priority == THREAD_PRIORITY_NORMAL ? "normal" : "below"},
                                {"threads", threads},
                                {"inferenceP50Ms", p(inference, .5)},
                                {"inferenceP95Ms", p(inference, .95)},
                                {"captureWaitP50Ms", p(age, .5)},
                                {"previewFps", previews / seconds},
                                {"cpuCoreEquivalent", cpu / (seconds * 1000)},
                                {"samples", inference.size()}};
                    std::cerr << result.dump() << '\n';
                    results.push_back(std::move(result));
                }
        }
        std::cout << results.dump(2) << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
