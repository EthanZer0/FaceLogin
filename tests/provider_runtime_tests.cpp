#include "fl/provider_attempt.hpp"
#include "fl/provider_input.hpp"
#include "fl/provider_presentation.hpp"
#include "fl/verified_feedback.hpp"
#include "fl/session_epochs.hpp"
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <thread>
using namespace fl::provider;
namespace
{
bool WaitFor(const std::function<bool()> &condition)
{
    auto end = GetTickCount64() + 2000;
    while (!condition() && GetTickCount64() < end)
        Sleep(1);
    return condition();
}
CredentialData TestCredential()
{
    CredentialData data;
    data.password = fl::Secret(L"unit-test-only");
    return data;
}
} // namespace
TEST(ProviderInput, FreshEdgeAfterGraceAndDelayedRecheck)
{
    KeyTrigger gate;
    Keys keys{};
    EXPECT_EQ(gate.Observe(keys, 0, true, true, false), InputAction::None);
    keys['A'] = true;
    EXPECT_EQ(gate.Observe(keys, 100, true, true, false), InputAction::None);
    EXPECT_EQ(gate.Observe(keys, 400, true, true, false), InputAction::None);
    keys['A'] = false;
    gate.Observe(keys, 410, true, true, false);
    keys['A'] = true;
    EXPECT_EQ(gate.Observe(keys, 420, true, true, false), InputAction::None);
    EXPECT_EQ(gate.Observe(keys, 499, true, true, false), InputAction::None);
    EXPECT_EQ(gate.Observe(keys, 500, true, true, false), InputAction::Start);
    EXPECT_EQ(gate.Observe(keys, 900, true, true, false), InputAction::None);
}
TEST(ProviderInput, ModifiersMouseTabAndSystemChordsCannotStart)
{
    for (int ignored : {VK_LBUTTON, VK_RBUTTON, VK_TAB, VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_APPS})
    {
        KeyTrigger gate;
        Keys keys{};
        gate.Observe(keys, 0, true, true, false);
        keys[ignored] = true;
        gate.Observe(keys, 400, true, true, false);
        EXPECT_EQ(gate.Observe(keys, 600, true, true, false), InputAction::None);
    }
    for (int modifier : {VK_CONTROL, VK_MENU, VK_LWIN})
    {
        KeyTrigger gate;
        Keys keys{};
        gate.Observe(keys, 0, true, true, false);
        keys[modifier] = keys['A'] = true;
        gate.Observe(keys, 400, true, true, false);
        EXPECT_EQ(gate.Observe(keys, 600, true, true, false), InputAction::None);
    }
}
TEST(ProviderInput, EscapeCancelsWithoutStartingAndContextLossDiscardsPending)
{
    KeyTrigger gate;
    Keys keys{};
    gate.Observe(keys, 0, true, true, true);
    keys[VK_ESCAPE] = true;
    EXPECT_EQ(gate.Observe(keys, 400, true, true, true), InputAction::Cancel);
    EXPECT_EQ(gate.Observe(keys, 500, true, true, true), InputAction::None);
    keys = {};
    gate.Observe(keys, 600, true, true, false);
    keys['B'] = true;
    gate.Observe(keys, 610, true, true, false);
    EXPECT_EQ(gate.Observe(keys, 650, false, true, false), InputAction::None);
    EXPECT_EQ(gate.Observe(keys, 800, true, true, false), InputAction::None);
    EXPECT_EQ(gate.Observe(keys, 1200, true, true, false), InputAction::None);
}
TEST(ProviderInput, MultipleKeysAndBusyStateDoNotDuplicateStarts)
{
    KeyTrigger gate;
    Keys keys{};
    gate.Observe(keys, 0, true, true, false);
    keys['A'] = keys['B'] = true;
    gate.Observe(keys, 400, true, true, false);
    EXPECT_EQ(gate.Observe(keys, 480, true, true, false), InputAction::Start);
    keys['C'] = true;
    EXPECT_EQ(gate.Observe(keys, 500, true, false, true), InputAction::None);
    EXPECT_EQ(gate.Observe(keys, 600, true, true, false), InputAction::None);
    keys = {};
    gate.Observe(keys, 610, true, true, false);
    keys['C'] = true;
    gate.Observe(keys, 620, true, true, false);
    EXPECT_EQ(gate.Observe(keys, 700, true, true, false), InputAction::Start);
}
TEST(ProviderInput, ModifierDuringDelayAndUnavailableOwnerDoNotTrigger)
{
    KeyTrigger gate;
    Keys keys{};
    gate.Observe(keys, 0, true, true, false);
    keys['A'] = true;
    gate.Observe(keys, 400, true, true, false);
    keys[VK_CONTROL] = true;
    EXPECT_EQ(gate.Observe(keys, 480, true, true, false), InputAction::None);
    EXPECT_FALSE(CheckInputContext(nullptr).available);
    InputMonitor monitor;
    EXPECT_FALSE(monitor.Start(nullptr, {}, {}));
    monitor.Stop();
}
TEST(ProviderAttempt, OneBackendAndOneSerializationForAllTriggers)
{
    AttemptRunner runner([] {});
    std::atomic_int calls = 0;
    auto backend = [&](std::atomic_bool &, const ProgressCallback &progress) {
        ++calls;
        progress("vision.noFace");
        return TestCredential();
    };
    ASSERT_TRUE(runner.Start(backend, {}));
    EXPECT_FALSE(runner.Start(backend, {}));
    ASSERT_TRUE(WaitFor([&] { return runner.Snapshot().phase == Phase::Ready; }));
    EXPECT_FALSE(runner.Start(backend, {}));
    auto credential = runner.Consume();
    ASSERT_TRUE(credential);
    EXPECT_FALSE(credential->password.view().empty());
    EXPECT_FALSE(runner.Consume());
    EXPECT_EQ(runner.Snapshot().phase, Phase::Submitted);
    EXPECT_FALSE(runner.Start(backend, {}));
    runner.Complete(false);
    ASSERT_TRUE(runner.WaitIdle(2000));
    EXPECT_EQ(calls, 1);
}
TEST(ProviderAttempt, CancellationDiscardsLateSuccessAndProgress)
{
    AttemptRunner runner([] {});
    std::atomic_bool release = false;
    ASSERT_TRUE(runner.Start(
        [&](std::atomic_bool &, const ProgressCallback &progress) {
            while (!release)
                Sleep(1);
            progress("provider.ready");
            return TestCredential();
        },
        {}));
    runner.Cancel();
    release = true;
    ASSERT_TRUE(runner.WaitIdle(2000));
    EXPECT_EQ(runner.Snapshot().phase, Phase::Cancelled);
    EXPECT_FALSE(runner.Consume());
    EXPECT_EQ(runner.Snapshot().status, "provider.cancelled");
    auto id = runner.Snapshot().id;
    ASSERT_TRUE(runner.Start([](auto &, const auto &) { return TestCredential(); }, {}));
    ASSERT_TRUE(WaitFor([&] { return runner.Snapshot().phase == Phase::Ready; }));
    EXPECT_GT(runner.Snapshot().id, id);
    runner.Cancel();
    ASSERT_TRUE(runner.WaitIdle(2000));
}
TEST(ProviderAttempt, ReadyExpiresWithoutUiCallbackAndCannotBeConsumed)
{
    AttemptRunner runner([] {});
    ASSERT_TRUE(runner.Start([](auto &, const auto &) { return TestCredential(); }, {}, 30));
    ASSERT_TRUE(runner.WaitIdle(2000));
    EXPECT_EQ(runner.Snapshot().phase, Phase::Failed);
    EXPECT_EQ(runner.Snapshot().status, "provider.expired");
    EXPECT_FALSE(runner.Consume());
}
TEST(ProviderAttempt, CancellationClearsReadyCredentialBeforeSerialization)
{
    AttemptRunner runner([] {});
    ASSERT_TRUE(runner.Start([](auto &, const auto &) { return TestCredential(); }, {}));
    ASSERT_TRUE(WaitFor([&] { return runner.Snapshot().phase == Phase::Ready; }));
    runner.Cancel();
    ASSERT_TRUE(runner.WaitIdle(2000));
    EXPECT_EQ(runner.Snapshot().phase, Phase::Cancelled);
    EXPECT_FALSE(runner.Consume());
}
TEST(ProviderAttempt, LockNotificationDuringBackendWorkDoesNotDiscardValidResult)
{
    fl::SessionEpochs epochs;
    const auto bound = epochs.authentication;
    AttemptRunner runner([] {});
    std::atomic_bool entered = false, release = false;
    ASSERT_TRUE(runner.Start([&](auto &cancel, const auto &) {
        entered = true;
        while (!release && !cancel) Sleep(1);
        if (epochs.authentication != bound) throw std::runtime_error("auth.sessionChanged");
        return TestCredential();
    }, {}));
    ASSERT_TRUE(WaitFor([&] { return entered.load(); }));
    epochs.Observe(WTS_SESSION_LOCK);
    release = true;
    ASSERT_TRUE(WaitFor([&] { return runner.Snapshot().phase == Phase::Ready; }));
    EXPECT_TRUE(runner.Consume());
    runner.Complete(true);
    ASSERT_TRUE(runner.WaitIdle(2000));
}
TEST(ProviderAttempt, UnlockRelockDuringBackendWorkRejectsOldResult)
{
    fl::SessionEpochs epochs;
    const auto bound = epochs.authentication;
    AttemptRunner runner([] {});
    std::atomic_bool entered = false, release = false;
    ASSERT_TRUE(runner.Start([&](auto &cancel, const auto &) {
        entered = true;
        while (!release && !cancel) Sleep(1);
        if (epochs.authentication != bound) throw std::runtime_error("auth.sessionChanged");
        return TestCredential();
    }, {}));
    ASSERT_TRUE(WaitFor([&] { return entered.load(); }));
    epochs.Observe(WTS_SESSION_UNLOCK);
    epochs.Observe(WTS_SESSION_LOCK);
    release = true;
    ASSERT_TRUE(runner.WaitIdle(2000));
    EXPECT_EQ(runner.Snapshot().status, "auth.sessionChanged");
    EXPECT_FALSE(runner.Consume());
}
TEST(ProviderAttempt, ClosedAuthPipeIsReportedAsCommunicationFailure)
{
    AttemptRunner runner([] {});
    ASSERT_TRUE(runner.Start(
        [](auto &, const auto &) -> CredentialData {
            throw std::runtime_error("ipc.transfer: 232;worker.exit=0");
        },
        {}));
    ASSERT_TRUE(runner.WaitIdle(2000));
    EXPECT_EQ(runner.Snapshot().phase, Phase::Failed);
    EXPECT_EQ(runner.Snapshot().status, "ipc.transfer: 232;worker.exit=0");
    EXPECT_TRUE(runner.Snapshot().terminal);
}
TEST(ProviderAttempt, TerminalFailureCannotBeOverwrittenByCancelOrProgress)
{
    AttemptRunner runner([] {});
    std::atomic_bool release = false;
    ASSERT_TRUE(runner.Start(
        [&](auto &, const ProgressCallback &progress) -> CredentialData {
            progress("vision.recognizing");
            while (!release)
                Sleep(1);
            throw std::runtime_error("liveness.antispoofFailed");
        },
        {}));
    ASSERT_TRUE(WaitFor([&] { return runner.Snapshot().status == "vision.recognizing"; }));
    release = true;
    ASSERT_TRUE(runner.WaitIdle(2000));
    ASSERT_EQ(runner.Snapshot().phase, Phase::Failed);
    ASSERT_EQ(runner.Snapshot().status, "liveness.antispoofFailed");
    runner.Cancel();
    runner.Complete(false);
    EXPECT_EQ(runner.Snapshot().phase, Phase::Failed);
    EXPECT_EQ(runner.Snapshot().status, "liveness.antispoofFailed");
    EXPECT_TRUE(runner.Snapshot().terminal);
}
TEST(ProviderAttempt, FailureRequiresExplicitNewAttemptAndDestructionCancelsWorker)
{
    std::atomic_bool observed = false;
    {
        AttemptRunner runner([] {});
        ASSERT_TRUE(runner.Start(
            [](auto &, const auto &) -> CredentialData { throw std::runtime_error("unit.failed"); }, {}));
        ASSERT_TRUE(runner.WaitIdle(2000));
        EXPECT_EQ(runner.Snapshot().phase, Phase::Failed);
        EXPECT_EQ(runner.Snapshot().status, "unit.failed");
        EXPECT_FALSE(runner.Consume());
        ASSERT_TRUE(runner.Start(
            [&](std::atomic_bool &cancel, const auto &) {
                while (!cancel)
                    Sleep(1);
                observed = true;
                return TestCredential();
            },
            {}));
    }
    EXPECT_TRUE(WaitFor([&] { return observed.load(); }));
}
TEST(ProviderPresentation, OnlyHealthyOverlayHidesAllNativeFields)
{
    EXPECT_EQ(ResolveSurfaceMode(true, true, true, true), SurfaceMode::OverlayOnly);
    EXPECT_EQ(ResolveSurfaceMode(true, false, true, true), SurfaceMode::NativeFallback);
    EXPECT_EQ(ResolveSurfaceMode(true, true, false, true), SurfaceMode::NativeFallback);
    EXPECT_EQ(ResolveSurfaceMode(true, true, true, false), SurfaceMode::NativeFallback);
    EXPECT_EQ(ResolveSurfaceMode(false, true, true, true), SurfaceMode::Hidden);
}
TEST(ProviderPresentation, CredentialHandoffNeverShowsNativeFallbackControls)
{
    EXPECT_EQ(ResolveSurfaceMode(true, true, true, true, false), SurfaceMode::OverlayOnly);
    EXPECT_EQ(ResolveSurfaceMode(true, false, true, true, false), SurfaceMode::Hidden);
    EXPECT_EQ(ResolveSurfaceMode(true, true, false, true, false), SurfaceMode::Hidden);
    EXPECT_EQ(ResolveSurfaceMode(true, true, true, false, false), SurfaceMode::Hidden);
    EXPECT_EQ(ResolveSurfaceMode(false, true, true, true, false), SurfaceMode::Hidden);
}
TEST(ProviderPresentation, HoldsVerifiedFeedbackFromTheFirstVisibleFrame)
{
    VerifiedHold hold;
    EXPECT_EQ(hold.Remaining(1, 100, VerifiedFeedback::Pending), 16u);
    EXPECT_EQ(hold.Remaining(1, 130, VerifiedFeedback::Visible), 240u);
    EXPECT_EQ(hold.Remaining(1, 230, VerifiedFeedback::Visible), 140u);
    EXPECT_EQ(hold.Remaining(1, 369, VerifiedFeedback::Visible), 1u);
    EXPECT_EQ(hold.Remaining(1, 370, VerifiedFeedback::Visible), 0u);
    EXPECT_EQ(hold.Remaining(1, 400, VerifiedFeedback::Visible), 0u);
}
TEST(ProviderPresentation, BypassesTheHoldWhenVerifiedFeedbackCannotBeShown)
{
    VerifiedHold hold;
    EXPECT_EQ(hold.Remaining(1, 100, VerifiedFeedback::Unavailable), 0u);
    EXPECT_EQ(hold.Remaining(1, 105, VerifiedFeedback::Visible), 0u);
    EXPECT_EQ(hold.Remaining(2, 120, VerifiedFeedback::Pending), 16u);
    EXPECT_EQ(hold.Remaining(2, 183, VerifiedFeedback::Pending), 1u);
    EXPECT_EQ(hold.Remaining(2, 184, VerifiedFeedback::Visible), 0u);
    EXPECT_EQ(hold.Remaining(3, 190, VerifiedFeedback::Visible), 240u);
    EXPECT_EQ(hold.Remaining(3, 201, VerifiedFeedback::Unavailable), 0u);
    EXPECT_EQ(hold.Remaining(3, 205, VerifiedFeedback::Visible), 0u);
}
