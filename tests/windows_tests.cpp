#include <gtest/gtest.h>
#include "fl/console_layout.hpp"
#include "fl/console_recovery.hpp"
#include "fl/credentials.hpp"
#include "fl/vision.hpp"
#include "fl/capture.hpp"
#include <ntsecapi.h>
#include <wincred.h>
#include <opencv2/imgproc.hpp>
using namespace fl;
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
    CapturedFrames frames({{"capturePipe", uintptr_t(0)},
                           {"captureFrame", reinterpret_cast<uintptr_t>(readOnly)}});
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
    EXPECT_EQ(r.right-r.left, 896);
    EXPECT_EQ(r.bottom-r.top, 840);
    EXPECT_EQ(r.left, (1920-896)/2);
    EXPECT_EQ(fl::console::WindowStyle & (WS_THICKFRAME | WS_MAXIMIZEBOX), 0u);
    EXPECT_NE(fl::console::WindowStyle & WS_MINIMIZEBOX, 0u);
}
TEST(ConsoleLayout, DpiAndConstrainedWorkAreasStayInsideMargin)
{
    for (UINT dpi : {96u, 120u, 144u, 192u, 240u})
    {
        for (RECT work : {RECT{0,0,1920,1040}, RECT{-1366,0,0,728}})
        {
            LONG margin = MulDiv(12, dpi, 96);
            auto r = fl::console::WindowBounds(work, dpi, {16,40}, POINT{3000,-3000});
            EXPECT_GE(r.left, work.left+margin);
            EXPECT_GE(r.top, work.top+margin);
            EXPECT_LE(r.right, work.right-margin);
            EXPECT_LE(r.bottom, work.bottom-margin);
            EXPECT_GT(r.right,r.left);
            EXPECT_GT(r.bottom,r.top);
        }
    }
}
TEST(ConsoleLayout, MonitorMoveAndDegenerateWorkArea)
{
    auto r = fl::console::WindowBounds({-2560,-100,0,1340},144,{24,60},POINT{-2000,100});
    EXPECT_EQ(r.left,-2000);
    EXPECT_EQ(r.top,62); // Bottom edge is constrained to 1340 - 18 DIP-scaled margin.
    EXPECT_EQ(r.right-r.left,1344);
    auto tiny = fl::console::WindowBounds({10,20,11,21},0,{0,0});
    EXPECT_EQ(tiny.left,10); EXPECT_EQ(tiny.right,11);
    EXPECT_EQ(tiny.top,20); EXPECT_EQ(tiny.bottom,21);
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
