#include "fl/display_tracker.hpp"
#include "fl/protocol.hpp"
#include <gtest/gtest.h>
#include <opencv2/imgproc.hpp>
using namespace fl;
namespace
{
cv::Mat Pattern()
{
    cv::setNumThreads(1);
    cv::Mat image(240, 320, CV_8UC3, cv::Scalar(20, 20, 20));
    cv::RNG random(9012);
    random.fill(image(cv::Rect(80, 60, 100, 120)), cv::RNG::UNIFORM, 50, 220);
    return image;
}
cv::Mat Move(const cv::Mat &image, double x, double y, double angle = 0, double scale = 1)
{
    auto matrix = cv::getRotationMatrix2D({130, 120}, angle, scale);
    matrix.at<double>(0, 2) += x;
    matrix.at<double>(1, 2) += y;
    cv::Mat result;
    cv::warpAffine(image, result, matrix, image.size());
    return result;
}
Json Geometry()
{
    return {{"width", 320},
            {"height", 240},
            {"boxes", {{80, 60, 100, 120}}},
            {"landmarks", {{105, 95}, {155, 95}, {130, 120}, {110, 150}, {150, 150}}}};
}
} // namespace
TEST(DisplayTracking, ReplaysFramesFromTheDetectorSourceToTheExactPreviewImage)
{
    preview::DisplayHistory history;
    preview::DisplayTracker tracker;
    auto pattern = Pattern();
    for (uint64_t id = 1; id <= 7; ++id)
        history.Add(id, 1000 + id * 33, Move(pattern, double(id - 1) * 2, double(id - 1)));
    preview::DisplayDetection detection{1, 1033, Geometry()};
    auto original = detection.geometry;
    auto result = tracker.Update(history.Snapshot(), 7, &detection);
    ASSERT_TRUE(result["valid"].get<bool>());
    EXPECT_NEAR(result["boxes"][0][0].get<double>(), 92, 1);
    EXPECT_NEAR(result["boxes"][0][1].get<double>(), 66, 1);
    EXPECT_NEAR(result["landmarks"][0][0].get<double>(), 117, 1);
    EXPECT_EQ(result["frameId"], 7);
    EXPECT_EQ(result["analysisFrameId"], 1);
    EXPECT_EQ(detection.geometry, original);
    EXPECT_FALSE(result.contains("embedding"));
}
TEST(DisplayTracking, FollowsSmallRotationAndScaleWithoutAccumulatingBoundingBoxInflation)
{
    preview::DisplayHistory history;
    preview::DisplayTracker tracker;
    auto image = Pattern();
    history.Add(1, 1000, image);
    history.Add(2, 1033, Move(image, 2, 1, 2, 1.02));
    history.Add(3, 1066, Move(image, 0, 0));
    preview::DisplayDetection detection{1, 1000, Geometry()};
    auto transformed = tracker.Update(history.Snapshot(), 2, &detection);
    ASSERT_TRUE(transformed["valid"].get<bool>());
    EXPECT_NEAR(transformed["landmarks"][2][0].get<double>(), 132, 1);
    auto returned = tracker.Update(history.Snapshot(), 3, &detection);
    ASSERT_TRUE(returned["valid"].get<bool>());
    EXPECT_NEAR(returned["boxes"][0][2].get<double>(), 100, 2);
}
TEST(DisplayTracking, ClearsOcclusionAndRequiresANewDetectorResultToRecover)
{
    preview::DisplayHistory history;
    preview::DisplayTracker tracker;
    auto image = Pattern();
    history.Add(1, 1000, image);
    history.Add(2, 1033, Move(image, 2, 0));
    preview::DisplayDetection detection{1, 1000, Geometry()};
    ASSERT_TRUE(tracker.Update(history.Snapshot(), 2, &detection)["valid"].get<bool>());
    history.Add(3, 1066, cv::Mat::zeros(image.size(), image.type()));
    EXPECT_FALSE(tracker.Update(history.Snapshot(), 3, &detection)["valid"].get<bool>());
    history.Add(4, 1099, image);
    EXPECT_FALSE(tracker.Update(history.Snapshot(), 4, &detection)["valid"].get<bool>());
    detection = {4, 1099, Geometry()};
    EXPECT_TRUE(tracker.Update(history.Snapshot(), 4, &detection)["valid"].get<bool>());
}
TEST(DisplayTracking, ClearsMultipleFacesAndRejectsMissingFutureOrLowTextureSource)
{
    preview::DisplayHistory history;
    preview::DisplayTracker tracker;
    auto image = Pattern();
    history.Add(1, 1000, image);
    preview::DisplayDetection future{2, 1033, Geometry()};
    EXPECT_FALSE(tracker.Update(history.Snapshot(), 1, &future)["ready"].get<bool>());
    preview::DisplayDetection detection{1, 1000, Geometry()};
    EXPECT_TRUE(tracker.Update(history.Snapshot(), 1, &detection)["valid"].get<bool>());
    history.Add(2, 1033, image);
    future.geometry["boxes"].push_back({200, 10, 50, 50});
    EXPECT_FALSE(tracker.Update(history.Snapshot(), 2, &future)["valid"].get<bool>());
    preview::DisplayTracker missing;
    EXPECT_FALSE(missing.Update({}, 1, &detection)["valid"].get<bool>());
    preview::DisplayHistory flat;
    preview::DisplayTracker lowTexture;
    flat.Add(1, 1000, cv::Mat::zeros(image.size(), image.type()));
    EXPECT_FALSE(lowTexture.Update(flat.Snapshot(), 1, &detection)["valid"].get<bool>());
}
TEST(DisplayTracking, BoundsHistoryAndExpiresWithoutRenewingTheDetectorTime)
{
    preview::DisplayHistory history;
    preview::DisplayTracker tracker;
    auto image = Pattern();
    for (uint64_t id = 1; id <= 42; ++id)
        history.Add(id, 1000 + id * 33, image);
    preview::DisplayDetection detection{1, 1033, Geometry()};
    EXPECT_FALSE(tracker.Update(history.Snapshot(), 42, &detection)["valid"].get<bool>());
    for (uint64_t id = 43; id <= 200; ++id)
        history.Add(id, 1000 + id * 33, image);
    auto snapshot = history.Snapshot();
    EXPECT_LE(snapshot.size(), 48);
    EXPECT_LE(snapshot.back().captured - snapshot.front().captured, 1500);
    preview::DisplayHistory large;
    large.Add(1, 1000, cv::Mat::zeros(720, 1280, CV_8UC3));
    EXPECT_EQ(large.Snapshot()[0].gray.cols, 320);
    EXPECT_EQ(large.Snapshot()[0].gray.type(), CV_8UC1);
}
TEST(DisplayTracking, ClearsResolutionChangesAndLongFrameGaps)
{
    preview::DisplayHistory history;
    preview::DisplayTracker tracker;
    auto image = Pattern();
    history.Add(1, 1000, image);
    preview::DisplayDetection detection{1, 1000, Geometry()};
    ASSERT_TRUE(tracker.Update(history.Snapshot(), 1, &detection)["valid"].get<bool>());
    history.Add(2, 1300, image);
    EXPECT_FALSE(tracker.Update(history.Snapshot(), 2, &detection)["valid"].get<bool>());
    preview::DisplayTracker resized;
    history.Add(3, 1333, cv::Mat::zeros(480, 320, CV_8UC3));
    EXPECT_FALSE(resized.Update(history.Snapshot(), 3, &detection)["valid"].get<bool>());
}
TEST(DisplayTracking, PresentationAllowlistNeverForwardsPrivateFields)
{
    auto input = Geometry();
    input.update({{"ready", true},
                  {"valid", true},
                  {"frameId", 3},
                  {"analysisFrameId", 1},
                  {"sourceCapturedAt", 1000},
                  {"embedding", {1, 2, 3}},
                  {"password", "private"},
                  {"processingMs", 2.5},
                  {"preview", Json::binary({1, 2, 3})}});
    auto output = TrackingPresentation(input);
    EXPECT_TRUE(output["valid"].get<bool>());
    EXPECT_FALSE(output.contains("embedding"));
    EXPECT_FALSE(output.contains("password"));
    EXPECT_FALSE(output.contains("previewUrl"));
    input["frameId"] = uint64_t(9007199254740992ULL);
    EXPECT_THROW(TrackingPresentation(input), std::exception);
}
