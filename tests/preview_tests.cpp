#include "fl/preview_worker.hpp"
#include <gtest/gtest.h>
#include <future>
using namespace fl;
TEST(AsyncPreview, LatestMailboxReplacesFramesAndPreservesConsumerOwnership)
{
    struct Item
    {
        uint64_t id;
        std::vector<int> pixels;
    };
    preview::Latest<Item> latest;
    latest.Publish({1, {10}});
    auto held = latest.Get();
    for (uint64_t id = 2; id <= 10000; ++id)
        latest.Publish({id, {int(id)}});
    EXPECT_EQ(latest.Get()->id, 10000);
    EXPECT_EQ(held->pixels[0], 10);
    latest.Close();
    EXPECT_FALSE(latest.Publish({10001, {0}}));
    EXPECT_EQ(latest.Wait(10000, 1000), nullptr);
}
TEST(AsyncPreview, CloseWakesWaitingConsumer)
{
    struct Item
    {
        uint64_t id;
    };
    preview::Latest<Item> latest;
    auto wait = std::async(std::launch::async, [&] { return latest.Wait(1, 5000); });
    latest.Close();
    EXPECT_EQ(wait.wait_for(std::chrono::milliseconds(200)), std::future_status::ready);
    EXPECT_EQ(wait.get(), nullptr);
}
TEST(AsyncPreview, StaleOrPreClickAnalysisCannotCountAsNewSample)
{
    Json sample{{"captureEpoch", 200}, {"capturedAt", 220}, {"frameId", 4}};
    EXPECT_TRUE(preview::EligibleSample(sample, 200, 3));
    EXPECT_FALSE(preview::EligibleSample(sample, 200, 4));
    EXPECT_FALSE(preview::EligibleSample(sample, 201, 3));
    sample["capturedAt"] = 200;
    EXPECT_FALSE(preview::EligibleSample(sample, 200, 3));
    sample["capturedAt"] = 199;
    EXPECT_FALSE(preview::EligibleSample(sample, 200, 3));
}
TEST(AsyncPreview, CompactImageAndMetricsKeepPrivateDataOutOfConsole)
{
    EXPECT_EQ(preview::JpegUrl({0xff}), "data:image/jpeg;base64,/w==");
    EXPECT_EQ(preview::JpegUrl({0xff, 0xd8}), "data:image/jpeg;base64,/9g=");
    EXPECT_EQ(preview::JpegBytes(preview::JpegUrl({0xff, 0xd8, 1, 0})),
              (std::vector<BYTE>{0xff, 0xd8, 1, 0}));
    EXPECT_THROW(preview::JpegBytes("https://invalid"), std::exception);
    EXPECT_THROW(preview::JpegUrl({}), std::exception);
    Json metrics{{"previewFps", 25},
                 {"analysisFps", 2},
                 {"embedding", {1, 2}},
                 {"password", "private"},
                 {"analysisP95Ms", -1}};
    auto publicData = preview::PublicPerformance(metrics);
    EXPECT_EQ(publicData.size(), 2);
    EXPECT_FALSE(publicData.contains("embedding"));
    EXPECT_FALSE(publicData.contains("password"));
    EXPECT_EQ(preview::InferenceThreads(0), 1);
    EXPECT_EQ(preview::InferenceThreads(2), 1);
    EXPECT_EQ(preview::InferenceThreads(4), 2);
    EXPECT_EQ(preview::InferenceThreads(7), 2);
    EXPECT_EQ(preview::InferenceThreads(8), 4);
    EXPECT_EQ(preview::InferenceThreads(64), 4);
}
TEST(AsyncPreview, AnalysisPresentationIsPublishedWithoutWaitingForAnotherImage)
{
    Json visible{{"frameId", 10}, {"width", 640}, {"height", 480}, {"previewUrl", "image"}};
    Json analysis{{"width", 640},          {"height", 480},     {"boxes", {{1, 2, 30, 40}}},
                  {"landmarks", {{5, 6}}}, {"analysisMs", 450}, {"embedding", {1, 2, 3}}};
    preview::AttachOverlay(visible, analysis, 9, 100, 450, 550);
    EXPECT_EQ(visible["frameId"], 10);
    EXPECT_EQ(visible["previewUrl"], "image");
    EXPECT_EQ(visible["overlayFrameId"], 9);
    EXPECT_EQ(visible["overlayAgeMs"], 450);
    EXPECT_EQ(visible["overlayAnalysisMs"], 450);
    EXPECT_EQ(visible["boxes"], analysis["boxes"]);
    EXPECT_FALSE(visible.contains("embedding"));
    preview::AttachOverlay(visible, analysis, 9, 100, 450, 900);
    EXPECT_EQ(visible["overlayAgeMs"], 800); // Re-publication never renews capture time.
    analysis.erase("landmarks");
    analysis["boxes"] = Json::array();
    preview::AttachOverlay(visible, analysis, 11, 800, 450, 900);
    EXPECT_TRUE(visible["boxes"].empty());
    EXPECT_TRUE(visible["landmarks"].empty());
}
TEST(AsyncPreview, LatencyMetricsAcceptOnlyBoundedPublicAggregates)
{
    Json input{{"overlayInferenceP50Ms", 220}, {"analysisSendWaitP95Ms", 12}, {"overlayAgeUpperP95Ms", 350},
               {"captureToAnalysisP50Ms", -1}, {"previewQueueP95Ms", 60001},  {"password", "secret"},
               {"embedding", {1, 2}}};
    auto safe = preview::PublicLatency(input);
    EXPECT_EQ(safe.size(), 3);
    EXPECT_EQ(safe["overlayInferenceP50Ms"], 220);
    EXPECT_FALSE(safe.contains("password"));
    EXPECT_TRUE(preview::PublicLatency(Json::array()).empty());
}
TEST(AnalyzeTiming, SequentialIntervalsSumToTotalAndPreserveStatus)
{
    double clock = 100;
    AnalysisTimings timings(true, false, [&] { return clock; });
    clock += 3.25;
    timings.Mark("detectPreprocess");
    clock += 0.5;
    timings.Mark("detectSetup");
    clock += 200;
    timings.Mark("detectInference");
    clock += 2;
    timings.Mark("detectDecode");
    clock += 1;
    timings.Mark("detectNms");
    clock += 0.75;
    Json result{{"status", "vision.noFace"}};
    timings.Complete(result);
    const auto &stages = result.at("analysisTimings");
    EXPECT_EQ(result.at("status"), "vision.noFace");
    EXPECT_EQ(stages.at("mode"), "preview");
    EXPECT_DOUBLE_EQ(stages.at("total").get<double>(), 207.5);
    double sum = 0;
    for (auto stage : AnalysisStages)
        if (std::string_view(stage) != "total" && stages.contains(stage))
            sum += stages.at(stage).get<double>();
    EXPECT_DOUBLE_EQ(sum, stages.at("total").get<double>());
    EXPECT_FALSE(stages.contains("alignment"));
    EXPECT_FALSE(stages.contains("recognition"));
}
TEST(AnalyzeTiming, DisabledProfilingDoesNotReadClockOrChangeAuthenticationResult)
{
    int calls = 0;
    AnalysisTimings timings(false, true, [&] {
        ++calls;
        return 0.0;
    });
    timings.Mark("detectInference");
    Json result{{"status", "vision.ready"}, {"live", true}};
    const auto original = result;
    timings.Complete(result);
    EXPECT_EQ(result, original);
    EXPECT_EQ(calls, 0);
}
TEST(AnalyzeTiming, CaptureAndEarlyReturnDoNotInventSkippedStageMeasurements)
{
    double clock = 0;
    AnalysisTimings timings(true, true, [&] { return clock; });
    clock = 1;
    Json result{{"status", "camera.warming"}};
    timings.Complete(result);
    EXPECT_EQ(result.at("analysisTimings").at("mode"), "capture");
    EXPECT_EQ(result.at("analysisTimings").size(), 3);
    auto safe = PublicAnalysisTimings({{"mode", "capture"},
                                       {"recognition", 180},
                                       {"liveness", -1},
                                       {"quality", 60001},
                                       {"password", "private"},
                                       {"embedding", {1, 2}}});
    EXPECT_EQ(safe.size(), 2);
    EXPECT_FALSE(safe.contains("password"));
    EXPECT_TRUE(PublicAnalysisTimings({{"mode", "other"}}).empty());
}
TEST(AnalyzeTiming, InternalStagesSurvivePresentationAndAggregateAllowlist)
{
    Json visible = Json::object();
    Json analysis{
        {"analysisTimings", {{"mode", "preview"}, {"detectInference", 203.5}, {"password", "private"}}}};
    preview::AttachOverlay(visible, analysis, 1, 100, 160, 350);
    EXPECT_EQ(visible.at("overlayAnalysisTimings").at("detectInference"), 203.5);
    EXPECT_FALSE(visible.at("overlayAnalysisTimings").contains("password"));
    auto safe = preview::PublicLatency({{"previewDetectInferenceP50Ms", 203.5},
                                        {"captureRecognitionSamples", 2},
                                        {"previewDetectInferenceSamples", 129},
                                        {"capturePasswordP50Ms", 1}});
    EXPECT_EQ(safe.size(), 2);
}
TEST(AsyncPreview, TimingSeparatesInferenceAndOutputChannelWaiting)
{
    uint64_t id = 0;
    Json result;
    RunPreviewEngine({{"timeoutMs", 2000}},
                     {[&](std::atomic_bool &) {
                          return PreviewInput{++id, GetTickCount64(),
                                              cv::Mat(80, 80, CV_8UC3, cv::Scalar(1, 2, 3)), Json::object()};
                      },
                      [] {},
                      [](const cv::Mat &, const std::string &, bool) {
                          Sleep(30);
                          return Json{{"status", "vision.noFace"}};
                      },
                      [&](const Json &packet, std::atomic_bool &) {
                          if (packet.at("kind") == "preview")
                          {
                              Sleep(120); // Controlled contention with the analysis sender.
                              return Json{{"stop", false}};
                          }
                          result = packet;
                          return Json{{"stop", true}};
                      }});
    ASSERT_FALSE(result.empty());
    EXPECT_GE(result.at("analysisCompletedAt").get<uint64_t>(), result.at("capturedAt").get<uint64_t>());
    EXPECT_EQ(result.at("analysisSentAt").get<uint64_t>() - result.at("analysisCompletedAt").get<uint64_t>(),
              result.at("analysisSendWaitMs").get<uint64_t>());
    EXPECT_GE(result.at("analysisMs").get<uint64_t>(), 25);
    EXPECT_GE(result.at("analysisSendWaitMs").get<uint64_t>(), 50);
}
TEST(AsyncPreview, SlowModelLoadingAndInferenceDoNotBlockPreviewDelivery)
{
    for (DWORD inference : {20u, 180u, 450u})
    {
        uint64_t id = 0, firstPreview = 0, loadFinished = 0;
        int previews = 0, analyses = 0;
        auto started = GetTickCount64();
        RunPreviewEngine({{"timeoutMs", 2000}},
                         {[&](std::atomic_bool &) {
                              Sleep(2);
                              return PreviewInput{++id, GetTickCount64(),
                                                  cv::Mat(120, 160, CV_8UC3, cv::Scalar(40, 50, 60)),
                                                  Json::object()};
                          },
                          [&] {
                              Sleep(100);
                              loadFinished = GetTickCount64();
                          },
                          [&](const cv::Mat &, const std::string &, bool) {
                              Sleep(inference);
                              return Json{{"status", "vision.noFace"}};
                          },
                          [&](const Json &packet, std::atomic_bool &) {
                              if (packet.at("kind") == "preview")
                              {
                                  ++previews;
                                  if (!firstPreview)
                                      firstPreview = GetTickCount64();
                              }
                              else
                                  ++analyses;
                              return Json{{"stop", previews >= 12}};
                          }});
        EXPECT_GE(previews, 12);
        EXPECT_LT(firstPreview, loadFinished);
        EXPECT_LT(GetTickCount64() - started, 1800);
        EXPECT_LE(analyses, previews); // Device speed is injected; no camera or actual model is opened.
    }
}
TEST(AsyncPreview, AcquisitionContinuesWhilePreviewTransportWaits)
{
    std::atomic_uint64_t produced = 0;
    int analyses = 0;
    bool checked = false;
    RunPreviewEngine({{"timeoutMs", 2000}},
                     {[&](std::atomic_bool &) {
                          Sleep(3);
                          return PreviewInput{++produced, GetTickCount64(),
                                              cv::Mat(80, 80, CV_8UC3, cv::Scalar(30, 40, 50)),
                                              Json::object()};
                      },
                      [] {},
                      [](const cv::Mat &, const std::string &, bool) {
                          Sleep(20);
                          return Json{{"status", "vision.noFace"}};
                      },
                      [&](const Json &packet, std::atomic_bool &) {
                          if (packet.at("kind") == "preview" && !checked)
                          {
                              auto before = produced.load();
                              Sleep(120);
                              EXPECT_GT(produced.load(), before + 3);
                              checked = true;
                          }
                          else if (packet.at("kind") == "analysis")
                          {
                              ++analyses;
                              if (analyses > 1)
                                  EXPECT_LT(packet.at("captureToAnalysisMs").get<uint64_t>(), 50);
                          }
                          return Json{{"stop", analyses >= 3}};
                      }});
    EXPECT_TRUE(checked);
}
TEST(AsyncPreview, LowFrameRateDoesNotWaitForAnotherFrameToStartAnalysis)
{
    uint64_t id = 0;
    int analyses = 0;
    RunPreviewEngine({{"timeoutMs", 2000}},
                     {[&](std::atomic_bool &) {
                          Sleep(70);
                          return PreviewInput{++id, GetTickCount64() - 40,
                                              cv::Mat(80, 80, CV_8UC3, cv::Scalar(30, 40, 50)),
                                              Json::object()};
                      },
                      [] {},
                      [](const cv::Mat &, const std::string &, bool) {
                          Sleep(10);
                          return Json{{"status", "vision.noFace"}};
                      },
                      [&](const Json &packet, std::atomic_bool &) {
                          if (packet.at("kind") == "analysis" && ++analyses > 1)
                              EXPECT_LT(packet.at("freshFrameWaitMs").get<uint64_t>(), 10);
                          return Json{{"stop", analyses >= 3}};
                      }});
}
TEST(AsyncPreview, CaptureCommandSwitchesOnlySubsequentInferenceToFullAnalysis)
{
    uint64_t id = 0, requested = 0;
    int previews = 0, full = 0, light = 0;
    RunPreviewEngine({{"timeoutMs", 2000}},
                     {[&](std::atomic_bool &) {
                          return PreviewInput{++id, GetTickCount64(),
                                              cv::Mat(80, 80, CV_8UC3, cv::Scalar(1, 2, 3)), Json::object()};
                      },
                      [] {},
                      [&](const cv::Mat &, const std::string &, bool identity) {
                          if (identity)
                              ++full;
                          else
                              ++light;
                          return Json{{"status", "vision.ready"}};
                      },
                      [&](const Json &packet, std::atomic_bool &) {
                          if (packet.at("kind") == "preview")
                          {
                              if (++previews == 3)
                                  requested = GetTickCount64();
                          }
                          return Json{{"captureEpoch", requested}, {"stop", previews >= 12}};
                      }});
    EXPECT_GT(light, 0);
    EXPECT_GT(full, 0);
}
TEST(AsyncPreview, CpuBoundInferenceOnOneCoreKeepsPreviewProgress)
{
    DWORD_PTR previous = 0, system = 0;
    ASSERT_TRUE(GetProcessAffinityMask(GetCurrentProcess(), &previous, &system));
    struct Restore
    {
        DWORD_PTR mask;
        ~Restore()
        {
            SetProcessAffinityMask(GetCurrentProcess(), mask);
        }
    } restore{previous};
    DWORD_PTR one = previous & (~previous + 1);
    ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), one));
    EXPECT_EQ(preview::AvailableProcessors(), 1);
    EXPECT_EQ(preview::InferenceThreads(preview::AvailableProcessors()), 1);
    uint64_t id = 0, first = 0, last = 0;
    int previews = 0;
    auto begin = GetTickCount64();
    RunPreviewEngine({{"timeoutMs", 4000}},
                     {[&](std::atomic_bool &) {
                          Sleep(1);
                          return PreviewInput{++id, GetTickCount64(),
                                              cv::Mat(240, 320, CV_8UC3, cv::Scalar(20, 30, 40)),
                                              Json::object()};
                      },
                      [] {},
                      [&](const cv::Mat &, const std::string &, bool) {
                          auto end = GetTickCount64() + 750;
                          while (GetTickCount64() < end)
                              std::atomic_signal_fence(std::memory_order_seq_cst);
                          return Json{{"status", "vision.noFace"}};
                      },
                      [&](const Json &packet, std::atomic_bool &) {
                          if (packet.at("kind") == "preview")
                          {
                              auto now = GetTickCount64();
                              if (!first)
                                  first = now;
                              last = now;
                              ++previews;
                          }
                          return Json{{"stop", previews >= 10}};
                      }});
    EXPECT_GE(previews, 10);
    EXPECT_LT(last - first, 1800);
    EXPECT_LT(GetTickCount64() - begin, 3000);
    RecordProperty("simulated_inference_ms", 750);
    RecordProperty("single_core_preview_frames", previews);
    RecordProperty("single_core_preview_span_ms", static_cast<int>(last - first));
}
TEST(AsyncPreview, CaptureAndModelFailureDrainTheOtherWorker)
{
    for (bool captureFailure : {false, true})
    {
        Handle entered(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        std::atomic_bool exited = false;
        auto begin = GetTickCount64();
        try
        {
            RunPreviewEngine({{"timeoutMs", 1000}},
                             {[&](std::atomic_bool &stop) -> PreviewInput {
                                  SetEvent(entered.get());
                                  if (captureFailure)
                                  {
                                      exited = true;
                                      throw std::runtime_error("camera.disconnected");
                                  }
                                  while (!stop)
                                      Sleep(1);
                                  exited = true;
                                  return {};
                              },
                              [&] {
                                  WaitForSingleObject(entered.get(), 500);
                                  if (!captureFailure)
                                      throw std::runtime_error("model.invalid");
                              },
                              [](const cv::Mat &, const std::string &, bool) { return Json::object(); },
                              [](const Json &, std::atomic_bool &) { return Json::object(); }});
            FAIL();
        }
        catch (const std::runtime_error &error)
        {
            EXPECT_STREQ(error.what(), captureFailure ? "camera.disconnected" : "model.invalid");
        }
        EXPECT_TRUE(exited);
        EXPECT_LT(GetTickCount64() - begin, 1000);
    }
    Json invalid{{"captureEpoch", 200}, {"capturedAt", 220}, {"frameId", 4}};
    EXPECT_FALSE(preview::EligibleSample(invalid, 200, 3, 219));
    invalid["capturedAt"] = -1;
    EXPECT_FALSE(preview::EligibleSample(invalid, 200, 3, 250));
    invalid["capturedAt"] = 220;
    invalid["frameId"] = 4.5;
    EXPECT_FALSE(preview::EligibleSample(invalid, 200, 3, 250));
}
