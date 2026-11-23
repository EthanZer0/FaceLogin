#include <gtest/gtest.h>
#include <atomic>
#include "fl/console_layout.hpp"
#include "fl/console_recovery.hpp"
#include "fl/provider_presentation.hpp"
#include "fl/provider_art.hpp"
#include "fl/credentials.hpp"
#include "fl/vision.hpp"
#include "fl/capture.hpp"
#include <ntsecapi.h>
#include <wincred.h>
#include <opencv2/imgproc.hpp>
using namespace fl;
using namespace std::chrono_literals;
TEST(CaptureTransport, RejectsInvalidDimensionsAndCopiesBeforeNextFrame)
{
    std::array<BYTE, 6> pixels{1, 2, 3, 4, 5, 6};
    EXPECT_THROW(CopyCapturedPixels(pixels.data(), 1921, 1), std::exception);
    EXPECT_THROW(CopyCapturedPixels(pixels.data(), 1, 1081), std::exception);
    EXPECT_THROW(CopyCapturedPixels(pixels.data(), -1, 1), std::exception);
    EXPECT_THROW(CopyCapturedPixels(pixels.data(), 0, 1), std::exception);
    EXPECT_THROW(CopyCapturedPixels(nullptr, 1, 1), std::exception);
    auto frame = CopyCapturedPixels(pixels.data(), 2, 1);
    pixels.fill(0);
    EXPECT_EQ(frame.at<cv::Vec3b>(0, 0), cv::Vec3b(1, 2, 3));
    EXPECT_EQ(frame.at<cv::Vec3b>(0, 1), cv::Vec3b(4, 5, 6));
}
TEST(CaptureTransport, InferenceMappingCannotBeOpenedForWriting)
{
    Handle mapping(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                      static_cast<DWORD>(CaptureFrameCapacity), nullptr));
    ASSERT_TRUE(mapping);
    HANDLE readOnly = nullptr;
    ASSERT_TRUE(DuplicateHandle(GetCurrentProcess(), mapping.get(), GetCurrentProcess(), &readOnly,
                                FILE_MAP_READ, FALSE, 0));
    CapturedFrames frames(
        {{"capturePipe", uintptr_t(0)}, {"captureFrame", reinterpret_cast<uintptr_t>(readOnly)}});
    EXPECT_TRUE(frames.ReadOnly());
}
std::wstring PackedString(const PackedCredential &p, const UNICODE_STRING &s)
{
    auto offset = reinterpret_cast<uintptr_t>(s.Buffer);
    if (offset > p.bytes.size() || s.Length > p.bytes.size() - offset)
        throw std::runtime_error("bad offset");
    return {reinterpret_cast<const wchar_t *>(p.bytes.data() + offset), static_cast<size_t>(s.Length / 2)};
}
class Serialization : public testing::TestWithParam<CREDENTIAL_PROVIDER_USAGE_SCENARIO>
{
};
TEST_P(Serialization, DomainUpnDoesNotChangeNativeIdentity)
{
    CredentialApis api;
    Identity id{"S-1-5-21-1-2-3-1001",        "CORP", "alice", "CORP\\alice", "alice@corp.example", "",
                AccountKind::ActiveDirectory, true};
    auto result = Serialize(id, Secret(L"dummy-test-only-测试"), GetParam(), api);
    ASSERT_GE(result.bytes.size(), sizeof(KERB_INTERACTIVE_UNLOCK_LOGON));
    auto *logon = reinterpret_cast<const KERB_INTERACTIVE_UNLOCK_LOGON *>(result.bytes.data());
    EXPECT_EQ(result.package, api.Negotiate());
    EXPECT_EQ(logon->Logon.MessageType,
              GetParam() == CPUS_LOGON ? KerbInteractiveLogon : KerbWorkstationUnlockLogon);
    EXPECT_EQ(PackedString(result, logon->Logon.LogonDomainName), L"CORP");
    EXPECT_EQ(PackedString(result, logon->Logon.UserName), L"alice");
    auto password = PackedString(result, logon->Logon.Password);
    CRED_PROTECTION_TYPE type = CredUnprotected;
    EXPECT_TRUE(CredIsProtectedW(password.data(), &type));
    EXPECT_NE(type, CredUnprotected);
    Wipe(password);
}
TEST_P(Serialization, LocalEmptyPasswordStillHasNativeLayout)
{
    CredentialApis api;
    Identity id{"sid", "PC", "alice", "PC\\alice", "", "", AccountKind::Local, true};
    auto result = Serialize(id, Secret{}, GetParam(), api);
    auto *logon = reinterpret_cast<const KERB_INTERACTIVE_UNLOCK_LOGON *>(result.bytes.data());
    EXPECT_TRUE(PackedString(result, logon->Logon.Password).empty());
    EXPECT_EQ(PackedString(result, logon->Logon.LogonDomainName), L"PC");
}
INSTANTIATE_TEST_SUITE_P(LoginAndUnlock, Serialization, testing::Values(CPUS_LOGON, CPUS_UNLOCK_WORKSTATION));
struct FakeApis : CredentialApis
{
    bool failPackage = false, failProtection = false, providerCalled = false;
    ULONG Negotiate() override
    {
        if (failPackage)
            throw std::runtime_error("package");
        return 55;
    }
    Secret Protect(const Secret &p) override
    {
        if (failProtection)
            throw std::runtime_error("protect");
        return Secret(p.view());
    }
    std::vector<BYTE> PackProvider(const std::wstring &q, const Secret &) override
    {
        providerCalled = true;
        EXPECT_EQ(q, L"MicrosoftAccount\\alice@example.test");
        return {1, 2, 3};
    }
};
TEST(SerializationFailure, PackageAndProtectionFailuresDoNotPack)
{
    FakeApis api;
    Identity id{"sid",
                "MicrosoftAccount",
                "alice@example.test",
                "MicrosoftAccount\\alice@example.test",
                "alice@example.test",
                "",
                AccountKind::MicrosoftAccount,
                true};
    api.failPackage = true;
    EXPECT_THROW(Serialize(id, Secret(L"dummy"), CPUS_LOGON, api), std::exception);
    EXPECT_FALSE(api.providerCalled);
    api.failPackage = false;
    api.failProtection = true;
    EXPECT_THROW(Serialize(id, Secret(L"dummy"), CPUS_LOGON, api), std::exception);
    EXPECT_FALSE(api.providerCalled);
    api.failProtection = false;
    auto result = Serialize(id, Secret(L"dummy"), CPUS_LOGON, api);
    EXPECT_TRUE(api.providerCalled);
    EXPECT_EQ(result.package, 55);
    EXPECT_THROW(Serialize(id, Secret(L"dummy"), CPUS_CREDUI, api), std::exception);
}
TEST(SerializationFailure, IdentityMustBeVerified)
{
    FakeApis api;
    Identity id;
    EXPECT_THROW(Serialize(id, Secret{}, CPUS_LOGON, api), std::exception);
    id.verified = true;
    id.kind = AccountKind::Entra;
    EXPECT_THROW(Serialize(id, Secret{}, CPUS_LOGON, api), std::exception);
}
TEST(Serialization, MicrosoftPackingUsesActualWindowsApiWithoutAuthentication)
{
    CredentialApis api;
    Identity identity{"S-1-5-21-1-2-3-1001",         "MicrosoftAccount",
                      "dummy@example.test",          "MicrosoftAccount\\dummy@example.test",
                      "dummy@example.test",          "",
                      AccountKind::MicrosoftAccount, true};
    auto packed = Serialize(identity, Secret(L"dummy-test-only"), CPUS_LOGON, api);
    EXPECT_FALSE(packed.bytes.empty());
    EXPECT_EQ(packed.package, api.Negotiate());
}
TEST(Alignment, IdentityAndSimilarityTransform)
{
    cv::Mat input(112, 112, CV_8UC3);
    cv::randu(input, 0, 255);
    std::array<cv::Point2f, 5> points{{{38.2946f, 51.6963f},
                                       {73.5318f, 51.5014f},
                                       {56.0252f, 71.7366f},
                                       {41.5493f, 92.3655f},
                                       {70.7299f, 92.2041f}}};
    auto aligned = Align(input, points);
    EXPECT_LE(cv::norm(input, aligned, cv::NORM_INF), 1);
    cv::Mat large;
    cv::resize(input, large, {224, 224});
    for (auto &p : points)
        p *= 2;
    auto twice = Align(large, points);
    EXPECT_EQ(twice.size(), cv::Size(112, 112));
    EXPECT_LT(cv::norm(input, twice, cv::NORM_L1) / input.total() / 3, 55);
}
TEST(Alignment, RejectsNonFinitePoints)
{
    cv::Mat input(112, 112, CV_8UC3);
    std::array<cv::Point2f, 5> points{};
    points[0].x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_THROW(Align(input, points), std::exception);
}
TEST(ProviderCom, LoadsWithoutRegistrationAndRejectsUnsupportedScenarios)
{
    auto module = LoadLibraryW((ExeDir() / L"FaceLoginCredentialProvider.dll").c_str());
    ASSERT_NE(module, nullptr);
    auto factoryFn = reinterpret_cast<HRESULT(WINAPI *)(REFCLSID, REFIID, void **)>(
        GetProcAddress(module, "DllGetClassObject"));
    auto unloadFn = reinterpret_cast<HRESULT(WINAPI *)()>(GetProcAddress(module, "DllCanUnloadNow"));
    ASSERT_NE(factoryFn, nullptr);
    ASSERT_NE(unloadFn, nullptr);
    IClassFactory *factory = nullptr;
    ASSERT_EQ(factoryFn(ProviderGuid, IID_IClassFactory, reinterpret_cast<void **>(&factory)), S_OK);
    ICredentialProvider *provider = nullptr;
    ASSERT_EQ(factory->CreateInstance(nullptr, IID_ICredentialProvider, reinterpret_cast<void **>(&provider)),
              S_OK);
    EXPECT_EQ(provider->SetUsageScenario(CPUS_CREDUI, 0), E_NOTIMPL);
    EXPECT_EQ(provider->SetUsageScenario(CPUS_LOGON, 0), S_OK);
    DWORD count = 0, selected = 0;
    BOOL autologon = TRUE;
    EXPECT_EQ(provider->GetCredentialCount(&count, &selected, &autologon), S_OK);
    EXPECT_EQ(count, 1);
    EXPECT_EQ(selected, 0u);
    EXPECT_FALSE(autologon);
    ICredentialProviderCredential *credential = nullptr;
    ASSERT_EQ(provider->GetCredentialAt(0, &credential), S_OK);
    PWSTR label = nullptr;
    EXPECT_EQ(credential->GetStringValue(2, &label), S_OK);
    ASSERT_NE(label, nullptr);
    EXPECT_NE(std::wstring(label), L"action.recognize");
    CoTaskMemFree(label);
    EXPECT_EQ(credential->CommandLinkClicked(3), S_OK);
    EXPECT_EQ(provider->GetCredentialCount(&count, &selected, &autologon), S_OK);
    EXPECT_EQ(count, 0);
    credential->Release();
    provider->Release();
    factory->Release();
    EXPECT_EQ(unloadFn(), S_OK);
    FreeLibrary(module);
}
TEST(ConsoleLayout, DefaultSizeAndFixedWindowStyle)
{
    auto r = fl::console::WindowBounds({0, 0, 1920, 1040}, 96, {16, 40});
    EXPECT_EQ(r.right - r.left, 816);
    EXPECT_EQ(r.bottom - r.top, 840);
    EXPECT_EQ(r.left, (1920 - 816) / 2);
    EXPECT_NE(fl::console::WindowStyle & WS_THICKFRAME, 0u);
    EXPECT_EQ(fl::console::WindowStyle & WS_MAXIMIZEBOX, 0u);
    EXPECT_NE(fl::console::WindowStyle & WS_MINIMIZEBOX, 0u);
}
TEST(ConsoleLayout, CustomTitleBarUsesTheFullWindowAsTheFixedClientArea)
{
    using namespace fl::console;
    for (const UINT dpi : {96u, 120u, 144u, 192u, 240u})
    {
        SCOPED_TRACE(dpi);
        const auto fallback = WindowFrame(dpi, false);
        const auto custom = WindowFrame(dpi, true);
        EXPECT_GT(fallback.cy, 0);
        EXPECT_EQ(custom.cx, 0);
        EXPECT_EQ(custom.cy, 0);
        const auto bounds = WindowBounds({-3840, -200, 0, 1960}, dpi, custom, POINT{-3600, 30});
        EXPECT_EQ(bounds.right - bounds.left, MulDiv(800, dpi, 96));
        EXPECT_EQ(bounds.bottom - bounds.top, MulDiv(800, dpi, 96));
        EXPECT_EQ(bounds.left, -3600);
        EXPECT_EQ(bounds.top, std::min<LONG>(30, 1960 - MulDiv(812, dpi, 96)));
    }
}
TEST(ConsoleLayout, DpiAndConstrainedWorkAreasStayInsideMargin)
{
    for (UINT dpi : {96u, 120u, 144u, 192u, 240u})
    {
        for (RECT work : {RECT{0, 0, 1920, 1040}, RECT{-1366, 0, 0, 728}})
        {
            LONG margin = MulDiv(12, dpi, 96);
            auto r = fl::console::WindowBounds(work, dpi, {16, 40}, POINT{3000, -3000});
            EXPECT_GE(r.left, work.left + margin);
            EXPECT_GE(r.top, work.top + margin);
            EXPECT_LE(r.right, work.right - margin);
            EXPECT_LE(r.bottom, work.bottom - margin);
            EXPECT_GT(r.right, r.left);
            EXPECT_GT(r.bottom, r.top);
        }
    }
}
TEST(ConsoleLayout, MonitorMoveAndDegenerateWorkArea)
{
    auto r = fl::console::WindowBounds({-2560, -100, 0, 1340}, 144, {24, 60}, POINT{-2000, 100});
    EXPECT_EQ(r.left, -2000);
    EXPECT_EQ(r.top, 62); // Bottom edge is constrained to 1340 - 18 DIP-scaled margin.
    EXPECT_EQ(r.right - r.left, 1224);
    auto tiny = fl::console::WindowBounds({10, 20, 11, 21}, 0, {0, 0});
    EXPECT_EQ(tiny.left, 10);
    EXPECT_EQ(tiny.right, 11);
    EXPECT_EQ(tiny.top, 20);
    EXPECT_EQ(tiny.bottom, 21);
}

TEST(ConsoleRecovery, RequiresAnExplicitBooleanConfirmation)
{
    EXPECT_FALSE(fl::console::ConfirmedRecovery(Json::object()));
    EXPECT_FALSE(fl::console::ConfirmedRecovery({{"confirmed", false}}));
    EXPECT_FALSE(fl::console::ConfirmedRecovery({{"confirmed", "true"}}));
    EXPECT_FALSE(fl::console::ConfirmedRecovery(Json::array()));
    EXPECT_TRUE(fl::console::ConfirmedRecovery({{"confirmed", true}}));
}
TEST(ConsoleRecovery, DistinguishesCancelledApprovalFromLaunchFailure)
{
    EXPECT_STREQ(fl::console::RecoveryError(false, ERROR_CANCELLED, WAIT_FAILED, 1), "recovery.cancelled");
    EXPECT_STREQ(fl::console::RecoveryError(false, ERROR_FILE_NOT_FOUND, WAIT_FAILED, 1), "recovery.failed");
}
TEST(ConsoleRecovery, OnlySuccessfulExitReportsRecovery)
{
    EXPECT_STREQ(fl::console::RecoveryError(true, 0, WAIT_TIMEOUT, 0), "recovery.timeout");
    EXPECT_STREQ(fl::console::RecoveryError(true, 0, WAIT_FAILED, 0), "recovery.failed");
    EXPECT_STREQ(fl::console::RecoveryError(true, 0, WAIT_OBJECT_0, 1), "recovery.failed");
    EXPECT_EQ(fl::console::RecoveryError(true, 0, WAIT_OBJECT_0, 0), nullptr);
}

TEST(ProviderPresentation, KeepsScanningThroughTransientRecognitionFeedback)
{
    using namespace fl::provider;
    constexpr auto state = DisplayState::Recognizing;
    for (const char *status : {"vision.noFace", "vision.noMatch", "vision.tooSmall", "vision.blurry",
                               "vision.multipleFaces", "liveness.waiting", "liveness.antispoofPrompt",
                               "liveness.antispoofFailed", "vision.recognizing"})
    {
        SCOPED_TRACE(status);
        const auto key = StatusKey(status, state);
        EXPECT_EQ(key, "provider.scanning");
        EXPECT_EQ(IconForState(state, StatusTone(state, key)), StatusIcon::Scan);
    }
}
TEST(ProviderPresentation, KeepsTheBlinkInstructionAndTerminalFeedback)
{
    using namespace fl::provider;
    constexpr auto recognizing = DisplayState::Recognizing;
    const auto blink = StatusKey("liveness.blinkPrompt", recognizing);
    EXPECT_EQ(blink, "liveness.blinkPrompt");
    EXPECT_EQ(IconForState(recognizing, StatusTone(recognizing, blink)), StatusIcon::Blink);
    EXPECT_EQ(StatusKey("vision.timeout", DisplayState::Failed), "vision.timeout");
    EXPECT_EQ(StatusKey("liveness.antispoofFailed", DisplayState::Failed), "liveness.antispoofFailed");
    EXPECT_EQ(StatusTone(DisplayState::Failed, "vision.noMatch"), Tone::Error);
    EXPECT_EQ(StatusTone(DisplayState::Ready, "provider.ready"), Tone::Success);
    EXPECT_EQ(StatusTone(DisplayState::Waiting, "provider.waiting"), Tone::Neutral);
}
TEST(ProviderPresentation, ShowsTheCheckOnlyAfterFaceVerification)
{
    using namespace fl::provider;
    EXPECT_EQ(IconForState(DisplayState::Recognizing, Tone::Progress), StatusIcon::Scan);
    EXPECT_EQ(IconForState(DisplayState::Recognizing, Tone::Guidance), StatusIcon::Blink);
    EXPECT_EQ(IconForState(DisplayState::Ready, Tone::Success), StatusIcon::Verified);
    EXPECT_EQ(IconForState(DisplayState::Submitted, Tone::Success), StatusIcon::Verified);
    EXPECT_EQ(IconForState(DisplayState::Failed, Tone::Error), StatusIcon::Retry);
    EXPECT_EQ(IconForState(DisplayState::Cancelled, Tone::Neutral), StatusIcon::Retry);
    for (auto state : {DisplayState::Waiting, DisplayState::Completed})
        EXPECT_EQ(IconForState(state, Tone::Neutral), StatusIcon::Waiting);
}
TEST(ProviderPresentation, ScanReversesAndResumesWithoutRestartingTheAttempt)
{
    using namespace fl::provider;
    const StatusClock::time_point start{};
    StatusMotion motion;
    motion.Set(StatusIcon::Scan, 1, start, true);
    EXPECT_FLOAT_EQ(motion.Frame(start).scanY, 53);
    EXPECT_FLOAT_EQ(motion.Frame(start).extent, 42);
    EXPECT_FLOAT_EQ(motion.Frame(start + 220ms).extent, 38);
    EXPECT_FLOAT_EQ(motion.Frame(start + 450ms).scanY, 80.5f);
    motion.Set(StatusIcon::Scan, 1, start + 500ms, true);
    EXPECT_FLOAT_EQ(motion.Frame(start + 900ms).scanY, 108);
    EXPECT_FLOAT_EQ(motion.Frame(start + 1800ms).scanY, 53);
    EXPECT_TRUE(motion.Frame(start + 25s).active);
    const auto before = motion.Frame(start + 1125ms).scanY;
    motion.Set(StatusIcon::Blink, 1, start + 1125ms, true);
    EXPECT_TRUE(motion.Frame(start + 1200ms).active);
    motion.Set(StatusIcon::Scan, 1, start + 2200ms, true);
    EXPECT_FLOAT_EQ(motion.Frame(start + 2200ms).scanY, before);
    EXPECT_LT(motion.Frame(start + 2425ms).scanY, before);
    motion.Set(StatusIcon::Scan, 2, start + 2600ms, false);
    EXPECT_FLOAT_EQ(motion.Frame(start + 2600ms).scanY, 80.5f);
    EXPECT_FALSE(motion.Frame(start + 2600ms).active);
}
TEST(ProviderPresentation, BlinkDemonstrationClosesAndReopensInFourHundredMilliseconds)
{
    using namespace fl::provider;
    const StatusClock::time_point start{};
    StatusMotion motion;
    motion.Set(StatusIcon::Blink, 1, start, true);
    EXPECT_TRUE(motion.Frame(start).active);
    EXPECT_FLOAT_EQ(motion.Frame(start + 100ms).blinkClosure, 0.0f);
    EXPECT_FLOAT_EQ(motion.Frame(start + 150ms).blinkClosure, 0.5f);
    motion.Set(StatusIcon::Blink, 1, start + 160ms, true);
    EXPECT_FLOAT_EQ(motion.Frame(start + 200ms).blinkClosure, 1.0f);
    EXPECT_FLOAT_EQ(motion.Frame(start + 250ms).blinkClosure, 1.0f);
    EXPECT_FLOAT_EQ(motion.Frame(start + 325ms).blinkClosure, 0.5f);
    EXPECT_FLOAT_EQ(motion.Frame(start + 400ms).blinkClosure, 0.0f);
    EXPECT_FALSE(motion.Frame(start + 400ms).active);
}
TEST(ProviderPresentation, BlinkPlaysOncePerAttemptAcrossStateChangesAndOverlayResets)
{
    using namespace fl::provider;
    const StatusClock::time_point start{};
    StatusMotion motion;
    motion.Set(StatusIcon::Blink, 1, start, true);
    EXPECT_TRUE(motion.Frame(start + 150ms).active);
    motion.Set(StatusIcon::Scan, 1, start + 200ms, true);
    EXPECT_FLOAT_EQ(motion.Frame(start + 200ms).blinkClosure, 0.0f);
    motion.Set(StatusIcon::Blink, 1, start + 250ms, true);
    EXPECT_FALSE(motion.Frame(start + 400ms).active);
    motion.Reset();
    motion.Set(StatusIcon::Blink, 1, start + 500ms, true);
    EXPECT_FALSE(motion.Frame(start + 650ms).active);
    motion.Set(StatusIcon::Blink, 2, start + 700ms, false);
    EXPECT_FALSE(motion.Frame(start + 850ms).active);
    EXPECT_FLOAT_EQ(motion.Frame(start + 850ms).blinkClosure, 0.0f);
    motion.Set(StatusIcon::Blink, 3, start + 1s, true);
    EXPECT_FLOAT_EQ(motion.Frame(start + 1200ms).blinkClosure, 1.0f);
    motion.Set(StatusIcon::Verified, 3, start + 1210ms, true);
    EXPECT_FLOAT_EQ(motion.Frame(start + 1210ms).blinkClosure, 0.0f);
    EXPECT_GT(motion.Frame(start + 1210ms).cornersAlpha, 0.0f);
}
TEST(ProviderPresentation, TerminalMotionPlaysOncePerAttemptAndHonorsReducedMotion)
{
    using namespace fl::provider;
    const StatusClock::time_point start{};
    StatusMotion motion;
    motion.Set(StatusIcon::Retry, 1, start + 100ms, true);
    EXPECT_FLOAT_EQ(motion.Frame(start + 100ms).retryAngle, -60);
    EXPECT_FLOAT_EQ(motion.Frame(start + 190ms).retryAngle, -30);
    EXPECT_FLOAT_EQ(motion.Frame(start + 190ms).retryAlpha, 0.825f);
    EXPECT_FLOAT_EQ(motion.Frame(start + 280ms).retryAngle, 0);
    motion.Set(StatusIcon::Retry, 1, start + 290ms, true);
    EXPECT_FALSE(motion.Frame(start + 290ms).active);
    motion.Set(StatusIcon::Retry, 2, start + 300ms, true);
    EXPECT_FLOAT_EQ(motion.Frame(start + 300ms).retryAngle, -60);
    motion.Set(StatusIcon::Verified, 3, start + 450ms, true);
    EXPECT_GT(motion.Frame(start + 450ms).cornersAlpha, 0);
    EXPECT_FLOAT_EQ(motion.Frame(start + 610ms).cornersAlpha, 0);
    EXPECT_FALSE(motion.Frame(start + 610ms).active);
    motion.Set(StatusIcon::Retry, 4, start + 700ms, false);
    EXPECT_FLOAT_EQ(motion.Frame(start + 700ms).retryAngle, 0);
    EXPECT_FLOAT_EQ(motion.Frame(start + 700ms).retryAlpha, 1);
    EXPECT_FALSE(motion.Frame(start + 700ms).active);
}
TEST(ProviderPresentation, EarlyAndLateDrawsKeepTheSameSixtyHertzCadence)
{
    using namespace fl::provider;
    const StatusClock::time_point start{};
    const auto first = NextStatusFrame(start, start);
    EXPECT_EQ(first - start, 16667us);
    EXPECT_EQ(NextStatusFrame(first, start + 8ms), first);
    const auto second = first + StatusFrameInterval;
    EXPECT_EQ(NextStatusFrame(first, first), second);
    EXPECT_EQ(NextStatusFrame(first, first + 4ms), second);
    EXPECT_EQ(NextStatusFrame(first, start + 51ms), start + 4 * StatusFrameInterval);
}
TEST(ProviderPresentation, InterpolatesMotionBetweenWholeMilliseconds)
{
    using namespace fl::provider;
    const StatusClock::time_point start{};
    StatusMotion motion;
    motion.Set(StatusIcon::Retry, 1, start, true);
    const auto first = motion.Frame(start + 90ms);
    const auto next = motion.Frame(start + 90ms + 500us);
    EXPECT_GT(next.retryAngle, first.retryAngle);
    EXPECT_LT(next.retryAngle, motion.Frame(start + 91ms).retryAngle);
}
TEST(ProviderPresentation, ActiveScanUsesTheArtworkAndKeepsTheNativeText)
{
    using namespace fl::provider;
    Presentation value;
    value.icon = StatusIcon::Scan;
    value.text = L"Preparing";
    value.overlayText = L"Recognizing your face";
    EXPECT_TRUE(OverlayCaption(value, true).empty());
    EXPECT_EQ(OverlayCaption(value, false), L"Recognizing your face");
    EXPECT_EQ(value.text, L"Preparing");
    value.icon = StatusIcon::Waiting;
    value.overlayText = L"Press any key to start";
    EXPECT_EQ(OverlayCaption(value, true), L"Press any key to start");
}
TEST(ProviderPresentation, MapsInternalFailuresToUserFacingStatus)
{
    using namespace fl::provider;
    constexpr auto failed = DisplayState::Failed;
    EXPECT_EQ(StatusKey("ipc.timeout: 121;worker.exit=1", failed), "ipc.timeout");
    EXPECT_EQ(StatusKey("ipc.transfer: 109;worker.exit=1", failed), "ipc.transfer");
    EXPECT_EQ(StatusKey("ipc.result;worker.exit=1", failed), "ipc.result");
    EXPECT_EQ(StatusKey("ipc.unmapped", failed), "provider.error");
    EXPECT_EQ(StatusKey("vision.noFace", failed), "vision.noFace");
    EXPECT_EQ(StatusKey("service.unavailable", failed), "service.unavailable");
    EXPECT_EQ(StatusKey("worker.launch: 5", failed), "provider.error");
    EXPECT_EQ(StatusKey("unit.failed", failed), "provider.error");
    EXPECT_EQ(StatusKey("", DisplayState::Waiting), "provider.waiting");
}
TEST(ProviderPresentation, CollapsesInitializationIntoOneShortStatus)
{
    using namespace fl::provider;
    constexpr auto state = DisplayState::Recognizing;
    for (const char *status : {"provider.preparing", "model.loading", "camera.warming"})
    {
        const auto key = StatusKey(status, state);
        EXPECT_EQ(key, "provider.preparing");
        EXPECT_EQ(IconForState(state, StatusTone(state, key)), StatusIcon::Scan);
    }
}
TEST(ProviderPresentation, HidesOutsideActiveTileAndAfterWindowsCompletesSignIn)
{
    using namespace fl::provider;
    EXPECT_TRUE(IsVisible(DisplayState::Waiting, true, true));
    EXPECT_TRUE(IsVisible(DisplayState::Failed, true, true));
    EXPECT_FALSE(IsVisible(DisplayState::Recognizing, false, true));
    EXPECT_FALSE(IsVisible(DisplayState::Ready, true, false));
    EXPECT_TRUE(IsVisible(DisplayState::Cancelled, true, true));
    for (auto state : {DisplayState::Submitted, DisplayState::Completed})
        EXPECT_FALSE(IsVisible(state, true, true));
    EXPECT_TRUE(IsVisible(DisplayState::Submitted, true, true, true));
    EXPECT_FALSE(IsVisible(DisplayState::Submitted, false, true, true));
    EXPECT_FALSE(IsVisible(DisplayState::Submitted, true, false, true));
    EXPECT_FALSE(IsVisible(DisplayState::Completed, true, true, true));
}
TEST(ProviderPresentation, KeepsTheSameVerifiedAnimationThroughWindowsHandoff)
{
    using namespace fl::provider;
    const StatusClock::time_point start{};
    StatusMotion motion;
    motion.Set(IconForState(DisplayState::Ready, Tone::Success), 4, start, true);
    const auto mid = motion.Frame(start + 80ms);
    ASSERT_TRUE(mid.active);
    motion.Set(IconForState(DisplayState::Submitted, Tone::Success), 4, start + 80ms, true);
    EXPECT_FLOAT_EQ(motion.Frame(start + 80ms).cornersAlpha, mid.cornersAlpha);
    EXPECT_FALSE(motion.Frame(start + 160ms).active);
}
TEST(ProviderPresentation, ScalesAndCentersOnNegativeCoordinateMonitors)
{
    using namespace fl::provider;
    RECT screen{-2560, -1440, 0, 0};
    for (UINT dpi : {96u, 120u, 144u, 192u, 240u})
    {
        const auto blank = StatusOverlayLayout(screen, dpi, false);
        const auto labeled = StatusOverlayLayout(screen, dpi, true);
        EXPECT_EQ(blank.mark.right - blank.mark.left, MulDiv(160, dpi, 96));
        EXPECT_EQ(blank.window.left, labeled.window.left + labeled.mark.left);
        EXPECT_EQ(blank.window.top, labeled.window.top);
        EXPECT_LE(std::abs(blank.window.left + blank.window.right - (screen.left + screen.right)), 1);
        EXPECT_LE(std::abs(blank.window.top + blank.window.bottom - (screen.top + screen.bottom)), 1);
    }
}
TEST(ProviderPresentation, BoundsLongMessagesOnSmallDisplays)
{
    using namespace fl::provider;
    const auto layout = StatusOverlayLayout({0, 0, 640, 360}, 240, true);
    EXPECT_GE(layout.window.left, 0);
    EXPECT_LE(layout.window.right, 640);
    EXPECT_LE(layout.window.bottom, 360);
    EXPECT_EQ(layout.caption.bottom - layout.caption.top, 110);
    EXPECT_LT(layout.caption.right, layout.window.right - layout.window.left);
    const auto tiny = StatusOverlayLayout({10, 20, 11, 21}, 0, true);
    EXPECT_TRUE(IsRectEmpty(&tiny.window));
}
TEST(ProviderPresentation, FlatArtworkHasTransparentMarginsAndVisibleFirstFrameFeedback)
{
    using namespace fl::provider;
    const StatusClock::time_point start{};
    constexpr int side = 160;
    const RECT mark{0, 0, side, side};
    std::vector<uint32_t> pixels(side * side);
    StatusMotion motion;
    motion.Set(StatusIcon::Scan, 1, start, true);
    DrawStatusPortrait(pixels.data(), side, side, mark, StatusIcon::Scan);
    DrawStatusFrame(pixels.data(), side, side, mark, StatusIcon::Scan, motion.Frame(start + 900ms));
    EXPECT_EQ(pixels.front(), 0u);
    EXPECT_EQ(pixels[side * 108 + 80], 0xfff1faf5u);
    std::ranges::fill(pixels, 0);
    motion.Set(StatusIcon::Verified, 1, start + 901ms, true);
    DrawStatusFrame(pixels.data(), side, side, mark, StatusIcon::Verified, motion.Frame(start + 901ms));
    EXPECT_EQ(pixels[side * 93 + 74], 0xff93edbbu);
    std::ranges::fill(pixels, 0);
    motion.Set(StatusIcon::Retry, 2, start + 1s, true);
    DrawStatusFrame(pixels.data(), side, side, mark, StatusIcon::Retry, motion.Frame(start + 1s));
    const auto entered = pixels;
    std::ranges::fill(pixels, 0);
    DrawStatusFrame(pixels.data(), side, side, mark, StatusIcon::Retry, motion.Frame(start + 1180ms));
    EXPECT_NE(entered, pixels);
    EXPECT_EQ(pixels.front(), 0u);
    EXPECT_NE(std::ranges::find(pixels, 0xffffaba1u), pixels.end());
}
TEST(ProviderPresentation, BlinkArtworkClipsThePupilAndKeepsTheFrameAlignedAcrossDpi)
{
    using namespace fl::provider;
    const StatusClock::time_point start{};
    StatusMotion motion;
    motion.Set(StatusIcon::Blink, 1, start, true);
    for (const int dpi : {96, 120, 144, 192, 240})
    {
        SCOPED_TRACE(dpi);
        const int side = MulDiv(160, dpi, 96);
        const int width = side + 24;
        const RECT mark{12, 0, 12 + side, side};
        const auto coordinate = [&](int x, int y) {
            return size_t(MulDiv(y, dpi, 96)) * width + 12 + MulDiv(x, dpi, 96);
        };
        const auto draw = [&](StatusClock::time_point time) {
            std::vector<uint32_t> pixels(size_t(width) * side);
            DrawStatusPortrait(pixels.data(), width, side, mark, StatusIcon::Blink);
            DrawStatusFrame(pixels.data(), width, side, mark, StatusIcon::Blink, motion.Frame(time));
            return pixels;
        };
        const auto open = draw(start);
        const auto closing = draw(start + 190ms);
        const auto closed = draw(start + 225ms);
        EXPECT_EQ(open.front(), 0u);
        EXPECT_EQ(open[coordinate(80, 75)], 0xffffc980u);
        EXPECT_EQ(closing[coordinate(80, 75)], 0u);
        EXPECT_EQ(closed[coordinate(80, 75)], 0u);
        EXPECT_EQ(closed[coordinate(80, 84)], 0xffffc980u);
        EXPECT_EQ(open[coordinate(51, 42)], 0xffc6e2d3u);
        EXPECT_EQ(open[coordinate(51, 42)], closed[coordinate(51, 42)]);
        EXPECT_EQ(open, draw(start + 400ms));
    }
}

namespace
{
class FallbackEvents final : public ICredentialProviderCredentialEvents2
{
    std::atomic<ULONG> refs_{1};

  public:
    int strings = 0, batches = 0;
    bool failStates = false;
    std::wstring status;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (id == IID_IUnknown || id == IID_ICredentialProviderCredentialEvents ||
            id == IID_ICredentialProviderCredentialEvents2)
            *out = static_cast<ICredentialProviderCredentialEvents2 *>(this);
        if (!*out)
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ++refs_;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        auto n = --refs_;
        if (!n)
            delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE SetFieldState(ICredentialProviderCredential *, DWORD,
                                            CREDENTIAL_PROVIDER_FIELD_STATE) override
    {
        return failStates ? E_FAIL : S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFieldInteractiveState(ICredentialProviderCredential *, DWORD,
                                                       CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFieldString(ICredentialProviderCredential *, DWORD id, LPCWSTR text) override
    {
        ++strings;
        if (id == 1)
            status = text;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFieldCheckbox(ICredentialProviderCredential *, DWORD, BOOL, LPCWSTR) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetFieldBitmap(ICredentialProviderCredential *, DWORD, HBITMAP) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetFieldComboBoxSelectedItem(ICredentialProviderCredential *, DWORD,
                                                           DWORD) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE DeleteFieldComboBoxItem(ICredentialProviderCredential *, DWORD, DWORD) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE AppendFieldComboBoxItem(ICredentialProviderCredential *, DWORD,
                                                      LPCWSTR) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetFieldSubmitButton(ICredentialProviderCredential *, DWORD, DWORD) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE OnCreatingWindow(HWND *owner) override
    {
        *owner = nullptr;
        return E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE BeginFieldUpdates() override
    {
        ++batches;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE EndFieldUpdates() override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFieldOptions(ICredentialProviderCredential *, DWORD,
                                              CREDENTIAL_PROVIDER_CREDENTIAL_FIELD_OPTIONS) override
    {
        return S_OK;
    }
};
class ProviderUiTest : public ::testing::Test
{
  protected:
    HRESULT com = E_FAIL;
    HMODULE module = nullptr;
    IClassFactory *factory = nullptr;
    ICredentialProvider *provider = nullptr;
    ICredentialProviderCredential *credential = nullptr;
    FallbackEvents *events = nullptr;
    void SetUp() override
    {
        com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        module = LoadLibraryW((ExeDir() / L"FaceLoginCredentialProvider.dll").c_str());
        ASSERT_NE(module, nullptr);
        auto create = reinterpret_cast<HRESULT(WINAPI *)(REFCLSID, REFIID, void **)>(
            GetProcAddress(module, "DllGetClassObject"));
        ASSERT_NE(create, nullptr);
        ASSERT_EQ(create(ProviderGuid, IID_IClassFactory, reinterpret_cast<void **>(&factory)), S_OK);
        ASSERT_EQ(
            factory->CreateInstance(nullptr, IID_ICredentialProvider, reinterpret_cast<void **>(&provider)),
            S_OK);
        ASSERT_EQ(provider->SetUsageScenario(CPUS_UNLOCK_WORKSTATION, 0), S_OK);
        ASSERT_EQ(provider->GetCredentialAt(0, &credential), S_OK);
        events = new FallbackEvents;
    }
    void TearDown() override
    {
        if (credential)
        {
            credential->UnAdvise();
            credential->Release();
        }
        if (provider)
            provider->Release();
        if (factory)
            factory->Release();
        if (events)
            EXPECT_EQ(events->Release(), 0u);
        if (module)
        {
            auto unload = reinterpret_cast<HRESULT(WINAPI *)()>(GetProcAddress(module, "DllCanUnloadNow"));
            EXPECT_EQ(unload(), S_OK);
            FreeLibrary(module);
        }
        if (SUCCEEDED(com))
            CoUninitialize();
    }
};
TEST_F(ProviderUiTest, UnlockDefaultsToFaceWithoutAutomaticStart)
{
    DWORD count = 0, selected = 99;
    BOOL automatic = TRUE;
    ASSERT_EQ(provider->GetCredentialCount(&count, &selected, &automatic), S_OK);
    EXPECT_EQ(count, 1u);
    EXPECT_EQ(selected, 0u);
    EXPECT_FALSE(automatic);
}
TEST_F(ProviderUiTest, MissingOverlayOwnerKeepsNativeFieldsAndManualActions)
{
    ASSERT_EQ(credential->Advise(events), S_OK);
    BOOL automatic = TRUE;
    ASSERT_EQ(credential->SetSelected(&automatic), S_OK);
    EXPECT_FALSE(automatic);
    EXPECT_GT(events->strings, 0);
    EXPECT_GT(events->batches, 0);
    CREDENTIAL_PROVIDER_FIELD_STATE state;
    CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE interactive;
    EXPECT_EQ(credential->GetFieldState(0, &state, &interactive), S_OK);
    EXPECT_EQ(state, CPFS_DISPLAY_IN_SELECTED_TILE);
    EXPECT_EQ(credential->GetFieldState(1, &state, &interactive), S_OK);
    EXPECT_EQ(state, CPFS_DISPLAY_IN_SELECTED_TILE);
    EXPECT_EQ(credential->GetFieldState(2, &state, &interactive), S_OK);
    EXPECT_EQ(interactive, CPFIS_NONE);
    PWSTR status = nullptr;
    ASSERT_EQ(credential->GetStringValue(1, &status), S_OK);
    EXPECT_NE(std::wstring(status), L"provider.waiting");
    EXPECT_FALSE(std::wstring(status).empty());
    CoTaskMemFree(status);
    DWORD adjacent = 0;
    EXPECT_EQ(credential->GetSubmitButtonValue(2, &adjacent), S_OK);
    EXPECT_EQ(adjacent, 1u);
    EXPECT_EQ(credential->GetFieldState(3, &state, &interactive), S_OK);
    EXPECT_EQ(state, CPFS_DISPLAY_IN_SELECTED_TILE);
}
TEST_F(ProviderUiTest, UnadviseRevokesCallbacksAndReselectionDoesNotAutostart)
{
    ASSERT_EQ(credential->Advise(events), S_OK);
    BOOL automatic = TRUE;
    credential->SetSelected(&automatic);
    credential->UnAdvise();
    int before = events->strings;
    credential->SetSelected(&automatic);
    EXPECT_FALSE(automatic);
    EXPECT_EQ(events->strings, before);
    credential->SetDeselected();
    EXPECT_EQ(credential->Advise(events), S_OK);
    EXPECT_EQ(credential->SetSelected(&automatic), S_OK);
    EXPECT_FALSE(automatic);
    EXPECT_EQ(credential->CommandLinkClicked(3), S_OK);
}
TEST_F(ProviderUiTest, SelectedCredentialCannotSerializeAfterUnadvise)
{
    ASSERT_EQ(credential->Advise(events), S_OK);
    BOOL automatic = FALSE;
    ASSERT_EQ(credential->SetSelected(&automatic), S_OK);
    ASSERT_EQ(credential->UnAdvise(), S_OK);
    CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE response;
    CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION serialization{};
    PWSTR message = nullptr;
    CREDENTIAL_PROVIDER_STATUS_ICON icon;
    ASSERT_EQ(credential->GetSerialization(&response, &serialization, &message, &icon), S_OK);
    EXPECT_EQ(response, CPGSR_NO_CREDENTIAL_NOT_FINISHED);
    EXPECT_EQ(serialization.cbSerialization, 0u);
    EXPECT_EQ(serialization.rgbSerialization, nullptr);
    CoTaskMemFree(message);
}
TEST_F(ProviderUiTest, EventRebindingDoesNotReplaceAuthenticationStateWithCancellation)
{
    auto status = [&] {
        PWSTR text = nullptr;
        EXPECT_EQ(credential->GetStringValue(1, &text), S_OK);
        std::wstring result = text ? text : L"";
        CoTaskMemFree(text);
        return result;
    };
    const auto original = status();
    ASSERT_FALSE(original.empty());
    ASSERT_EQ(credential->Advise(events), S_OK);
    EXPECT_EQ(status(), original);
    ASSERT_EQ(credential->UnAdvise(), S_OK);
    EXPECT_EQ(status(), original);
    ASSERT_EQ(credential->Advise(events), S_OK);
    EXPECT_EQ(status(), original);
    ASSERT_EQ(credential->Advise(events), S_OK);
    EXPECT_EQ(status(), original);
}
TEST_F(ProviderUiTest, WindowsRejectionStaysVisibleWithoutAutomaticResubmission)
{
    ASSERT_EQ(credential->Advise(events), S_OK);
    BOOL automatic = FALSE;
    credential->SetSelected(&automatic);
    PWSTR message = nullptr;
    CREDENTIAL_PROVIDER_STATUS_ICON icon = CPSI_NONE;
    EXPECT_EQ(credential->ReportResult(static_cast<NTSTATUS>(0xc000006d), 0, &message, &icon), S_OK);
    EXPECT_EQ(icon, CPSI_ERROR);
    ASSERT_NE(message, nullptr);
    std::wstring rejected = message;
    CoTaskMemFree(message);
    EXPECT_EQ(credential->SetSelected(&automatic), S_OK);
    EXPECT_FALSE(automatic);
    PWSTR current = nullptr;
    ASSERT_EQ(credential->GetStringValue(1, &current), S_OK);
    EXPECT_EQ(std::wstring(current), rejected);
    CoTaskMemFree(current);
    CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE response;
    CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION serialization{};
    message = nullptr;
    EXPECT_EQ(credential->GetSerialization(&response, &serialization, &message, &icon), S_OK);
    EXPECT_EQ(response, CPGSR_NO_CREDENTIAL_NOT_FINISHED);
    EXPECT_EQ(serialization.rgbSerialization, nullptr);
    CoTaskMemFree(message);
    CREDENTIAL_PROVIDER_FIELD_STATE state;
    CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE interactive;
    EXPECT_EQ(credential->GetFieldState(2, &state, &interactive), S_OK);
    EXPECT_EQ(interactive, CPFIS_NONE);
}

TEST_F(ProviderUiTest, RepeatedSelectionDoesNotRepublishUnchangedFields)
{
    ASSERT_EQ(credential->Advise(events), S_OK);
    BOOL automatic = FALSE;
    credential->SetSelected(&automatic);
    const int before = events->strings;
    credential->SetSelected(&automatic);
    credential->SetSelected(&automatic);
    EXPECT_EQ(events->strings, before);
    EXPECT_FALSE(automatic);
}

TEST_F(ProviderUiTest, SameSessionScenarioRetainsCredentialAcrossReenumeration)
{
    ASSERT_EQ(credential->Advise(events), S_OK);
    BOOL automatic = TRUE;
    ASSERT_EQ(credential->SetSelected(&automatic), S_OK);
    ASSERT_EQ(provider->SetUsageScenario(CPUS_UNLOCK_WORKSTATION, 0), S_OK);
    ICredentialProviderCredential *again = nullptr;
    ASSERT_EQ(provider->GetCredentialAt(0, &again), S_OK);
    EXPECT_EQ(again, credential);
    again->Release();
    credential->UnAdvise();
    ASSERT_EQ(credential->Advise(events), S_OK);
    EXPECT_EQ(credential->SetSelected(&automatic), S_OK);
    EXPECT_FALSE(automatic);
}
TEST_F(ProviderUiTest, FailedFieldCallbacksKeepNativeFallbackAndDeselectHidesFields)
{
    events->failStates = true;
    ASSERT_EQ(credential->Advise(events), S_OK);
    BOOL automatic = FALSE;
    credential->SetSelected(&automatic);
    for (DWORD id = 0; id < 4; ++id)
    {
        CREDENTIAL_PROVIDER_FIELD_STATE state;
        CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE interactive;
        ASSERT_EQ(credential->GetFieldState(id, &state, &interactive), S_OK);
        EXPECT_EQ(state, CPFS_DISPLAY_IN_SELECTED_TILE);
    }
    events->failStates = false;
    credential->SetDeselected();
    for (DWORD id = 0; id < 4; ++id)
    {
        CREDENTIAL_PROVIDER_FIELD_STATE state;
        CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE interactive;
        ASSERT_EQ(credential->GetFieldState(id, &state, &interactive), S_OK);
        EXPECT_EQ(state, CPFS_HIDDEN);
    }
}
TEST_F(ProviderUiTest, DeselectedCredentialIsNotConnectableAndHidesFields)
{
    ASSERT_EQ(credential->Advise(events), S_OK);
    BOOL automatic = FALSE;
    credential->SetSelected(&automatic);
    credential->SetDeselected();
    IConnectableCredentialProviderCredential *connectable = nullptr;
    EXPECT_EQ(credential->QueryInterface(IID_PPV_ARGS(&connectable)), E_NOINTERFACE);
    EXPECT_EQ(connectable, nullptr);
    CREDENTIAL_PROVIDER_FIELD_STATE state;
    CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE interactive;
    ASSERT_EQ(credential->GetFieldState(2, &state, &interactive), S_OK);
    EXPECT_EQ(state, CPFS_HIDDEN);
}
} // namespace
