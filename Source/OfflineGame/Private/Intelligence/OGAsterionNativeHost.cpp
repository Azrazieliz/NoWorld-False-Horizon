#include "Intelligence/OGAsterionNativeHost.h"
#include "Content/OGDefinitionLibrary.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "Dom/JsonObject.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Containers/StringConv.h"
#include "asterion.h"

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
    bool Load(int64 MemoryBytes,FString& Error)
    {
        FScopeLock Guard(&Mutex);
        if (bReady)
        {
            if (MemoryBytes!=static_cast<int64>(ProcessGrant))
            { Error=TEXT("An active Asterion process cannot change its admitted memory grant."); return false; }
            return true;
        }
        if (bAttempted) { Error=Failure; return false; }
        bAttempted=true;
#if OG_ASTERION_BUNDLED
#if PLATFORM_ANDROID
        // This library is part of the signed APK, selected and hashed by the
        // NoWorld build receipt. An optional content package cannot replace it.
        Module=FPlatformProcess::GetDllHandle(TEXT("libasterion_store.so"));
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
#define OG_AST_BIND(Name,Field) Field=reinterpret_cast<decltype(Field)>(FPlatformProcess::GetDllExport(Module,TEXT(#Name)))
            OG_AST_BIND(ast_abi_version,Version); OG_AST_BIND(ast_configure_process_memory,Configure);
            OG_AST_BIND(ast_process_memory_usage,Memory); OG_AST_BIND(ast_open,Open);
            OG_AST_BIND(ast_request,Request); OG_AST_BIND(ast_cancel,Cancel);
            OG_AST_BIND(ast_close,Close); OG_AST_BIND(ast_free,Free);
#undef OG_AST_BIND
            if (!Version || !Configure || !Memory || !Open || !Request || !Cancel || !Close || !Free || Version()!=1)
                Failure=TEXT("The bundled Asterion runtime does not expose the pinned WP09 ABI.");
            else if (MemoryBytes<=0 || Configure(static_cast<uint64>(MemoryBytes))!=0)
                Failure=TEXT("Asterion process memory admission failed before initialization.");
            else { ProcessGrant=static_cast<uint64>(MemoryBytes); bReady=true; }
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
    if (Buffer.status!=0) { Error=TEXT("Asterion native operation failed: ")+Text; return false; }
    return Parse(Text,Out,Error);
}
bool VerifySource(const FOGAsterionPinnedSource& Source,FString& Error)
{
    if (Source.Path.IsEmpty() || FPaths::IsRelative(Source.Path) || Source.Namespace.IsEmpty() ||
        !Digest(Source.Revision) || !Digest(Source.Sha256))
    { Error=TEXT("An Asterion source requires its exact namespace, revision and admitted physical bytes."); return false; }
    FString Actual;
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Source.Path,Actual,Error)) return false;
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
    const uint64 Current=Handle.Load();
    if (Current && Library().Cancel) Library().Cancel(Current);
}

namespace
{
FOGAsterionInvocationResult Execute(const FOGAsterionInvocation& Invocation,const FString* Query,
    const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation,
    TAtomic<uint64>& LiveHandle)
{
    FOGAsterionInvocationResult Result;
    if (Cancellation->IsCancelled()) { Result.bCancelled=true; return Result; }
    auto& Native=Library();
    if (!Invocation.Grant.Validate(Result.Error) || !Native.Load(Invocation.ProcessMemoryBytes,Result.Error) ||
        !VerifySource(Invocation.Source,Result.Error)) return Result;
    TSharedPtr<FJsonObject> Keys,Input;
    if (!Parse(Invocation.TrustedKeysJson,Keys,Result.Error) || !Parse(Invocation.InputsJson,Input,Result.Error)) return Result;
    auto Options=MakeShared<FJsonObject>(); Options->SetStringField(TEXT("path"),Invocation.Source.Path);
    Options->SetStringField(TEXT("revision"),Invocation.Source.Revision);
    Options->SetStringField(TEXT("preservedBaselineSha256"),Invocation.Source.Sha256);
    Options->SetObjectField(TEXT("trustedKeys"),Keys); Options->SetBoolField(TEXT("compute"),true);
    Options->SetBoolField(TEXT("edit"),false); Options->SetBoolField(TEXT("construct"),false);
    Options->SetBoolField(TEXT("inspectUntrusted"),false); Options->SetBoolField(TEXT("presentation"),false);
    Options->SetStringField(TEXT("caller"),TEXT("noworld:local-intelligence"));
    Options->SetObjectField(TEXT("budget"),Invocation.Grant.ToJson());
    TArray<TSharedPtr<FJsonValue>> Dependencies;
    for (const auto& Source:Invocation.Dependencies)
    {
        if (!VerifySource(Source,Result.Error)) return Result;
        auto D=MakeShared<FJsonObject>(); D->SetStringField(TEXT("path"),Source.Path);
        D->SetStringField(TEXT("revision"),Source.Revision); Dependencies.Add(MakeShared<FJsonValueObject>(D));
    }
    Options->SetArrayField(TEXT("dependencies"),Dependencies);
    const FTCHARToUTF8 OpenBytes(*Json(Options)); TSharedPtr<FJsonObject> Opened;
    if (!Consume(Native.Open(reinterpret_cast<const uint8*>(OpenBytes.Get()),OpenBytes.Length()),Invocation.Grant.OutputBytes,Opened,Result.Error)) return Result;
    double HandleNumber=0;
    if (!Opened->TryGetNumberField(TEXT("handle"),HandleNumber) || HandleNumber<1 || HandleNumber>ExactJsonMaximum || FMath::FloorToDouble(HandleNumber)!=HandleNumber)
    { Result.Error=TEXT("Asterion returned an invalid native session handle."); return Result; }
    const uint64 Handle=static_cast<uint64>(HandleNumber); LiveHandle.Store(Handle);
    ON_SCOPE_EXIT { LiveHandle.Store(0); Native.Close(Handle); };
    if (Cancellation->IsCancelled()) { Native.Cancel(Handle); Result.bCancelled=true; return Result; }
    auto Call=[&](const TSharedPtr<FJsonObject>& Request,TSharedPtr<FJsonObject>& Reply)
    {
        if (Cancellation->IsCancelled()) { Native.Cancel(Handle); Result.bCancelled=true; return false; }
        const FTCHARToUTF8 Bytes(*Json(Request));
        const bool Ok=Consume(Native.Request(Handle,reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()),Invocation.Grant.OutputBytes,Reply,Result.Error);
        if (Cancellation->IsCancelled()) { Result.bCancelled=true; return false; }
        return Ok;
    };
    auto Capability=MakeShared<FJsonObject>(); Capability->SetStringField(TEXT("method"),TEXT("capabilities"));
    TSharedPtr<FJsonObject> Report;
    if (!Call(Capability,Report)) return Result;
    FString Protocol,Namespace,Revision,Authority; bool Compute=false,Edit=true;
    if (!Report->TryGetStringField(TEXT("protocol"),Protocol) || Protocol!=TEXT("asterion.native/1") ||
        !Report->TryGetStringField(TEXT("namespace"),Namespace) || Namespace!=Invocation.Source.Namespace ||
        !Report->TryGetStringField(TEXT("revision"),Revision) || Revision!=Invocation.Source.Revision ||
        !Report->TryGetStringField(TEXT("authority"),Authority) || Authority!=TEXT("Authorized") ||
        !Report->TryGetBoolField(TEXT("compute"),Compute) || !Compute ||
        !Report->TryGetBoolField(TEXT("edit"),Edit) || Edit)
    { Result.Error=TEXT("Asterion did not admit the exact trusted read-only computational source."); return Result; }
    Result.CapabilitiesJson=Json(Report);
    auto Request=MakeShared<FJsonObject>();
    if (Query)
    {
        if (!Parse(*Query,Request,Result.Error)) return Result;
        FString Operation; Request->TryGetStringField(TEXT("operation"),Operation);
        if (Operation!=TEXT("get") && Operation!=TEXT("scan") && Operation!=TEXT("traverse"))
        { Result.Error=TEXT("The game host admits only read-only indexed knowledge queries."); return Result; }
        Request->SetStringField(TEXT("method"),TEXT("nativeQuery"));
    }
    else
    {
        if (Invocation.Operation.IsEmpty()) { Result.Error=TEXT("The installed intelligence has no exported operator."); return Result; }
        Request->SetStringField(TEXT("method"),TEXT("nativeInvoke")); Request->SetStringField(TEXT("operation"),Invocation.Operation);
        Request->SetObjectField(TEXT("inputs"),Input);
        Request->SetStringField(TEXT("seed"),Invocation.Seed);
    }
    Request->SetStringField(TEXT("namespace"),Invocation.Source.Namespace); Request->SetStringField(TEXT("revision"),Invocation.Source.Revision);
    Request->SetObjectField(TEXT("budget"),Invocation.Grant.ToJson());
    TSharedPtr<FJsonObject> Reply;
    if (!Call(Request,Reply)) return Result;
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
    Result.ReplyJson=Json(Reply); Result.bSucceeded=true; return Result;
}
}
FOGAsterionInvocationResult FOGAsterionNativeHost::Invoke(const FOGAsterionInvocation& Invocation,
    const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation)
{ return Execute(Invocation,nullptr,Cancellation,Cancellation->Handle); }
FOGAsterionInvocationResult FOGAsterionNativeHost::Query(const FOGAsterionInvocation& Invocation,const FString& QueryJson,
    const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation)
{ return Execute(Invocation,&QueryJson,Cancellation,Cancellation->Handle); }
bool FOGAsterionNativeHost::ReadProcessMemory(uint64& Maximum,uint64& Live,uint64& Peak)
{
    Maximum=Live=Peak=0; auto& Native=Library(); FScopeLock Guard(&Native.Mutex);
    uint64 Values[3]={}; if (!Native.bReady || Native.Memory(Values,3)!=0) return false;
    Maximum=Values[0]; Live=Values[1]; Peak=Values[2]; return true;
}
