#include "fl/model.hpp"
#include "fl/vision.hpp"
#include <gtest/gtest.h>
#include <limits>

namespace
{
fl::ModelManifest Manifest()
{
    fl::ModelManifest m;
    m.id = "test";
    m.landmark = "landmark.onnx";
    m.liveness = "liveness.onnx";
    m.document = {{"liveness", {{"adapter", "insightface-80-rgb-prob-v1"}}}};
    return m;
}
} // namespace

TEST(LivenessModel, AvailabilityFollowsTheActivePack)
{
    auto complete = Manifest();
    EXPECT_TRUE(fl::LivenessAvailable(complete, "none"));
    EXPECT_TRUE(fl::LivenessAvailable(complete, "blink"));
    EXPECT_TRUE(fl::LivenessAvailable(complete, "antispoof"));
    EXPECT_FALSE(fl::LivenessAvailable(complete, "unknown"));
    EXPECT_EQ(fl::AvailableLiveness(complete), (std::vector<std::string>{"none", "blink", "antispoof"}));

    auto noAnti = complete;
    noAnti.liveness.clear();
    EXPECT_TRUE(fl::LivenessAvailable(noAnti, "blink"));
    EXPECT_FALSE(fl::LivenessAvailable(noAnti, "antispoof"));
    EXPECT_EQ(fl::AvailableLiveness(noAnti), (std::vector<std::string>{"none", "blink"}));

    auto noBlink = complete;
    noBlink.landmark.clear();
    EXPECT_FALSE(fl::LivenessAvailable(noBlink, "blink"));
    EXPECT_TRUE(fl::LivenessAvailable(noBlink, "antispoof"));
}

TEST(LivenessModel, AntiSpoofThresholdCannotDropBelowMinimum)
{
    EXPECT_FLOAT_EQ(fl::AntiSpoofThreshold(0.f), .5f);
    EXPECT_FLOAT_EQ(fl::AntiSpoofThreshold(.25f), .5f);
    EXPECT_FLOAT_EQ(fl::AntiSpoofThreshold(.75f), .75f);
    EXPECT_FLOAT_EQ(fl::AntiSpoofThreshold(fl::DefaultAntiSpoofThreshold), 2.0f);
    EXPECT_FLOAT_EQ(fl::LivenessProbability(0.f), .05f);
    EXPECT_FLOAT_EQ(fl::LivenessProbability(2.f), .99f);
    EXPECT_FLOAT_EQ(fl::LivenessProbability(fl::DefaultLivenessProbability), .8f);
}

TEST(LivenessModel, AntiSpoofTensorUsesRgbChannelOrderAndUnitScale)
{
    cv::Mat bgr(1, 1, CV_8UC3, cv::Scalar(10, 20, 30)); // B=10, G=20, R=30
    auto input = fl::AntiSpoofTensor(bgr);
    ASSERT_EQ(input.size(), 3u);
    EXPECT_FLOAT_EQ(input[0], 30.f / 255.f);
    EXPECT_FLOAT_EQ(input[1], 20.f / 255.f);
    EXPECT_FLOAT_EQ(input[2], 10.f / 255.f);
    EXPECT_THROW(fl::AntiSpoofTensor(cv::Mat{}), std::exception);
}

TEST(LivenessModel, BlinkRequiresClosedThenOpenAndExpires)
{
    fl::BlinkState blink;
    EXPECT_FALSE(blink.Observe(.25f, 1000));
    EXPECT_FALSE(blink.Observe(.05f, 1100));
    EXPECT_TRUE(blink.Observe(.25f, 1200));
    EXPECT_TRUE(blink.Seen(2500));
    EXPECT_FALSE(blink.Seen(4300));
    EXPECT_FALSE(blink.Observe(.25f, 5000));
    EXPECT_FALSE(blink.Seen(5000));

    EXPECT_FALSE(blink.Observe(.05f, 5100));
    EXPECT_TRUE(blink.Observe(.25f, 5200));
    blink.Reset();
    EXPECT_FALSE(blink.Seen(5200));
    EXPECT_FALSE(blink.Observe(std::numeric_limits<float>::quiet_NaN(), 5300));
}

TEST(LivenessModel, BlinkAdaptsToTypicalOpenEarAndRejectsLongClosure)
{
    // The bundled 106-point model reports about 0.10 for this normal open eye.
    fl::BlinkState blink;
    EXPECT_FALSE(blink.Observe(.0996f, 1000));
    EXPECT_FALSE(blink.Observe(.04f, 1100));
    EXPECT_TRUE(blink.Observe(.0996f, 1200));
    EXPECT_TRUE(blink.Seen(1300));

    // A long look-down/closed period is not a blink; it must be re-armed by
    // a fresh open-eye baseline.
    blink.Reset();
    EXPECT_FALSE(blink.Observe(.10f, 2000));
    EXPECT_FALSE(blink.Observe(.04f, 2100));
    EXPECT_FALSE(blink.Observe(.04f, 4000));
    EXPECT_FALSE(blink.Observe(.10f, 4100));
    EXPECT_FALSE(blink.Observe(.04f, 4200));
    EXPECT_TRUE(blink.Observe(.10f, 4300));
    EXPECT_TRUE(blink.Seen(4300));
}
TEST(LivenessModel, ResetBetweenAttemptsDiscardsBothCompletedAndPendingBlinks)
{
    fl::BlinkState blink;
    EXPECT_FALSE(blink.Observe(.25f, 1000));
    EXPECT_FALSE(blink.Observe(.05f, 1100));
    EXPECT_TRUE(blink.Observe(.25f, 1200));
    blink.Reset();
    EXPECT_FALSE(blink.Observe(.25f, 1300));
    EXPECT_FALSE(blink.Observe(.05f, 1400));
    blink.Reset();
    EXPECT_FALSE(blink.Observe(.25f, 1500));
    EXPECT_FALSE(blink.Observe(.05f, 1600));
    EXPECT_TRUE(blink.Observe(.25f, 1700));
}
