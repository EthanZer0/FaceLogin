#include "fl/provider_diagnostics.hpp"
#include "fl/provider_presentation.hpp"
#include <gtest/gtest.h>
using namespace fl;
using namespace fl::provider;
namespace
{
login_entry::State Entry(uint64_t generation = 10)
{
    return {generation, 0, 6, 100, true};
}
AttemptSnapshot At(Phase phase, bool running = false)
{
    AttemptSnapshot result;
    result.phase = phase;
    result.running = running;
    return result;
}
}
TEST(ProviderLogin, AuthorizedEntryCanStartBeforeFirstSelectionOnlyOnce)
{
    LoginActivation login;
    login.Observe(Entry(), 6, CPUS_LOGON);
    EXPECT_EQ(login.selection, TileSelection::Unknown);
    ASSERT_TRUE(login.CanClaim(Phase::Waiting));
    login.Claimed(true);
    EXPECT_TRUE(login.entry);
    EXPECT_FALSE(login.eligible);
    EXPECT_FALSE(login.CanStart(false, At(Phase::Waiting)));
    EXPECT_TRUE(login.CanStart(true, At(Phase::Waiting)));
    login.Started();
    EXPECT_FALSE(login.CanStart(true, At(Phase::Waiting)));
    EXPECT_FALSE(login.CanClaim(Phase::Waiting));
}
TEST(ProviderLogin, ReenumerationRetainsEntryAndInFlightAutomaticFlow)
{
    LoginActivation login;
    auto state = Entry();
    login.Observe(state, 6, CPUS_LOGON);
    login.Claimed(true);
    login.Started();
    state.autoAttemptGeneration = state.generation;
    for (auto phase : {Phase::Recognizing, Phase::Ready, Phase::Submitted})
    {
        EXPECT_FALSE(login.Observe(state, 6, CPUS_LOGON));
        EXPECT_TRUE(login.entry);
        EXPECT_TRUE(login.automaticAttempt);
        EXPECT_FALSE(login.CanClaim(phase));
        EXPECT_FALSE(login.CanStart(true, At(phase)));
        EXPECT_EQ(login.AutoFlow(phase), phase != Phase::Submitted);
    }
}
TEST(ProviderLogin, FailureCancellationAndCompletionDoNotAutomaticallyRetry)
{
    LoginActivation login;
    login.Observe(Entry(), 6, CPUS_LOGON);
    login.Claimed(true);
    login.Started();
    for (auto phase : {Phase::Failed, Phase::Cancelled, Phase::Completed})
    {
        EXPECT_FALSE(login.AutoFlow(phase));
        EXPECT_FALSE(login.CanStart(true, At(phase)));
        EXPECT_FALSE(login.CanClaim(phase));
    }
    EXPECT_FALSE(login.CanClaim(Phase::Waiting));
}
TEST(ProviderLogin, ExplicitDeselectionRevokesStartEvenAfterReselection)
{
    for (bool claim : {false, true})
    {
        LoginActivation login;
        login.Observe(Entry(), 6, CPUS_LOGON);
        if (claim) login.Claimed(true);
        login.Deselect();
        EXPECT_FALSE(login.CanStart(true, At(Phase::Waiting)));
        EXPECT_FALSE(login.AutoFlow(Phase::Waiting));
        login.selection = TileSelection::Selected;
        EXPECT_FALSE(login.CanClaim(Phase::Waiting));
        EXPECT_FALSE(login.CanStart(true, At(Phase::Waiting)));
        EXPECT_FALSE(login.AutoFlow(Phase::Waiting));
    }
}
TEST(ProviderLogin, DeniedClaimCannotBeRetriedByEventRebinding)
{
    LoginActivation login;
    login.Observe(Entry(), 6, CPUS_LOGON);
    login.Claimed(false);
    login.Observe(Entry(), 6, CPUS_LOGON);
    EXPECT_FALSE(login.CanClaim(Phase::Waiting));
    EXPECT_FALSE(login.AutoFlow(Phase::Waiting));
    EXPECT_FALSE(login.CanStart(true, At(Phase::Waiting)));
}
TEST(ProviderLogin, LateClaimCannotRearmAfterDeselectAndReselect)
{
    LoginActivation login;
    login.Observe(Entry(), 6, CPUS_LOGON);
    const auto revision = login.revocation;
    EXPECT_TRUE(login.AcceptsClaim(10, 6, revision));
    login.Deselect();
    login.selection = TileSelection::Selected;
    EXPECT_FALSE(login.AcceptsClaim(10, 6, revision));
    EXPECT_FALSE(login.AcceptsClaim(9, 6, login.revocation));
    EXPECT_FALSE(login.AcceptsClaim(10, 7, login.revocation));
}
TEST(ProviderLogin, NoEntryUnlockWrongConsoleAndConsumedEntryCannotClaim)
{
    for (auto scenario : {CPUS_LOGON, CPUS_UNLOCK_WORKSTATION})
    {
        for (int variant = 0; variant != 5; ++variant)
        {
            auto state = Entry();
            if (variant == 0) state.active = false;
            if (variant == 1) state.session = 7;
            if (variant == 2) state.autoAttemptGeneration = state.generation;
            if (variant == 3) state.generation = 0;
            LoginActivation login;
            login.Observe(state, variant == 4 ? MAXDWORD : 6, scenario);
            EXPECT_FALSE(login.CanClaim(Phase::Waiting));
            EXPECT_FALSE(login.AutoFlow(Phase::Waiting));
        }
    }
    LoginActivation unlock;
    unlock.Observe(Entry(), 6, CPUS_UNLOCK_WORKSTATION);
    EXPECT_FALSE(unlock.CanClaim(Phase::Waiting));
}
TEST(ProviderLogin, EntryCompletionClearsAutomaticIntent)
{
    LoginActivation login;
    auto state = Entry();
    login.Observe(state, 6, CPUS_LOGON);
    login.Claimed(true);
    login.Started();
    state.active = false;
    login.Observe(state, 6, CPUS_LOGON);
    EXPECT_FALSE(login.entry);
    EXPECT_FALSE(login.automaticAttempt);
    EXPECT_FALSE(login.AutoFlow(Phase::Ready));
}
TEST(ProviderLogin, NewGenerationOrSessionDropsOldIntentAndArmsOnlyFreshEntry)
{
    LoginActivation login;
    login.Observe(Entry(), 6, CPUS_LOGON);
    login.Claimed(true);
    login.Started();
    EXPECT_TRUE(login.Observe(Entry(11), 6, CPUS_LOGON));
    EXPECT_FALSE(login.automaticAttempt);
    EXPECT_FALSE(login.armed);
    EXPECT_TRUE(login.CanClaim(Phase::Waiting));
    EXPECT_FALSE(login.CanClaim(Phase::Recognizing));
    EXPECT_TRUE(login.Observe(Entry(11), 7, CPUS_LOGON));
    EXPECT_FALSE(login.entry);
}
TEST(ProviderLogin, RunningOrReadyAttemptCannotStartAnotherCameraAttempt)
{
    LoginActivation login;
    login.Observe(Entry(), 6, CPUS_LOGON);
    login.Claimed(true);
    EXPECT_FALSE(login.CanStart(true, At(Phase::Waiting, true)));
    for (auto phase : {Phase::Recognizing, Phase::Ready, Phase::Submitted, Phase::Failed, Phase::Cancelled})
        EXPECT_FALSE(login.CanStart(true, At(phase)));
    EXPECT_FALSE(login.AutoFlow(Phase::Failed));
    EXPECT_FALSE(login.AutoFlow(Phase::Cancelled));
}
TEST(ProviderLogin, ReenumerationCannotExtendReadyCredentialExpiry)
{
    LoginActivation login;
    auto state = Entry();
    login.Observe(state, 6, CPUS_LOGON);
    login.Claimed(true);
    login.Started();
    AttemptRunner runner([] {});
    ASSERT_TRUE(runner.Start([](auto &, const auto &) {
        CredentialData result;
        result.password = Secret(L"unit-test-only");
        return result;
    }, {}, 40));
    state.autoAttemptGeneration = state.generation;
    for (int i = 0; i != 10; ++i)
    {
        EXPECT_FALSE(login.Observe(state, 6, CPUS_LOGON));
        EXPECT_FALSE(login.CanStart(true, runner.Snapshot()));
    }
    ASSERT_TRUE(runner.WaitIdle(2000));
    EXPECT_EQ(runner.Snapshot().phase, Phase::Failed);
    EXPECT_EQ(runner.Snapshot().status, "provider.expired");
    EXPECT_FALSE(runner.Consume());
    EXPECT_FALSE(login.AutoFlow(runner.Snapshot().phase));
}
TEST(ProviderLoginDiagnostics, ExplicitWhitelistContainsNoCredentialOrIdentityFields)
{
    LoginActivation login;
    login.Observe(Entry(), 6, CPUS_LOGON);
    auto trace = LifecycleTrace(login, At(Phase::Ready), 4, true, true, CPUS_LOGON,
                                "provider.serialization", "returned");
    std::vector<std::string> keys;
    for (const auto &[key, value] : trace.items()) keys.push_back(key);
    EXPECT_EQ(keys, (std::vector<std::string>{"activation", "advised", "armed", "attempt", "automaticAttempt",
        "credential", "entry", "entrySession", "event", "generation", "phase", "pid", "reason", "scenario", "selected", "session", "surfaceActive", "time"}));
    EXPECT_EQ(trace.at("generation"), 10);
    EXPECT_EQ(trace.at("phase"), static_cast<int>(Phase::Ready));
}
TEST(ProviderLogin, AuthorizedAutomaticEntryOwnsSurfaceAndSubmissionWithoutSetSelected)
{
    LoginActivation login;
    login.Observe(Entry(), 6, CPUS_LOGON);
    EXPECT_FALSE(login.UseSurface(false));
    login.Claimed(true);
    EXPECT_FALSE(login.UseSurface(false));
    login.Started();
    EXPECT_EQ(login.selection, TileSelection::Unknown);
    EXPECT_TRUE(login.UseSurface(false));
    EXPECT_TRUE(login.CanSubmit(false, true));
    EXPECT_FALSE(login.CanSubmit(false, false));
    // Windows may skip SetSelected when immediately serializing an automatic credential.
    EXPECT_TRUE(IsVisible(DisplayState::Recognizing, login.UseSurface(false), true, true));
    EXPECT_TRUE(IsVisible(DisplayState::Failed, login.UseSurface(false), true, false));
}
TEST(ProviderLogin, AutomaticFailureKeepsFeedbackAndManualRetrySurfaceWithoutAutoRetry)
{
    LoginActivation login;
    login.Observe(Entry(), 6, CPUS_LOGON);
    login.Claimed(true);
    login.Started();
    EXPECT_FALSE(login.AutoFlow(Phase::Failed));
    EXPECT_TRUE(login.UseSurface(false));
    login.automaticAttempt = false; // Explicit manual retry, as in Credential::StartTask.
    EXPECT_TRUE(login.UseSurface(false));
    EXPECT_FALSE(login.AutoFlow(Phase::Recognizing));
    login.Deselect();
    EXPECT_FALSE(login.UseSurface(false));
    EXPECT_FALSE(login.CanSubmit(false, true));
}
TEST(ProviderLogin, EntryCompletionAndRebindingCannotGrantUnselectedSubmission)
{
    LoginActivation login;
    auto state = Entry();
    login.Observe(state, 6, CPUS_LOGON);
    EXPECT_FALSE(login.CanSubmit(false, true));
    login.Claimed(true);
    login.Started();
    state.autoAttemptGeneration = state.generation;
    login.Observe(state, 6, CPUS_LOGON);
    EXPECT_TRUE(login.CanSubmit(false, true));
    state.active = false;
    login.Observe(state, 6, CPUS_LOGON);
    EXPECT_FALSE(login.CanSubmit(false, true));
    EXPECT_TRUE(login.CanSubmit(true, true)); // Ordinary genuinely selected tile.
}
