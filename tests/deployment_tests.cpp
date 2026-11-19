#include "fl/deployment.hpp"
#include <gtest/gtest.h>
using namespace fl;
TEST(Deployment, PreflightStopsBeforeChangingLoginComponents)
{
    std::vector<std::string> events;
    deployment::Steps steps{[&] { events.push_back("prepare"); },
                            [&] { events.push_back("start"); },
                            [&] { throw std::runtime_error("deploy.modelNotReady"); },
                            [&] { events.push_back("backup"); },
                            [&] { events.push_back("enable"); },
                            [&] { events.push_back("undo"); },
                            [&] { events.push_back("restore"); }};
    EXPECT_THROW(deployment::Run(steps, false), std::runtime_error);
    EXPECT_EQ(events, (std::vector<std::string>{"prepare", "start"}));
}
TEST(Deployment, SuccessfulDeploymentRunsPreflightBeforeRegistration)
{
    std::vector<std::string> events;
    deployment::Steps steps{[&] {events.push_back("prepare"); }, [&] {events.push_back("start"); },
                            [&] {events.push_back("health"); },  [&] {events.push_back("backup"); },
                            [&] {events.push_back("enable"); },  [&] {events.push_back("undo"); },
                            [&] {events.push_back("restore"); }};
    deployment::Run(steps, false);
    EXPECT_EQ(events, (std::vector<std::string>{"prepare", "start", "health", "backup", "enable"}));
}
TEST(Deployment, PartialBackupAndRegistrationFailuresCompensateBothComponents)
{
    for (bool backupFailure : {false, true})
    {
        std::vector<std::string> events;
        deployment::Steps steps{[] {},
                                [] {},
                                [] {},
                                [&] {
                                    if (backupFailure)
                                        throw std::runtime_error("backup");
                                },
                                [] { throw std::runtime_error("register"); },
                                [&] { events.push_back("undo"); },
                                [&] { events.push_back("restore"); }};
        EXPECT_THROW(deployment::Run(steps, false), std::runtime_error);
        EXPECT_EQ(events, (std::vector<std::string>{"undo", "restore"}));
    }
}
TEST(Deployment, RepairFailurePreservesPreviouslyEnabledProvider)
{
    bool undo = false, restore = false;
    deployment::Steps steps{[] {},
                            [] {},
                            [] {},
                            [] {},
                            [] { throw std::runtime_error("register"); },
                            [&] { undo = true; },
                            [&] { restore = true; }};
    EXPECT_THROW(deployment::Run(steps, true), std::runtime_error);
    EXPECT_FALSE(undo);
    EXPECT_TRUE(restore);
}
TEST(Deployment, FailedCompensationStillAttemptsLegacyRestore)
{
    bool restored = false;
    deployment::Steps steps{[] {},
                            [] {},
                            [] {},
                            [] {},
                            [] { throw std::runtime_error("register"); },
                            [] { throw std::runtime_error("undo"); },
                            [&] { restored = true; }};
    try
    {
        deployment::Run(steps, false);
        FAIL();
    }
    catch (const std::runtime_error &e)
    {
        EXPECT_STREQ(e.what(), "deployment.rollbackFailed");
    }
    EXPECT_TRUE(restored);
}
TEST(Deployment, MapsHelperFailuresWithoutReportingSuccess)
{
    EXPECT_EQ(deployment::ExitCode("deploy.configure: 5"), deployment::ServiceFailed);
    EXPECT_EQ(deployment::ExitCode("deploy.scm: 5"), deployment::ServiceFailed);
    EXPECT_EQ(deployment::ExitCode("deployment.busy: 5"), deployment::Busy);
    EXPECT_STREQ(deployment::Error(false, ERROR_CANCELLED, WAIT_FAILED, 1), "deployment.cancelled");
    EXPECT_STREQ(deployment::Error(true, 0, WAIT_TIMEOUT, 0), "deployment.timeout");
    for (auto key :
         {"deploy.modelNotReady", "deploy.untrustedInstallDirectory", "deployment.installRequired",
          "deployment.healthFailed", "deployment.busy", "deployment.rollbackFailed", "deploy.serviceConfig"})
        EXPECT_NE(deployment::Error(true, 0, WAIT_OBJECT_0, deployment::ExitCode(key)), nullptr);
    EXPECT_STREQ(deployment::Error(true, 0, WAIT_OBJECT_0, deployment::ModelNotReady),
                 "deployment.modelRequired");
    EXPECT_EQ(deployment::Error(true, 0, WAIT_OBJECT_0, 0), nullptr);
}

TEST(Deployment, GuidedActivationRequiresAUsableCompatibleProfile)
{
    auto profileData = Json{{"faces", Json::array({{{"compatible", false}}, {{"compatible", true}, {"damaged", true}}})}};
    EXPECT_FALSE(deployment::HasCompatibleEnrollment(profileData));
    profileData["faces"].push_back({{"compatible", true}, {"damaged", false}});
    EXPECT_TRUE(deployment::HasCompatibleEnrollment(profileData));
    EXPECT_FALSE(deployment::HasCompatibleEnrollment(Json::object()));
    EXPECT_FALSE(deployment::HasCompatibleEnrollment({{"faces", "invalid"}}));
}
