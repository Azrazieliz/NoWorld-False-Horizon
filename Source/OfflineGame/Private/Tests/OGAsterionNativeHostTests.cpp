#include "Intelligence/OGAsterionNativeHost.h"
#include "Intelligence/OGIntelligenceService.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Async/Async.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGAsterionNativeInputAdmissionTest,
    "OfflineGame.Intelligence.NativeHost.InputAdmission",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGAsterionNativeInputAdmissionTest::RunTest(const FString& Parameters)
{
    FOGAsterionInvocation Invocation;
    auto Token=MakeShared<FOGAsterionCancellation,ESPMode::ThreadSafe>();
    const auto NoGrant=FOGAsterionNativeHost::Invoke(Invocation,Token);
    TestFalse(TEXT("Invalid process grant cannot execute"),NoGrant.bSucceeded);
    TestTrue(TEXT("Process grant is rejected before loading the native ABI"),NoGrant.Error.Contains(TEXT("positive process memory grant")));
    Invocation.ProcessMemoryBytes=1024*1024;
    const auto MissingSource=FOGAsterionNativeHost::Invoke(Invocation,Token);
    TestFalse(TEXT("Missing admitted source cannot execute"),MissingSource.bSucceeded);
    TestTrue(TEXT("Invalid source is rejected before loading the native ABI"),MissingSource.Error.Contains(TEXT("exact namespace")));
    Token->Cancel();
    const auto Cancelled=FOGAsterionNativeHost::Invoke(Invocation,Token);
    TestTrue(TEXT("Pre-cancelled work never enters the native ABI"),Cancelled.bCancelled);
    TestFalse(TEXT("Cancellation cannot report successful invocation"),Cancelled.bSucceeded);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGAsterionNativeSourceCacheTest,
    "OfflineGame.Intelligence.NativeHost.SourceCache",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGAsterionNativeSourceCacheTest::RunTest(const FString& Parameters)
{
    auto& Files=IFileManager::Get();
    const FString Fixture=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("Automation"),TEXT("AsterionSourceCache"),FGuid::NewGuid().ToString(EGuidFormats::Digits));
    if (!TestTrue(TEXT("Isolated test directory"),Files.MakeDirectory(*Fixture,true))) return false;
    ON_SCOPE_EXIT { Files.DeleteDirectory(*Fixture,false,true); };
    const FString Input=FPaths::Combine(Fixture,TEXT("fixture.asterion"));
    if (!TestTrue(TEXT("Write unique cache fixture"),FFileHelper::SaveStringToFile(FGuid::NewGuid().ToString(),*Input))) return false;
    FString Hash,Error;
    if (!TestTrue(TEXT("Hash actual fixture bytes"),FOGLocallyInstalledPackageProvider::HashFileSha256(Input,Hash,Error))) return false;
    const FString Cache=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("IntelligenceSources"),Hash);
    if (!TestFalse(TEXT("Fixture owns an unused cache identity"),Files.DirectoryExists(*Cache))) return false;
    ON_SCOPE_EXIT { Files.DeleteDirectory(*Cache,false,true); };
    FOGAsterionInvocation Invocation;
    Invocation.Source.Path=Input; Invocation.Source.Sha256=Hash;
    auto First=Invocation,Second=Invocation;
    auto A=MakeShared<FOGAsterionCancellation,ESPMode::ThreadSafe>();
    auto B=MakeShared<FOGAsterionCancellation,ESPMode::ThreadSafe>();
    auto WorkerA=Async(EAsyncExecution::ThreadPool,[&First,A]()
    { FString E; return FOGIntelligenceService::MaterializeSources(First,A,E); });
    auto WorkerB=Async(EAsyncExecution::ThreadPool,[&Second,B]()
    { FString E; return FOGIntelligenceService::MaterializeSources(Second,B,E); });
    TestTrue(TEXT("First worker retains exact source bytes"),WorkerA.Get());
    TestTrue(TEXT("Concurrent worker reuses the same immutable source"),WorkerB.Get());
    TestEqual(TEXT("Both workers reference the same physical file"),First.Source.Path,Second.Source.Path);
    FString Actual;
    TestTrue(TEXT("Retained cache bytes match source"),FOGLocallyInstalledPackageProvider::HashFileSha256(First.Source.Path,Actual,Error) && Actual==Hash);
    TArray<FString> Pending;
    Files.FindFiles(Pending,*FPaths::Combine(Cache,TEXT("*.pending")),true,false);
    TestEqual(TEXT("No temporary worker file remains"),Pending.Num(),0);
    auto Invalid=Invocation; Invalid.Source.Sha256=TEXT("../invalid");
    TestFalse(TEXT("Path component cannot replace the digest identity"),FOGIntelligenceService::MaterializeSources(Invalid,A,Error));
    B->Cancel();
    TestFalse(TEXT("Cancellation rejects even a cache hit"),FOGIntelligenceService::MaterializeSources(Invocation,B,Error));
    return true;
}

#endif
