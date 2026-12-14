#include "Intelligence/OGAsterionNativeHost.h"
#include "Content/OGDefinitionLibrary.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "Dom/JsonObject.h"
#include "HAL/PlatformProcess.h"
#include "HAL/FileManager.h"
#include "IPlatformCrypto.h"
#include "PlatformCryptoTypes.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Containers/StringConv.h"
#include "asterion.h"
#if PLATFORM_ANDROID
#include "Android/AndroidApplication.h"
#include "Android/AndroidJNI.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdlib>
#endif

#ifndef OG_ASTERION_BUNDLED
#define OG_ASTERION_BUNDLED 0
#endif

namespace
{
constexpr int64 ExactJsonMaximum=9007199254740991LL;
FString Json(const TSharedPtr<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Parse(const FString& Text,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) || !Out)
    { if (Error.IsEmpty()) Error=TEXT("Asterion returned an invalid object."); return false; }
    return true;
}
bool Digest(const FString& Text)
{
    if (Text.Len()!=64) return false;
    for (const TCHAR C:Text) if (!((C>='0'&&C<='9')||(C>='a'&&C<='f'))) return false;
    return true;
}
struct FNativeLibrary
{
    FCriticalSection Mutex;
    void* Module=nullptr;
    decltype(&ast_abi_version) Version=nullptr;
    decltype(&ast_configure_process_memory) Configure=nullptr;
    decltype(&ast_process_memory_usage) Memory=nullptr;
    decltype(&ast_open) Open=nullptr;
    decltype(&ast_request) Request=nullptr;
    decltype(&ast_cancel) Cancel=nullptr;
    decltype(&ast_close) Close=nullptr;
    decltype(&ast_free) Free=nullptr;
    bool bReady=false,bAttempted=false;
    uint64 ProcessGrant=0;
    FString Failure;
    bool Load(int64 MemoryBytes,const FOGAsterionCancellation& Cancellation,FString& Error,bool& Deferred)
    {
        Deferred=false;
        // Invalid caller input must not consume the one process-wide initialization attempt.
        if (MemoryBytes<=0) { Error=TEXT("Asterion requires a positive process memory grant."); return false; }
        FScopeLock Guard(&Mutex);
        if (bReady)
        {
            if (MemoryBytes!=static_cast<int64>(ProcessGrant))
            { Error=TEXT("An active Asterion process cannot change its admitted memory grant."); return false; }
            return true;
        }
        if (bAttempted) { Error=Failure; return false; }
#if OG_ASTERION_BUNDLED && PLATFORM_ANDROID
        // Android can replace its activity while a source is being copied.
        // Retain a JNI local only on this worker. Absence of an activity is
        // not an ABI failure and cannot consume the one process grant.
        JNIEnv* Env=FAndroidApplication::GetJavaEnv();
        const jobject Activity=Env && FJavaWrapper::GameActivityThis?
            Env->NewLocalRef(FJavaWrapper::GameActivityThis):nullptr;
        if (!Env || !Activity)
        {
            if (Env && Env->ExceptionCheck()) Env->ExceptionClear();
            Deferred=true; Error=TEXT("Android activity is unavailable during source admission."); return false;
        }
        ON_SCOPE_EXIT { Env->DeleteLocalRef(Activity); };
        const jmethodID Locate=FJavaWrapper::FindMethod(Env,FJavaWrapper::GameActivityClassID,
            "AndroidThunkJava_OGVerifiedAsterionStore","(Ljava/lang/String;)Ljava/lang/String;",false);
        const jmethodID Initialize=FJavaWrapper::FindMethod(Env,FJavaWrapper::GameActivityClassID,
            "AndroidThunkJava_OGInitializeAsterionAcceleration","()Z",false);
        if (!Locate || !Initialize)
        {
            if (Env->ExceptionCheck()) Env->ExceptionClear();
            bAttempted=true; Failure=TEXT("The WP09 Android package bridge is incomplete."); Error=Failure; return false;
        }
        const jstring Inventory=Env->NewStringUTF(OG_ASTERION_ANDROID_INVENTORY);
        if (!Inventory)
        {
            if (Env->ExceptionCheck()) Env->ExceptionClear();
            Deferred=true; Error=TEXT("Cannot reserve Android package verification memory."); return false;
        }
        ON_SCOPE_EXIT { Env->DeleteLocalRef(Inventory); };
        const auto Store=static_cast<jstring>(Env->CallObjectMethod(Activity,Locate,Inventory));
        if (Env->ExceptionCheck() || !Store)
        {
            if (Env->ExceptionCheck()) Env->ExceptionClear();
            Deferred=true; Error=TEXT("Android package verification was interrupted."); return false;
        }
        ON_SCOPE_EXIT { Env->DeleteLocalRef(Store); };
        const char* Utf8=Env->GetStringUTFChars(Store,nullptr);
        if (!Utf8)
        {
            if (Env->ExceptionCheck()) Env->ExceptionClear();
            Deferred=true; Error=TEXT("Cannot reserve the admitted Android package path."); return false;
        }
        const FString Path=UTF8_TO_TCHAR(Utf8);
        Env->ReleaseStringUTFChars(Store,Utf8);
        if (!Path.StartsWith(TEXT("/")) || !Path.EndsWith(TEXT("/libasterion_store.so"),ESearchCase::CaseSensitive))
        {
            bAttempted=true; Failure=TEXT("Installed WP09 library or DSP data differs from the admitted package.");
            Error=Failure; return false;
        }
#endif
        if (Cancellation.IsCancelled()) return false;
        bAttempted=true;
#if OG_ASTERION_BUNDLED
#if PLATFORM_ANDROID
        Module=FPlatformProcess::GetDllHandle(*Path);
#elif PLATFORM_WINDOWS
        const FString Path=FPaths::Combine(FPlatformProcess::BaseDir(),TEXT("asterion_store.dll"));
        FString Hash;
        if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Path,Hash,Failure) || Hash!=TEXT(OG_ASTERION_BINARY_SHA256))
        { if (Failure.IsEmpty()) Failure=TEXT("The bundled Asterion runtime differs from its build receipt."); Error=Failure; return false; }
        Module=FPlatformProcess::GetDllHandle(*Path);
#elif PLATFORM_LINUX
        const FString Path=FPaths::Combine(FPlatformProcess::BaseDir(),TEXT("libasterion_store.so"));
        FString Hash;
        if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Path,Hash,Failure) || Hash!=TEXT(OG_ASTERION_BINARY_SHA256))
        { if (Failure.IsEmpty()) Failure=TEXT("The bundled Asterion runtime differs from its build receipt."); Error=Failure; return false; }
        Module=FPlatformProcess::GetDllHandle(*Path);
#endif
        if (!Module) Failure=TEXT("The bundled Asterion native runtime could not be loaded.");
        if (Module)
        {
            const auto Bind=[&](const TCHAR* Name)->void*
            {
                void* Symbol=FPlatformProcess::GetDllExport(Module,Name);
#if PLATFORM_ANDROID
                Dl_info Info{};
                if (!Symbol || !dladdr(Symbol,&Info) || !Info.dli_fname ||
                    !Path.Equals(UTF8_TO_TCHAR(Info.dli_fname),ESearchCase::CaseSensitive)) return nullptr;
#endif
                return Symbol;
            };
#define OG_AST_BIND(Name,Field) Field=reinterpret_cast<decltype(Field)>(Bind(TEXT(#Name)))
            OG_AST_BIND(ast_abi_version,Version); OG_AST_BIND(ast_configure_process_memory,Configure);
            OG_AST_BIND(ast_process_memory_usage,Memory); OG_AST_BIND(ast_open,Open);
            OG_AST_BIND(ast_request,Request); OG_AST_BIND(ast_cancel,Cancel);
            OG_AST_BIND(ast_close,Close); OG_AST_BIND(ast_free,Free);
#undef OG_AST_BIND
            if (!Version || !Configure || !Memory || !Open || !Request || !Cancel || !Close || !Free || Version()!=1)
                Failure=TEXT("The bundled Asterion runtime does not expose the pinned WP09 ABI.");
            else if (Configure(static_cast<uint64>(MemoryBytes))!=0)
                Failure=TEXT("Asterion process memory admission failed before initialization.");
            else
            {
#if PLATFORM_ANDROID
                // The pinned host verifies and materializes DSP assets inside
                // app-private storage. No content source selects native paths.
                if (Env->CallBooleanMethod(Activity,Initialize)!=JNI_TRUE || Env->ExceptionCheck())
                {
                    if (Env && Env->ExceptionCheck()) Env->ExceptionClear();
                    Failure=TEXT("The admitted WP09 Android acceleration runtime could not initialize.");
                }
                else
#endif
                { ProcessGrant=static_cast<uint64>(MemoryBytes); bReady=true; }
            }
        }
#else
        Failure=TEXT("This application build has no qualified Asterion native binary; installed deterministic gameplay remains available.");
#endif
        // Once symbols escape to a worker the process keeps this module resident.
        // A failed initialization is isolated rather than retried with another ABI.
        if (!bReady) Error=Failure;
        return bReady;
    }
};
FNativeLibrary& Library() { static FNativeLibrary Native; return Native; }
bool Consume(AstBuffer Buffer,int64 Maximum,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    auto& Native=Library();
    ON_SCOPE_EXIT { if (Buffer.data) Native.Free(Buffer.data,Buffer.len); };
    if (!Buffer.data || Buffer.len==0 || Buffer.len>static_cast<size_t>(Maximum) || Buffer.len>MAX_int32)
    { Error=TEXT("Asterion returned an empty or out-of-grant response."); return false; }
    FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Buffer.data),static_cast<int32>(Buffer.len));
    const FString Text(Converted.Length(),Converted.Get());
    const FTCHARToUTF8 Exact(*Text);
    if (static_cast<size_t>(Exact.Length())!=Buffer.len || FMemory::Memcmp(Exact.Get(),Buffer.data,Buffer.len)!=0)
    { Error=TEXT("The native result is not an exact UTF-8 document."); return false; }
    if (Buffer.status!=0) { Error=TEXT("Asterion native operation failed: ")+Text; return false; }
    return Parse(Text,Out,Error);
}
struct FAdmittedPhysicalSource
{
    FString Path;
#if PLATFORM_ANDROID
    struct stat Stamp{};
    bool Matches(const struct stat& Observed) const
    {
        return S_ISREG(Observed.st_mode) && Stamp.st_dev==Observed.st_dev && Stamp.st_ino==Observed.st_ino &&
            Stamp.st_size==Observed.st_size && Stamp.st_mtim.tv_sec==Observed.st_mtim.tv_sec &&
            Stamp.st_mtim.tv_nsec==Observed.st_mtim.tv_nsec && Stamp.st_ctim.tv_sec==Observed.st_ctim.tv_sec &&
            Stamp.st_ctim.tv_nsec==Observed.st_ctim.tv_nsec;
    }
#endif
    bool IsCurrent() const
    {
#if PLATFORM_ANDROID
        struct stat Observed{};
        return ::lstat(TCHAR_TO_UTF8(*Path),&Observed)==0 && Matches(Observed);
#else
        return true;
#endif
    }
};

bool VerifySource(const FOGAsterionPinnedSource& Source,const FOGAsterionCancellation& Cancellation,
    FAdmittedPhysicalSource& Physical,FString& Error)
{
    if (Source.Path.IsEmpty() || FPaths::IsRelative(Source.Path) || Source.Namespace.IsEmpty() ||
        !Digest(Source.Revision) || !Digest(Source.Sha256))
    { Error=TEXT("An Asterion source requires its exact namespace, revision and admitted physical bytes."); return false; }
    FString Actual;
#if PLATFORM_ANDROID
    // Rust opens ordinary OS paths. A UE mount path and its Android file
    // mapping are not interchangeable. Admit only the exact physical bytes
    // in the application's digest-keyed, materialized source cache.
    const FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir());
    const FString Relative=FPaths::Combine(TEXT("IntelligenceSources"),Source.Sha256,TEXT("source.asterion"));
    if (!Source.Path.Equals(FPaths::Combine(Root,Relative),ESearchCase::CaseSensitive))
    { Error=TEXT("Android intelligence requires the admitted local source cache."); return false; }
    auto& Files=IFileManager::Get();
    const FString Saved=Files.ConvertToAbsolutePathForExternalAppForWrite(*Root);
    const FString Candidate=Files.ConvertToAbsolutePathForExternalAppForRead(*Source.Path);
    char Directory[PATH_MAX],Resolved[PATH_MAX];
    if (Saved.IsEmpty() || Candidate.IsEmpty() || !::realpath(TCHAR_TO_UTF8(*Saved),Directory) ||
        !::realpath(TCHAR_TO_UTF8(*Candidate),Resolved) ||
        !FPaths::Combine(UTF8_TO_TCHAR(Directory),Relative).Equals(UTF8_TO_TCHAR(Resolved),ESearchCase::CaseSensitive))
    { Error=TEXT("The native intelligence input does not resolve to its exact physical cache entry."); return false; }
    Physical.Path=UTF8_TO_TCHAR(Resolved);
    const int File=::open(Resolved,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if (File<0) { Error=TEXT("Cannot open the admitted physical native source."); return false; }
    ON_SCOPE_EXIT { ::close(File); };
    auto Crypto=IPlatformCrypto::Get().CreateContext();
    if (!Crypto || ::fstat(File,&Physical.Stamp)!=0 || !S_ISREG(Physical.Stamp.st_mode) || Physical.Stamp.st_size<=0)
    { Error=TEXT("Cannot establish a stable physical source identity."); return false; }
    auto Hasher=Crypto->CreateSHA256Hasher();
    if (Hasher.Init()!=EPlatformCryptoResult::Success)
    { Error=TEXT("Cannot initialize the native source digest."); return false; }
    TArray<uint8> Chunk;
    Chunk.SetNumUninitialized(64*1024);
    int64 Remaining=Physical.Stamp.st_size;
    while (Remaining>0)
    {
        if (Cancellation.IsCancelled()) return false;
        const auto Count=::read(File,Chunk.GetData(),static_cast<size_t>(FMath::Min<int64>(Remaining,Chunk.Num())));
        if (Count<=0 || Hasher.Update(MakeArrayView<const uint8>(Chunk.GetData(),static_cast<int32>(Count)))!=EPlatformCryptoResult::Success)
        { Error=TEXT("The physical source could not be verified completely."); return false; }
        Remaining-=Count;
    }
    uint8 Hash[32];
    if (Hasher.Finalize(MakeArrayView(Hash))!=EPlatformCryptoResult::Success || !Physical.IsCurrent())
    { Error=TEXT("The retained source changed during physical verification."); return false; }
    Actual=BytesToHex(Hash,UE_ARRAY_COUNT(Hash)).ToLower();
#else
    Physical.Path=Source.Path;
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256Cancellable(Source.Path,Actual,Error,
        [&]{ return Cancellation.IsCancelled(); })) return false;
#endif
    if (Actual!=Source.Sha256) { Error=TEXT("A retained Asterion source changed before execution."); return false; }
    return true;
}
}

bool FOGAsterionExecutionGrant::Validate(FString& Error) const
{
    if (Work<=0 || Work>ExactJsonMaximum || ReadBytes<=0 || ReadBytes>ExactJsonMaximum ||
        OutputBytes<=0 || OutputBytes>MAX_int32 || MemoryBytes<65536 || MemoryBytes>ExactJsonMaximum ||
        Depth<=0 || Depth>128 || Branches<=0 || Branches>ExactJsonMaximum)
    { Error=TEXT("Asterion requires positive exact native execution grants."); return false; }
    return true;
}
TSharedPtr<FJsonObject> FOGAsterionExecutionGrant::ToJson() const
{
    auto O=MakeShared<FJsonObject>(); O->SetNumberField(TEXT("work"),Work);
    O->SetNumberField(TEXT("read_bytes"),ReadBytes); O->SetNumberField(TEXT("output_bytes"),OutputBytes);
    O->SetNumberField(TEXT("memory_bytes"),MemoryBytes); O->SetNumberField(TEXT("depth"),Depth);
    O->SetNumberField(TEXT("branches"),Branches); return O;
}
const TCHAR* FOGAsterionNativeHost::SourceRevision() { return TEXT("0fdb60ae13975f1c1f4b2d9d5e711a82123082fe"); }
const TCHAR* FOGAsterionNativeHost::SourceTree() { return TEXT("90f6bac78deae1861d5e96d285b9cf596e1a073e"); }
bool FOGAsterionNativeHost::IsBundled() { return OG_ASTERION_BUNDLED!=0; }
void FOGAsterionCancellation::Cancel()
{
    bCancelled=true;
    // Taking a copy of the handle is not sufficient: ast_close could retire
    // it and a different worker could acquire that value before ast_cancel.
    FScopeLock Guard(&HandleGuard);
    if (Handle && !bCancelSent && Library().Cancel)
    { bCancelSent=true; Library().Cancel(Handle); }
}

namespace
{
bool KnowledgeRequest(const FOGAsterionInvocation& Invocation,const FString& Text,const FOGAsterionExecutionGrant& Grant,
    TSharedPtr<FJsonObject>& Request,FString& Namespace,FString& Revision,FString& Error)
{
    if (!Parse(Text,Request,Error)) return false;
    const TSet<FString> Allowed={TEXT("operation"),TEXT("kind"),TEXT("id"),TEXT("pointer"),TEXT("filter"),
        TEXT("limit"),TEXT("cursor"),TEXT("depth"),TEXT("role"),TEXT("namespace"),TEXT("revision")};
    for (const auto& Pair:Request->Values) if (!Allowed.Contains(Pair.Key))
    { Error=TEXT("The game host admits only the pinned SDK's indexed query fields."); return false; }
    FString Operation;
    if (!Request->TryGetStringField(TEXT("operation"),Operation) ||
        (Operation!=TEXT("get") && Operation!=TEXT("scan") && Operation!=TEXT("traverse")))
    { Error=TEXT("The game host admits only read-only indexed knowledge queries."); return false; }
    Namespace=Invocation.Source.Namespace; Revision=Invocation.Source.Revision;
    FString RequestedNamespace,RequestedRevision;
    if (Request->TryGetStringField(TEXT("namespace"),RequestedNamespace) && RequestedNamespace!=Namespace)
    {
        if (!Request->TryGetStringField(TEXT("revision"),RequestedRevision))
        { Error=TEXT("A foreign knowledge query requires its exact retained revision."); return false; }
        const auto* Source=Invocation.Dependencies.FindByPredicate([&](const auto& S)
            {return S.Namespace==RequestedNamespace && S.Revision==RequestedRevision;});
        if (!Source) { Error=TEXT("A knowledge query cannot read an unretained namespace or revision."); return false; }
        Namespace=Source->Namespace; Revision=Source->Revision;
    }
    else if (Request->TryGetStringField(TEXT("revision"),RequestedRevision) && RequestedRevision!=Revision)
    { Error=TEXT("The query revision differs from the admitted operational source."); return false; }
    Request->SetStringField(TEXT("method"),TEXT("nativeQuery"));
    Request->SetStringField(TEXT("namespace"),Namespace); Request->SetStringField(TEXT("revision"),Revision);
    Request->SetObjectField(TEXT("budget"),Grant.ToJson()); return true;
}
bool KnowledgeReply(const TSharedPtr<FJsonObject>& Reply,const FString& Namespace,const FString& Revision,FString& Error)
{
    FString ActualRevision,ActualNamespace; bool Complete=false;
    if (!Reply->TryGetStringField(TEXT("revision"),ActualRevision) || ActualRevision!=Revision ||
        (Reply->TryGetStringField(TEXT("namespace"),ActualNamespace) && ActualNamespace!=Namespace) ||
        !Reply->TryGetBoolField(TEXT("complete"),Complete) || !Reply->HasTypedField<EJson::Array>(TEXT("records")))
    { Error=TEXT("Operational knowledge did not return the exact pinned query revision and completeness contract."); return false; }
    // The pinned SDK omits namespace on an early traversal-limit response.
    // Its exact revision and the source-bound session still identify the read.
    return true;
}
FOGAsterionInvocationResult Execute(const FOGAsterionInvocation& Invocation,const FString* Query,
    const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation,
    FCriticalSection& HandleGuard,uint64& LiveHandle,TAtomic<bool>& Executing,bool bCanonicalCharacter=false)
{
    FOGAsterionInvocationResult Result;
    if (Cancellation->IsCancelled()) { Result.bCancelled=true; return Result; }
    // A token owns one live native session. A second worker may not overwrite
    // the first worker's handle or release its cancellation ownership.
    if (Executing.Exchange(true))
    { Result.Error=TEXT("Asterion cancellation ownership is already in use."); return Result; }
    ON_SCOPE_EXIT { Executing.Store(false); };
    if (Invocation.ProcessMemoryBytes<=0)
    { Result.Error=TEXT("Asterion requires a positive process memory grant."); return Result; }
    TArray<FAdmittedPhysicalSource> Sources;
    if (!Invocation.Grant.Validate(Result.Error) ||
        !VerifySource(Invocation.Source,*Cancellation,Sources.AddDefaulted_GetRef(),Result.Error))
    { Result.bCancelled=Cancellation->IsCancelled(); return Result; }
    FOGAsterionExecutionGrant PhaseGrant=Invocation.Grant; int64 Phases=1;
    if (!Invocation.RequiredAncestorRevision.IsEmpty())
    {
        if (!Digest(Invocation.RequiredAncestorRevision) || Invocation.MaximumHistoryRevisions<=0 || Invocation.MaximumHistoryRevisions>100000)
        { Result.Error=TEXT("Native source continuity requires an exact ancestor and a supported bounded history grant."); return Result; }
        ++Phases;
    }
    if (!Query) for (const auto& Knowledge:Invocation.KnowledgeQueries)
    {
        if (Knowledge.Key.IsEmpty() || Knowledge.MaximumPages<=0)
        { Result.Error=TEXT("Operational knowledge requires named queries and positive work continuations."); return Result; }
        Phases+=Knowledge.MaximumPages;
    }
    PhaseGrant.Work/=Phases; PhaseGrant.ReadBytes/=Phases; PhaseGrant.OutputBytes/=Phases; PhaseGrant.Branches/=Phases;
    if (!PhaseGrant.Validate(Result.Error)) return Result;
    if (Invocation.InputsJson.Len()>Invocation.Grant.MemoryBytes/(sizeof(TCHAR)*4))
    { Result.Error=TEXT("The immutable game context exceeds its admitted native memory envelope."); return Result; }
    TSharedPtr<FJsonObject> Keys,Input;
    if (!Parse(Invocation.TrustedKeysJson,Keys,Result.Error) || !Parse(Invocation.InputsJson,Input,Result.Error)) return Result;
    auto Options=MakeShared<FJsonObject>(); Options->SetStringField(TEXT("path"),Sources[0].Path);
    Options->SetStringField(TEXT("revision"),Invocation.Source.Revision);
    Options->SetStringField(TEXT("preservedBaselineSha256"),Invocation.Source.Sha256);
    Options->SetObjectField(TEXT("trustedKeys"),Keys); Options->SetBoolField(TEXT("compute"),true);
    Options->SetBoolField(TEXT("edit"),false); Options->SetBoolField(TEXT("construct"),false);
    Options->SetBoolField(TEXT("inspectUntrusted"),false); Options->SetBoolField(TEXT("presentation"),false);
    Options->SetStringField(TEXT("caller"),TEXT("noworld:local-intelligence"));
    Options->SetObjectField(TEXT("budget"),Invocation.Grant.ToJson());
    TArray<TSharedPtr<FJsonValue>> Dependencies;
    TSet<FString> Pins;
    Pins.Add(Invocation.Source.Namespace+TEXT("@")+Invocation.Source.Revision);
    for (const auto& Source:Invocation.Dependencies)
    {
        const FString Identity=Source.Namespace+TEXT("@")+Source.Revision;
        if (Pins.Contains(Identity)) { Result.Error=TEXT("Repeated native dependency revision."); return Result; }
        Pins.Add(Identity);
        if (!VerifySource(Source,*Cancellation,Sources.AddDefaulted_GetRef(),Result.Error))
        { Result.bCancelled=Cancellation->IsCancelled(); return Result; }
        auto D=MakeShared<FJsonObject>(); D->SetStringField(TEXT("path"),Sources.Last().Path);
        D->SetStringField(TEXT("revision"),Source.Revision); Dependencies.Add(MakeShared<FJsonValueObject>(D));
    }
    Options->SetArrayField(TEXT("dependencies"),Dependencies);
    const FTCHARToUTF8 OpenBytes(*Json(Options)); TSharedPtr<FJsonObject> Opened;
    // The pinned ABI admits exactly one trusted process configuration. Validate
    // the source, dependencies, grants and JSON before attempting to configure it.
    if (Cancellation->IsCancelled()) { Result.bCancelled=true; return Result; }
    auto& Native=Library();
    if (!Native.Load(Invocation.ProcessMemoryBytes,*Cancellation,Result.Error,Result.bHostDeferred))
    { Result.bCancelled=Cancellation->IsCancelled() || Result.bHostDeferred; return Result; }
    if (Cancellation->IsCancelled()) { Result.bCancelled=true; return Result; }
    if (Sources.ContainsByPredicate([](const auto& Pin){ return !Pin.IsCurrent(); }))
    { Result.Error=TEXT("A native input changed before the session opened."); return Result; }
    // ast_open's successful handle envelope is host ABI ownership, not a
    // mechanism's output. Decode it even when the authored operation grant is
    // smaller, so every successful open can immediately acquire its close guard.
    if (!Consume(Native.Open(reinterpret_cast<const uint8*>(OpenBytes.Get()),OpenBytes.Length()),4096,Opened,Result.Error)) return Result;
    double HandleNumber=0;
    if (!Opened->TryGetNumberField(TEXT("handle"),HandleNumber) || HandleNumber<1 || HandleNumber>ExactJsonMaximum || FMath::FloorToDouble(HandleNumber)!=HandleNumber)
    { Result.Error=TEXT("Asterion returned an invalid native session handle."); return Result; }
    const uint64 Handle=static_cast<uint64>(HandleNumber);
    { FScopeLock Guard(&HandleGuard); LiveHandle=Handle; }
    ON_SCOPE_EXIT
    {
        { FScopeLock Guard(&HandleGuard); LiveHandle=0; }
        Native.Close(Handle);
    };
    if (Cancellation->IsCancelled()) { Cancellation->Cancel(); Result.bCancelled=true; return Result; }
    auto Call=[&](const TSharedPtr<FJsonObject>& Request,TSharedPtr<FJsonObject>& Reply,int64 OutputLimit)
    {
        if (Cancellation->IsCancelled()) { Cancellation->Cancel(); Result.bCancelled=true; return false; }
        const FTCHARToUTF8 Bytes(*Json(Request));
        const bool Ok=Consume(Native.Request(Handle,reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()),OutputLimit,Reply,Result.Error);
        if (Cancellation->IsCancelled()) { Result.bCancelled=true; return false; }
        return Ok;
    };
    auto Capability=MakeShared<FJsonObject>(); Capability->SetStringField(TEXT("method"),TEXT("capabilities"));
    TSharedPtr<FJsonObject> Report;
    if (!Call(Capability,Report,Invocation.Grant.OutputBytes)) return Result;
    FString Protocol,Namespace,Revision,Authority,BaselineHash; bool Compute=false,Edit=true;
    if (!Report->TryGetStringField(TEXT("protocol"),Protocol) || Protocol!=TEXT("asterion.native/1") ||
        !Report->TryGetStringField(TEXT("namespace"),Namespace) || Namespace!=Invocation.Source.Namespace ||
        !Report->TryGetStringField(TEXT("revision"),Revision) || Revision!=Invocation.Source.Revision ||
        !Report->TryGetStringField(TEXT("preservedBaselineSha256"),BaselineHash) || BaselineHash!=Invocation.Source.Sha256 ||
        !Report->TryGetStringField(TEXT("authority"),Authority) || Authority!=TEXT("Authorized") ||
        !Report->TryGetBoolField(TEXT("compute"),Compute) || !Compute ||
        !Report->TryGetBoolField(TEXT("edit"),Edit) || Edit)
    { Result.Error=TEXT("Asterion did not admit the exact trusted read-only computational source."); return Result; }
    Result.CapabilitiesJson=Json(Report);
    if (!Invocation.RequiredAncestorRevision.IsEmpty())
    {
        auto HistoryRequest=MakeShared<FJsonObject>(); HistoryRequest->SetStringField(TEXT("method"),TEXT("history"));
        HistoryRequest->SetNumberField(TEXT("limit"),Invocation.MaximumHistoryRevisions);
        HistoryRequest->SetObjectField(TEXT("budget"),PhaseGrant.ToJson());
        TSharedPtr<FJsonObject> History; const TArray<TSharedPtr<FJsonValue>>* Revisions=nullptr;
        if (!Call(HistoryRequest,History,PhaseGrant.OutputBytes)) return Result;
        if (!History->TryGetArrayField(TEXT("revisions"),Revisions) || !Revisions)
        { Result.Error=TEXT("Native history returned no revision array."); return Result; }
        bool Ancestor=false,Current=false;
        for (const auto& Value:*Revisions)
        {
            FString Revision;
            if (!Value || Value->Type!=EJson::Object || !Value->AsObject()->TryGetStringField(TEXT("revision"),Revision))
            { Result.Error=TEXT("The native source history contains no exact revision identity."); return Result; }
            Ancestor|=Revision==Invocation.RequiredAncestorRevision; Current|=Revision==Invocation.Source.Revision;
        }
        if (!Ancestor || !Current)
        { Result.Error=TEXT("The admitted native history did not prove the retained predecessor within its actual work grant."); return Result; }
        Result.SourceHistoryJson=Json(History);
    }
    if (!Query && !Invocation.KnowledgeQueries.IsEmpty())
    {
        auto Knowledge=MakeShared<FJsonObject>(); Knowledge->SetStringField(TEXT("schema"),TEXT("noworld.operational-knowledge.v1"));
        TArray<TSharedPtr<FJsonValue>> Queries; TSet<FString> Keys;
        for (const auto& Spec:Invocation.KnowledgeQueries)
        {
            if (Keys.Contains(Spec.Key)) { Result.Error=TEXT("Operational knowledge query identities must be distinct."); return Result; }
            Keys.Add(Spec.Key); TSharedPtr<FJsonObject> Request; FString QueryNamespace,QueryRevision;
            if (!KnowledgeRequest(Invocation,Spec.RequestJson,PhaseGrant,Request,QueryNamespace,QueryRevision,Result.Error)) return Result;
            const FString Operation=Request->GetStringField(TEXT("operation"));
            if (Operation!=TEXT("scan") && Spec.MaximumPages!=1)
            { Result.Error=TEXT("Only indexed scans expose resumable source-bound query cursors."); return Result; }
            auto Entry=MakeShared<FJsonObject>(); Entry->SetStringField(TEXT("key"),Spec.Key);
            Entry->SetStringField(TEXT("namespace"),QueryNamespace); Entry->SetStringField(TEXT("revision"),QueryRevision);
            Entry->SetStringField(TEXT("request_json"),Spec.RequestJson);
            TArray<TSharedPtr<FJsonValue>> Pages; bool Complete=false;
            for (int32 Page=0;Page<Spec.MaximumPages;++Page)
            {
                TSharedPtr<FJsonObject> Reply;
                if (!Call(Request,Reply,PhaseGrant.OutputBytes) || !KnowledgeReply(Reply,QueryNamespace,QueryRevision,Result.Error)) return Result;
                Pages.Add(MakeShared<FJsonValueObject>(Reply)); Reply->TryGetBoolField(TEXT("complete"),Complete);
                if (Complete || Operation!=TEXT("scan")) break;
                const TSharedPtr<FJsonObject>* Next=nullptr;
                if (!Reply->TryGetObjectField(TEXT("next"),Next)) break;
                Request->SetObjectField(TEXT("cursor"),*Next);
            }
            Entry->SetArrayField(TEXT("pages"),Pages); Entry->SetBoolField(TEXT("complete"),Complete);
            Queries.Add(MakeShared<FJsonValueObject>(Entry));
        }
        Knowledge->SetArrayField(TEXT("queries"),Queries); Result.OperationalKnowledgeJson=Json(Knowledge);
        Input->SetObjectField(TEXT("operational_knowledge"),Knowledge);
        if (static_cast<int64>(Invocation.InputsJson.Len())+Result.OperationalKnowledgeJson.Len()>Invocation.Grant.MemoryBytes/(sizeof(TCHAR)*4))
        { Result.Error=TEXT("The retrieved operational context exceeds its actual native memory grant."); return Result; }
    }
    auto Request=MakeShared<FJsonObject>();
    FString QueryNamespace,QueryRevision;
    if (Query)
    {
        if (bCanonicalCharacter)
        {
            FString Profile;
            if (!Report->TryGetStringField(TEXT("profile"),Profile) || Profile!=TEXT("K07") || Query->IsEmpty() || Query->Len()>1024)
            { Result.Error=TEXT("Shared character identity requires an existing identifier from its exact authorized K07 source."); return Result; }
            // The upstream canonical index owns CH syntax, including its
            // explicitly admitted historical exceptions. No host-side regex
            // may rename or reject an authority's genuine legacy identifier.
            Request->SetStringField(TEXT("method"),TEXT("nativeQuery"));
            Request->SetStringField(TEXT("operation"),TEXT("canonicalCatalog")); Request->SetStringField(TEXT("mode"),TEXT("get"));
            Request->SetStringField(TEXT("canonicalNamespace"),TEXT("CH")); Request->SetStringField(TEXT("canonicalId"),*Query);
            Request->SetStringField(TEXT("namespace"),Invocation.Source.Namespace); Request->SetStringField(TEXT("revision"),Invocation.Source.Revision);
            Request->SetObjectField(TEXT("budget"),PhaseGrant.ToJson());
        }
        else if (!KnowledgeRequest(Invocation,*Query,PhaseGrant,Request,QueryNamespace,QueryRevision,Result.Error)) return Result;
    }
    else
    {
        if (Invocation.Operation.IsEmpty()) { Result.Error=TEXT("The installed intelligence has no exported operator."); return Result; }
        Request->SetStringField(TEXT("method"),TEXT("nativeInvoke")); Request->SetStringField(TEXT("operation"),Invocation.Operation);
        Request->SetObjectField(TEXT("inputs"),Input);
        Request->SetStringField(TEXT("seed"),Invocation.Seed);
        Request->SetStringField(TEXT("namespace"),Invocation.Source.Namespace); Request->SetStringField(TEXT("revision"),Invocation.Source.Revision);
        Request->SetObjectField(TEXT("budget"),PhaseGrant.ToJson());
    }
    TSharedPtr<FJsonObject> Reply;
    if (!Call(Request,Reply,PhaseGrant.OutputBytes)) return Result;
    if (Query && !bCanonicalCharacter && !KnowledgeReply(Reply,QueryNamespace,QueryRevision,Result.Error)) return Result;
    if (bCanonicalCharacter)
    {
        FString SourceNamespace,SourceRevision,CanonicalAuthority; bool Complete=false,OwnerWrite=true;
        if (!Reply->TryGetStringField(TEXT("namespace"),SourceNamespace) || SourceNamespace!=Invocation.Source.Namespace ||
            !Reply->TryGetStringField(TEXT("revision"),SourceRevision) || SourceRevision!=Invocation.Source.Revision ||
            !Reply->TryGetStringField(TEXT("canonicalAuthority"),CanonicalAuthority) || CanonicalAuthority!=TEXT("pinned-signed-K07") ||
            !Reply->TryGetBoolField(TEXT("complete"),Complete) || !Complete ||
            !Reply->TryGetBoolField(TEXT("ownerWrite"),OwnerWrite) || OwnerWrite || !Reply->HasTypedField<EJson::Array>(TEXT("entries")))
        { Result.Error=TEXT("The shared identity query returned no complete read-only signed K07 identity proof."); return Result; }
    }
    if (!Query)
    {
        bool Pure=false,Acquisition=true;
        if (!Reply->TryGetBoolField(TEXT("validatedPure"),Pure) || !Pure ||
            !Reply->TryGetBoolField(TEXT("acquisitionGranted"),Acquisition) || Acquisition ||
            !Reply->TryGetStringField(TEXT("namespace"),Namespace) || Namespace!=Invocation.Source.Namespace ||
            !Reply->TryGetStringField(TEXT("revision"),Revision) || Revision!=Invocation.Source.Revision ||
            !Reply->HasTypedField<EJson::Object>(TEXT("receipt")) || !Reply->HasTypedField<EJson::Object>(TEXT("result")))
        { Result.Error=TEXT("Asterion returned no exact pure invocation receipt and structured proposal."); return Result; }
    }
    if (Cancellation->IsCancelled()) { Result.bCancelled=true; return Result; }
    if (Sources.ContainsByPredicate([](const auto& Pin){ return !Pin.IsCurrent(); }))
    { Result.Error=TEXT("A native input changed before the result could be admitted."); return Result; }
    Result.ReplyJson=Json(Reply); Result.bSucceeded=true; return Result;
}
}
FOGAsterionInvocationResult FOGAsterionNativeHost::Invoke(const FOGAsterionInvocation& Invocation,
    const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation)
{ return Execute(Invocation,nullptr,Cancellation,Cancellation->HandleGuard,Cancellation->Handle,Cancellation->bExecuting); }
FOGAsterionInvocationResult FOGAsterionNativeHost::Query(const FOGAsterionInvocation& Invocation,const FString& QueryJson,
    const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation)
{ return Execute(Invocation,&QueryJson,Cancellation,Cancellation->HandleGuard,Cancellation->Handle,Cancellation->bExecuting); }
FOGAsterionInvocationResult FOGAsterionNativeHost::ReadCanonicalCharacter(const FOGAsterionInvocation& Invocation,const FString& CanonicalId,
    const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation)
{ return Execute(Invocation,&CanonicalId,Cancellation,Cancellation->HandleGuard,Cancellation->Handle,Cancellation->bExecuting,true); }
bool FOGAsterionNativeHost::ReadProcessMemory(uint64& Maximum,uint64& Live,uint64& Peak)
{
    Maximum=Live=Peak=0; auto& Native=Library();
    // The game-thread device sampler must not wait behind native setup.
    if (!Native.Mutex.TryLock()) return false;
    ON_SCOPE_EXIT { Native.Mutex.Unlock(); };
    uint64_t Values[3]={}; if (!Native.bReady || Native.Memory(Values,3)!=0) return false;
    Maximum=Values[0]; Live=Values[1]; Peak=Values[2]; return true;
}
