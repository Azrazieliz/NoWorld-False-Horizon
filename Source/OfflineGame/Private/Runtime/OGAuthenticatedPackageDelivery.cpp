#include "Runtime/OGAuthenticatedPackageDelivery.h"
#include "Runtime/OGDeliveryApplicationReview.h"
#include "Runtime/OGSignedDeliverySet.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Async/Async.h"
#include "Content/OGDefinitionLibrary.h"
#include "Containers/StringConv.h"
#include "Dom/JsonObject.h"
#include "EncryptionContextOpenSSL.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "IPlatformCrypto.h"
#include "Misc/Base64.h"
#include "Misc/Paths.h"
#include "PlatformCryptoTypes.h"
#include "Serialization/Archive.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if PLATFORM_ANDROID
#include "Android/AndroidApplication.h"
#include "Android/AndroidJNI.h"
#endif

#ifndef OG_CONTENT_DELIVERY_TRUST_KEYS
#define OG_CONTENT_DELIVERY_TRUST_KEYS ""
#endif

namespace
{
constexpr int32 MaxPayloadBytes=8*1024*1024;

bool ReadDeliveryObject(const FString& Json,TSharedPtr<FJsonObject>& Object,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Object) || !Object.IsValid())
    {
        Error=TEXT("Invalid content delivery JSON.");
        return false;
    }
    return true;
}

bool StrictString(const TSharedPtr<FJsonObject>& Object,const TCHAR* Field,FString& Value)
{
    return Object->HasTypedField<EJson::String>(Field) && Object->TryGetStringField(Field,Value);
}

bool StrictInteger(const TSharedPtr<FJsonObject>& Object,const TCHAR* Field,int32 Min,int32 Max,int32& Value)
{
    double Number=0;
    if (!Object->HasTypedField<EJson::Number>(Field) || !Object->TryGetNumberField(Field,Number) ||
        !FMath::IsFinite(Number) || Number<Min || Number>Max || Number!=static_cast<double>(static_cast<int32>(Number)))
        return false;
    Value=static_cast<int32>(Number);
    return true;
}

int32 HexNibble(TCHAR Ch)
{
    return Ch>=TEXT('0') && Ch<=TEXT('9')?Ch-TEXT('0'):
        Ch>=TEXT('a') && Ch<=TEXT('f')?Ch-TEXT('a')+10:-1;
}

bool DecodeHex32(const FString& Hex,TArray<uint8>& Bytes)
{
    Bytes.Reset();
    if (Hex.Len()!=64) return false;
    for (int32 Index=0;Index<64;Index+=2)
    {
        const int32 High=HexNibble(Hex[Index]),Low=HexNibble(Hex[Index+1]);
        if (High<0 || Low<0) { Bytes.Reset(); return false; }
        Bytes.Add(static_cast<uint8>(High*16+Low));
    }
    return true;
}

bool CanonicalBase64(const FString& Value,int32 Max,TArray<uint8>& Bytes)
{
    return !Value.IsEmpty() && Value.Len()<=4*((Max+2)/3) &&
        FBase64::Decode(Value,Bytes) && Bytes.Num()<=Max && FBase64::Encode(Bytes).Equals(Value,ESearchCase::CaseSensitive);
}

TArray<FString> ConfiguredKeys()
{
    TArray<FString> Keys;
    FString(TEXT(OG_CONTENT_DELIVERY_TRUST_KEYS)).ParseIntoArray(Keys,TEXT(","),true);
    return Keys;
}

// The Android Java layer reads the actual base APK, not a supplied filename.
// Split packages have no single-APK identity and are deliberately refused.
bool InstalledApkSha256(FString& Digest,FString& Error)
{
#if PLATFORM_ANDROID
    JNIEnv* Env=FAndroidApplication::GetJavaEnv();
    if (Env && FJavaWrapper::GameActivityThis)
    {
        const jmethodID Method=FJavaWrapper::FindMethod(Env,FJavaWrapper::GameActivityClassID,
            "AndroidThunkJava_OGInstalledBaseApkSha256","()Ljava/lang/String;",false);
        if (Method)
        {
            jstring Result=static_cast<jstring>(FJavaWrapper::CallObjectMethod(Env,FJavaWrapper::GameActivityThis,Method));
            if (Result)
            {
                const char* Utf=Env->GetStringUTFChars(Result,nullptr);
                if (Utf) { Digest=UTF8_TO_TCHAR(Utf); Env->ReleaseStringUTFChars(Result,Utf); }
                Env->DeleteLocalRef(Result);
                TArray<uint8> Bytes;
                if (DecodeHex32(Digest,Bytes)) return true;
            }
        }
    }
#endif
    Error=TEXT("Cannot measure the installed standalone Android APK.");
    return false;
}

bool InstalledApkForDelivery(FString& Digest,FString& Error)
{
#if PLATFORM_ANDROID
    bool bScoped=false;
    if (FOGDeliveryApplicationReview::ReadScoped(Digest,bScoped)) return true;
    if (bScoped)
    { Error=TEXT("The current application review is incomplete or changed."); return false; }
#endif
    // Non-widget integrations still perform a separate full measurement.
    return InstalledApkSha256(Digest,Error);
}

bool DeliveryBytesHash(TArrayView<const uint8> Bytes,FString& Hash)
{
    auto Context=IPlatformCrypto::Get().CreateContext();
    if (!Context) return false;
    auto Hasher=Context->CreateSHA256Hasher();
    uint8 Digest[32];
    if (Hasher.Init()!=EPlatformCryptoResult::Success ||
        Hasher.Update(Bytes)!=EPlatformCryptoResult::Success ||
        Hasher.Finalize(MakeArrayView(Digest))!=EPlatformCryptoResult::Success) return false;
    Hash=BytesToHex(Digest,UE_ARRAY_COUNT(Digest)).ToLower();
    return true;
}

bool ReadAuthenticatedDeliveryDocument(const FString& Envelope,const TCHAR* ExpectedEnvelope,
    const TArray<FString>& TrustedKeys,TSharedPtr<FJsonObject>& Data,FString& Error,FString* OutPayloadHash=nullptr)
{
    TSharedPtr<FJsonObject> Outer;
    FString Schema,Key,Payload64,Signature64;
    if (Envelope.IsEmpty() || Envelope.Len()>FOGAuthenticatedPackageDelivery::MaxEnvelopeCharacters ||
        !ReadDeliveryObject(Envelope,Outer,Error) || Outer->Values.Num()!=4 ||
        !StrictString(Outer,TEXT("schema"),Schema) || !Schema.Equals(ExpectedEnvelope,ESearchCase::CaseSensitive) ||
        !StrictString(Outer,TEXT("public_key"),Key) || !StrictString(Outer,TEXT("payload_base64"),Payload64) ||
        !StrictString(Outer,TEXT("signature_base64"),Signature64))
    { Error=TEXT("Invalid content delivery envelope."); return false; }

    if (!TrustedKeys.ContainsByPredicate([&Key](const FString& Trusted){ return Trusted.Equals(Key,ESearchCase::CaseSensitive); }))
    { Error=TEXT("Content delivery signer is not authorized by this application."); return false; }
    TArray<uint8> KeyBytes,Payload,Signature;
    if (!DecodeHex32(Key,KeyBytes) || !CanonicalBase64(Payload64,MaxPayloadBytes,Payload) ||
        !CanonicalBase64(Signature64,64,Signature) || Signature.Num()!=64)
    { Error=TEXT("Invalid content delivery signature encoding."); return false; }
    FVerifierEd25519 Verifier;
    if (!Verifier.SetPublicKey(MakeArrayView(KeyBytes)) || !Verifier.IsReady() ||
        !Verifier.Verify(MakeArrayView(Payload),MakeArrayView(Signature)))
    { Error=TEXT("Content delivery signature verification failed."); return false; }
    if (OutPayloadHash && !DeliveryBytesHash(MakeArrayView<const uint8>(Payload.GetData(),Payload.Num()),*OutPayloadHash))
    { Error=TEXT("Could not verify the exact signed payload identity."); return false; }

    // The transport is ASCII JSON (escaped Unicode). No lossy UTF-8 conversion
    // or canonical reserialization occurs before signature verification.
    for (uint8 Byte:Payload)
        if (Byte==0 || Byte>127) { Error=TEXT("Content delivery payload must be ASCII JSON."); return false; }
    const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Payload.GetData()),Payload.Num());
    const FString PayloadJson(Converted.Length(),Converted.Get());
    return ReadDeliveryObject(PayloadJson,Data,Error);
}

bool VerifyDeliveryEnvelope(const FString& Envelope,const TArray<FString>& TrustedKeys,
    FOGTrustedOptionalPackageInstall& Decision,FString& BaseApk,FString& Error,FString* OutPayloadHash=nullptr)
{
    TSharedPtr<FJsonObject> Data,Manifest;
    FString Schema,Id,Hash,ManifestJson,Target,BaseRegistry,ManifestBase;
    int32 Version=0,MountOrder=0;
    TArray<uint8> DigestBytes;
    if (!ReadAuthenticatedDeliveryDocument(Envelope,TEXT("noworld.package-delivery.v1"),TrustedKeys,Data,Error,OutPayloadHash))
        return false;
    if (
        !StrictString(Data,TEXT("schema"),Schema) ||
        !(Schema.Equals(TEXT("noworld.package-delivery.payload.v1"),ESearchCase::CaseSensitive) ||
          Schema.Equals(TEXT("noworld.package-delivery.payload.v2"),ESearchCase::CaseSensitive)) ||
        Data->Values.Num()!=(Schema.Equals(TEXT("noworld.package-delivery.payload.v2"),ESearchCase::CaseSensitive)?10:9) ||
        !StrictString(Data,TEXT("package_id"),Id) || !StrictInteger(Data,TEXT("version"),1,MAX_int32,Version) ||
        !StrictString(Data,TEXT("pak_sha256"),Hash) || !DecodeHex32(Hash,DigestBytes) ||
        !StrictString(Data,TEXT("manifest_json"),ManifestJson) ||
        !StrictInteger(Data,TEXT("mount_order"),0,100,MountOrder) ||
        !StrictString(Data,TEXT("target_platform"),Target) || !Target.Equals(TEXT("Android_ASTC"),ESearchCase::CaseSensitive) ||
        !StrictString(Data,TEXT("base_apk_sha256"),BaseApk) || !DecodeHex32(BaseApk,DigestBytes) ||
        !StrictString(Data,TEXT("base_registry_sha256"),BaseRegistry) || !DecodeHex32(BaseRegistry,DigestBytes))
    { Error=TEXT("Invalid signed content delivery payload."); return false; }

    const FOGContentId PackageId(Id);
    // FOGContentId supplies the native identifier invariant. Reject any
    // normalization so the signed identity is the one actually installed.
    if (!PackageId.IsValid() || !PackageId.ToString().Equals(Id,ESearchCase::CaseSensitive) ||
        !ReadDeliveryObject(ManifestJson,Manifest,Error))
    { Error=TEXT("Invalid signed package identity or manifest."); return false; }
    const TSharedPtr<FJsonObject>* Registry=nullptr;
    if (!Manifest->TryGetObjectField(TEXT("cooked_registry"),Registry) || !Registry || !Registry->IsValid() ||
        !StrictString(*Registry,TEXT("base_sha256"),ManifestBase) || !ManifestBase.Equals(BaseRegistry,ESearchCase::CaseSensitive))
    { Error=TEXT("Signed delivery does not bind the manifest to its baseline cooked registry."); return false; }

    Decision.bAuthenticatedDelivery=true;
    if (Schema.Equals(TEXT("noworld.package-delivery.payload.v2"),ESearchCase::CaseSensitive))
    {
        const TSharedPtr<FJsonObject>* Prior=nullptr;
        if (!Data->TryGetObjectField(TEXT("previous_revision"),Prior) || !Prior || !Prior->IsValid() ||
            (*Prior)->Values.Num()!=3 ||
            !StrictInteger(*Prior,TEXT("version"),1,MAX_int32,Decision.PreviousVersion) ||
            Decision.PreviousVersion>=Version ||
            !StrictString(*Prior,TEXT("pak_sha256"),Decision.PreviousSha256) ||
            !DecodeHex32(Decision.PreviousSha256,DigestBytes) || Decision.PreviousSha256.Equals(Hash,ESearchCase::CaseSensitive) ||
            !StrictString(*Prior,TEXT("manifest_sha256"),Decision.PreviousManifestSha256) ||
            !DecodeHex32(Decision.PreviousManifestSha256,DigestBytes))
        { Error=TEXT("Invalid signed prior revision binding."); return false; }
    }
    Decision.PackageId=PackageId;
    Decision.Version=Version;
    Decision.Sha256=Hash;
    Decision.ManifestJson=ManifestJson;
    Decision.MountOrder=MountOrder;
    return true;
}
}

bool FOGAuthenticatedPackageDelivery::HasConfiguredTrust()
{
    return !ConfiguredKeys().IsEmpty();
}

bool FOGAuthenticatedPackageDelivery::MeasureInstalledApplicationSha256(FString& Digest,FString& Error)
{
    Digest.Reset(); Error.Reset();
    return InstalledApkSha256(Digest,Error);
}

bool FOGAuthenticatedPackageDelivery::VerifyForInstalledApplication(const FString& Envelope,
    FOGTrustedOptionalPackageInstall& Out,FString& Error)
{
    Out=FOGTrustedOptionalPackageInstall(); Error.Reset();
    FOGTrustedOptionalPackageInstall Candidate;
    FString ExpectedApk,ActualApk;
    if (!VerifyDeliveryEnvelope(Envelope,ConfiguredKeys(),Candidate,ExpectedApk,Error) ||
        !InstalledApkForDelivery(ActualApk,Error)) return false;
    if (!ActualApk.Equals(ExpectedApk,ESearchCase::CaseSensitive))
    { Error=TEXT("Content delivery targets a different application build."); return false; }
    Out=MoveTemp(Candidate);
    return true;
}

namespace
{
bool ReadSetJsonSnapshot(const FString& Path,FString& Text,FString& Hash,FString& Error)
{
    if (FPlatformFileManager::Get().GetPlatformFile().IsSymlink(*Path)==ESymlinkResult::Symlink)
    { Error=TEXT("Delivery staging cannot use links."); return false; }
    TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path));
    const int64 Size=Reader?Reader->TotalSize():-1;
    if (Size<=0 || Size>FOGAuthenticatedPackageDelivery::MaxEnvelopeCharacters)
    { Error=TEXT("A delivery document is missing or too large."); return false; }
    TArray<uint8> Raw;
    Raw.SetNumUninitialized(static_cast<int32>(Size));
    Reader->Serialize(Raw.GetData(),Size);
    if (Reader->IsError() || !DeliveryBytesHash(MakeArrayView<const uint8>(Raw.GetData(),Raw.Num()),Hash))
    { Error=TEXT("Could not verify the staged document."); return false; }
    // Both files are ASCII from the production publisher. Hash and parse the
    // very same snapshot; no NUL truncation or replacement-character decoding.
    for (const uint8 Byte:Raw) if (!Byte || Byte>127)
    { Error=TEXT("The collection document does not use the published encoding."); return false; }
    const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Raw.GetData()),Raw.Num());
    Text=FString(Converted.Length(),Converted.Get());
    return true;
}

bool SetDigest(const TSharedPtr<FJsonObject>& Object,const TCHAR* Field,FString& Digest)
{
    TArray<uint8> Bytes;
    return StrictString(Object,Field,Digest) && DecodeHex32(Digest,Bytes);
}
}

bool FOGSignedDeliverySet::IsFolder(const FString& Directory)
{
    return !Directory.IsEmpty() && IFileManager::Get().FileExists(*FPaths::Combine(Directory,TEXT("delivery_index.json")));
}

bool FOGSignedDeliverySet::IsOrdinal(const FString& Name)
{
    int32 Number=0;
    return Name.Len()>=4 && Name.Len()<=10 && LexTryParseString(Number,*Name) && Number>0 &&
        Name.Equals(FString::Printf(TEXT("%04d"),Number),ESearchCase::CaseSensitive);
}

TSharedPtr<FOGSignedDeliverySet> FOGSignedDeliverySet::Open(const FString& Directory,FString& Error)
{
    Error.Reset();
    auto Set=MakeShared<FOGSignedDeliverySet>();
    Set->Directory=Directory;
    FString Index,Schema,Operation;
    TSharedPtr<FJsonObject> Document;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!IsFolder(Directory) ||
        !ReadSetJsonSnapshot(FPaths::Combine(Directory,TEXT("delivery_index.json")),Index,Set->IndexHash,Error) ||
        !Set->IndexHash.Left(32).Equals(FPaths::GetCleanFilename(Directory),ESearchCase::IgnoreCase) ||
        !ReadDeliveryObject(Index,Document,Error) ||
        !StrictString(Document,TEXT("schema"),Schema) ||
        !Schema.Equals(TEXT("noworld.signed-collection.v1"),ESearchCase::CaseSensitive) ||
        !StrictString(Document,TEXT("operation"),Operation) ||
        !Document->TryGetArrayField(TEXT("packages"),Rows) || !Rows || Rows->IsEmpty() ||
        !SetDigest(Document,TEXT("base_apk_sha256"),Set->ApkHash) ||
        !SetDigest(Document,TEXT("base_registry_sha256"),Set->RegistryHash) ||
        !SetDigest(Document,TEXT("approved_public_key"),Set->ApprovedKey) ||
        !ConfiguredKeys().ContainsByPredicate([&](const FString& Key)
        { return Key.Equals(Set->ApprovedKey,ESearchCase::CaseSensitive); }))
    { Error=TEXT("The delivery folder has no usable locator for this application."); return nullptr; }
    Set->bUpdate=Operation.Equals(TEXT("compatible_single_package_change"),ESearchCase::CaseSensitive);
    if ((Set->bUpdate && Rows->Num()!=1) ||
        (!Set->bUpdate && !Operation.Equals(TEXT("initial_collection"),ESearchCase::CaseSensitive)))
    { Error=TEXT("Unsupported collection operation."); return nullptr; }

    TSet<FString> Seen;
    for (const auto& Row:*Rows)
    {
        const TSharedPtr<FJsonObject>* Location=nullptr;
        if (!Row || !Row->TryGetObject(Location) || !Location || !Location->IsValid())
        { Error=TEXT("Malformed collection entry."); return nullptr; }
        FMember Member;
        Member.Locator=*Location;
        const FString Ordinal=FString::Printf(TEXT("%04d"),Set->Members.Num()+1);
        const FString Relative=TEXT("packages/")+Ordinal;
        FString Folder,Delivery,Pak;
        if (!StrictString(Member.Locator,TEXT("package_id"),Member.PackageId) || Member.PackageId.IsEmpty() ||
            Seen.Contains(Member.PackageId) ||
            !StrictInteger(Member.Locator,TEXT("version"),1,MAX_int32,Member.Version) ||
            !StrictString(Member.Locator,TEXT("folder"),Folder) || !Folder.Equals(Relative,ESearchCase::CaseSensitive) ||
            !StrictString(Member.Locator,TEXT("delivery"),Delivery) ||
            !Delivery.Equals(Relative+TEXT("/delivery.json"),ESearchCase::CaseSensitive) ||
            !StrictString(Member.Locator,TEXT("pak"),Pak) ||
            !Pak.Equals(Relative+TEXT("/content.pak"),ESearchCase::CaseSensitive) ||
            !SetDigest(Member.Locator,TEXT("delivery_sha256"),Member.EnvelopeHash) ||
            !SetDigest(Member.Locator,TEXT("payload_sha256"),Member.PayloadHash) ||
            !SetDigest(Member.Locator,TEXT("pak_sha256"),Member.ArtifactHash) ||
            !SetDigest(Member.Locator,TEXT("manifest_sha256"),Member.ManifestHash))
        { Error=TEXT("The collection has a missing, repeated or inconsistent entry."); return nullptr; }
        // Never open paths supplied by the unsigned index.
        Member.Folder=FPaths::Combine(Directory,Ordinal);
        Seen.Add(Member.PackageId);
        Set->Members.Add(MoveTemp(Member));
    }
    if (!Set->ReadCatalog(Error))
    { if (Error.IsEmpty()) Error=TEXT("The distribution catalog does not match the selected files."); return nullptr; }
    if (!Set->MatchesCurrentApplication())
    { Error=TEXT("This collection targets a different application build."); return nullptr; }
    return Set;
}

bool FOGSignedDeliverySet::MatchesCurrentApplication() const
{
    FString ActualApk,Failure;
    return InstalledApkForDelivery(ActualApk,Failure) &&
        ActualApk.Equals(ApkHash,ESearchCase::CaseSensitive);
}

namespace
{
bool CatalogPlainTitle(const TSharedPtr<FJsonObject>& Object,FString& Title)
{
    if (!StrictString(Object,TEXT("title"),Title) || Title.IsEmpty() || Title.Len()>120 ||
        !Title.TrimStartAndEnd().Equals(Title,ESearchCase::CaseSensitive)) return false;
    for (const TCHAR Ch:Title)
        if (Ch<0x20 || (Ch>=0x7f && Ch<=0x9f) || (Ch>=0x200b && Ch<=0x200f) ||
            (Ch>=0x2028 && Ch<=0x202e) || (Ch>=0x2060 && Ch<=0x206f) || Ch==0x061c || Ch==0xfeff) return false;
    return true;
}

bool CatalogNumber(const FString& Action,const FString& Confirmation,int32 Limit,int32& Number)
{
    FString Token,Index;
    return Action.Split(TEXT("/"),&Token,&Index) && Token.Equals(Confirmation,ESearchCase::CaseSensitive) &&
        !Index.IsEmpty() && Index.Len()<=10 && LexTryParseString(Number,*Index) && Number>=0 && Number<Limit &&
        Index.Equals(LexToString(Number),ESearchCase::CaseSensitive);
}
}

bool FOGSignedDeliverySet::ReadCatalog(FString& Error)
{
    const FString Document=FPaths::Combine(Directory,TEXT("distribution_catalog.json"));
    IPlatformFile& Files=FPlatformFileManager::Get().GetPlatformFile();
    if (Files.IsSymlink(*Document)==ESymlinkResult::Symlink || Files.DirectoryExists(*Document)) return false;
    if (!Files.FileExists(*Document)) return true; // legacy locator; no trusted catalog labels
    FString Envelope,Schema,BoundIndex,Change;
    TSharedPtr<FJsonObject> Data;
    const TArray<TSharedPtr<FJsonValue>> *Sizes=nullptr,*Rows=nullptr;
    if (!ReadSetJsonSnapshot(Document,Envelope,CatalogHash,Error) ||
        !ReadAuthenticatedDeliveryDocument(Envelope,TEXT("noworld.catalog-delivery.v1"),{ApprovedKey},Data,Error) ||
        Data->Values.Num()!=6 || !StrictString(Data,TEXT("schema"),Schema) ||
        !Schema.Equals(TEXT("noworld.distribution-catalog.v1"),ESearchCase::CaseSensitive) ||
        !SetDigest(Data,TEXT("index_sha256"),BoundIndex) || !BoundIndex.Equals(IndexHash,ESearchCase::CaseSensitive) ||
        !CatalogPlainTitle(Data,CatalogTitle) || !StrictString(Data,TEXT("change"),Change) ||
        !Data->TryGetArrayField(TEXT("bytes"),Sizes) || !Sizes || Sizes->Num()!=Members.Num() ||
        !Data->TryGetArrayField(TEXT("choices"),Rows) || !Rows || Rows->IsEmpty()) return false;
    bAddition=Change.Equals(TEXT("addition"),ESearchCase::CaseSensitive);
    if (bUpdate ? (!bAddition && !Change.Equals(TEXT("revision"),ESearchCase::CaseSensitive)) :
                  !Change.Equals(TEXT("initial"),ESearchCase::CaseSensitive)) return false;
    for (int32 I=0;I<Members.Num();++I)
    {
        const auto& Raw=(*Sizes)[I];
        FString Size;
        if (!Raw || Raw->Type!=EJson::String || !Raw->TryGetString(Size) || Size.IsEmpty() || Size.Len()>19 ||
            !LexTryParseString(Members[I].Bytes,*Size) || Members[I].Bytes<1 ||
            !Size.Equals(LexToString(Members[I].Bytes),ESearchCase::CaseSensitive)) return false;
    }
    TSet<FString> Titles;
    TSet<int32> Covered;
    for (const auto& Row:*Rows)
    {
        const TSharedPtr<FJsonObject>* Option=nullptr;
        const TArray<TSharedPtr<FJsonValue>>* Selected=nullptr;
        FChoice Value;
        if (!Row || !Row->TryGetObject(Option) || !Option || !Option->IsValid() || (*Option)->Values.Num()!=2 ||
            !CatalogPlainTitle(*Option,Value.Title) || Titles.Contains(Value.Title.ToLower()) ||
            !(*Option)->TryGetArrayField(TEXT("members"),Selected) || !Selected || Selected->IsEmpty()) return false;
        int32 Last=0;
        for (const auto& Key:*Selected)
        {
            double Number=0;
            if (!Key || Key->Type!=EJson::Number || !Key->TryGetNumber(Number) || !FMath::IsFinite(Number) ||
                Number<=Last || Number>Members.Num() || Number!=double(int32(Number))) return false;
            Last=int32(Number);
            const int32 Index=Last-1;
            if (Value.Bytes>MAX_int64-Members[Index].Bytes) return false;
            Value.Bytes+=Members[Index].Bytes;
            Value.Members.Add(Index);
            Covered.Add(Index);
        }
        Titles.Add(Value.Title.ToLower());
        Choices.Add(MoveTemp(Value));
    }
    if (Covered.Num()!=Members.Num()) return false;
    Token=FGuid::NewGuid();
    State=EState::Browsing;
    return true;
}

bool FOGSignedDeliverySet::SetPage(const FString& Action)
{
    int32 Next=0;
    if (!IsBrowsing() || !Token.IsValid() || !CatalogNumber(Action,Confirmation(),Choices.Num(),Next)) return false;
    Page=Next;
    Token=FGuid::NewGuid();
    return true;
}

bool FOGSignedDeliverySet::SelectChoice(const FString& Action,bool bLocal,FString& Request,FString& Error)
{
    Request.Reset();
    int32 Number=0;
    if (!IsBrowsing() || !HasCatalog() || !Token.IsValid() ||
        !CatalogNumber(Action,Confirmation(),Choices.Num(),Number) || !IndexUnchanged(Error))
    { Error=TEXT("The selected catalog changed. Review it again."); return false; }
    TArray<FMember> Selected;
    const FChoice& Option=Choices[Number];
    ChoiceTitle=Option.Title;
    if (!bLocal) Request=IndexHash+TEXT(":")+CatalogHash;
    for (const int32 Index:Option.Members)
    {
        FMember& Member=Members[Index];
        if (!bLocal) Request+=TEXT(":")+FPaths::GetCleanFilename(Member.Folder)+TEXT("@")+LexToString(Member.Bytes);
        Selected.Add(MoveTemp(Member));
    }
    Members=MoveTemp(Selected);
    Choices.Reset();
    Token.Invalidate();
    State=bLocal?EState::Checking:EState::AwaitingCopy;
    return true;
}

bool FOGSignedDeliverySet::CopyCompleted(int32 Completed,FString& Error)
{
    if (!IsAwaitingCopy() || Completed!=Count() || !IndexUnchanged(Error)) return false;
    State=EState::Checking;
    return true;
}

bool FOGSignedDeliverySet::ReadMember(const FMember& Member,FString& Envelope,FString& Archive,FString& Error) const
{
    Archive=FPaths::Combine(Member.Folder,TEXT("content.pak"));
    IPlatformFile& Files=FPlatformFileManager::Get().GetPlatformFile();
    FString Hash;
    if (Files.IsSymlink(*Directory)==ESymlinkResult::Symlink ||
        Files.IsSymlink(*Member.Folder)==ESymlinkResult::Symlink ||
        Files.IsSymlink(*Archive)==ESymlinkResult::Symlink || Files.FileSize(*Archive)<=0 ||
        (Member.Bytes>0 && Files.FileSize(*Archive)!=Member.Bytes) ||
        !ReadSetJsonSnapshot(FPaths::Combine(Member.Folder,TEXT("delivery.json")),Envelope,Hash,Error) ||
        !Hash.Equals(Member.EnvelopeHash,ESearchCase::CaseSensitive))
    { Error=TEXT("A delivery document or archive is missing or changed. Select the same folder again."); return false; }
    return true;
}

bool FOGSignedDeliverySet::IndexUnchanged(FString& Error) const
{
    FString Current;
    if (HasCatalog())
    {
        const FString Catalog=FPaths::Combine(Directory,TEXT("distribution_catalog.json"));
        const int64 Extent=IFileManager::Get().FileSize(*Catalog);
        if (Extent<=0 || Extent>FOGAuthenticatedPackageDelivery::MaxEnvelopeCharacters ||
            FPlatformFileManager::Get().GetPlatformFile().IsSymlink(*Catalog)==ESymlinkResult::Symlink ||
            !FOGLocallyInstalledPackageProvider::HashFileSha256(Catalog,Current,Error) ||
            !CatalogHash.Equals(Current,ESearchCase::CaseSensitive)) return false;
        Current.Reset();
    }
    const FString Index=FPaths::Combine(Directory,TEXT("delivery_index.json"));
    const int64 Size=IFileManager::Get().FileSize(*Index);
    return Size>0 && Size<=FOGAuthenticatedPackageDelivery::MaxEnvelopeCharacters &&
        FPlatformFileManager::Get().GetPlatformFile().IsSymlink(*Index)!=ESymlinkResult::Symlink &&
        FOGLocallyInstalledPackageProvider::HashFileSha256(Index,Current,Error) &&
        IndexHash.Equals(Current,ESearchCase::CaseSensitive);
}

bool FOGSignedDeliverySet::ReleaseSelectedCopies() const
{
    // Keep the authenticated catalog and all other staged choices available.
    // Only the just-committed members' private, known leaves are eligible.
    FString Error;
    if (!IsFinished() || !HasCatalog() || !IndexUnchanged(Error)) return false;
    auto& Files=IFileManager::Get();
    bool bRemoved=true;
    for (const FMember& Member:Members)
    {
        FString Envelope,Archive;
        if (!ReadMember(Member,Envelope,Archive,Error) ||
            !Files.Delete(*Archive,false,false,true) ||
            !Files.Delete(*FPaths::Combine(Member.Folder,TEXT("delivery.json")),false,false,true))
        { bRemoved=false; continue; }
        Files.DeleteDirectory(*Member.Folder,false,false);
    }
    return bRemoved;
}

bool FOGSignedDeliverySet::ReviewNext(FString& Error)
{
    Error.Reset();
    if (!IsReviewing() || !Members.IsValidIndex(CheckedCount)) return false;
    const auto& Member=Members[CheckedCount];
    if (ArchiveVerification.IsValid())
    {
        if (!ArchiveVerification.IsReady()) return true;
        const bool bMatches=ArchiveVerification.Get();
        ArchiveVerification=TFuture<bool>();
        if (!bMatches)
        { State=EState::Interrupted; Error=TEXT("The archive does not match the signed delivery."); return false; }
        CheckedRevisions.Add(FOGContentId(Member.PackageId),TPair<int32,FString>(Member.Version,TEXT("sha256:")+Member.ArtifactHash));
        if (++CheckedCount==Count())
        { Token=FGuid::NewGuid(); State=EState::Ready; }
        return true;
    }
    State=EState::Interrupted;
    FString Envelope,Archive,TargetApk,PayloadHash,Actual,Registry;
    FOGTrustedOptionalPackageInstall Expected;
    TSharedPtr<FJsonObject> Manifest;
    const TSharedPtr<FJsonObject>* Cooked=nullptr;
    // The index key has to be in the APK trust store. Each signature below
    // is checked against that exact key, not another key supplied by a row.
    if (!ReadMember(Member,Envelope,Archive,Error) ||
        !VerifyDeliveryEnvelope(Envelope,{ApprovedKey},Expected,TargetApk,Error,&PayloadHash) ||
        !TargetApk.Equals(ApkHash,ESearchCase::CaseSensitive) ||
        !PayloadHash.Equals(Member.PayloadHash,ESearchCase::CaseSensitive) ||
        !Expected.PackageId.ToString().Equals(Member.PackageId,ESearchCase::CaseSensitive) ||
        Expected.Version!=Member.Version || (Expected.PreviousVersion>0)!=(bUpdate && !bAddition) ||
        !Expected.Sha256.Equals(Member.ArtifactHash,ESearchCase::CaseSensitive) ||
        !ReadDeliveryObject(Expected.ManifestJson,Manifest,Error) ||
        !Manifest->TryGetObjectField(TEXT("cooked_registry"),Cooked) || !Cooked || !Cooked->IsValid() ||
        !SetDigest(*Cooked,TEXT("base_sha256"),Registry) || !Registry.Equals(RegistryHash,ESearchCase::CaseSensitive))
    { if (Error.IsEmpty()) Error=TEXT("The staged content differs from its signed identity."); return false; }
    const FTCHARToUTF8 Utf8(*Expected.ManifestJson);
    if (!DeliveryBytesHash(MakeArrayView<const uint8>(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length()),Actual) ||
        !Actual.Equals(Member.ManifestHash,ESearchCase::CaseSensitive) ||
        !FOGLocallyInstalledPackageProvider::VerifyDistributionOrder(Expected,Member.Locator,CheckedRevisions,bUpdate,Error))
    { if (Error.IsEmpty()) Error=TEXT("The staged archive or dependency order is inconsistent."); return false; }
    // At most one read in flight per review. Capture only immutable values:
    // no widget, UObject, store or shared installer access from this worker.
    ArchiveVerification=Async(EAsyncExecution::ThreadPool,[Archive,Hash=Member.ArtifactHash,Stop=CancelReads]()
    {
        FString Observed,Failure;
        return FOGLocallyInstalledPackageProvider::HashFileSha256Cancellable(Archive,Observed,Failure,
            [&]{ return bool(*Stop); }) &&
            Observed.Equals(Hash,ESearchCase::CaseSensitive);
    });
    State=EState::Checking;
    return true;
}

bool FOGSignedDeliverySet::BeginInstall(FString& Error)
{
    Error.Reset();
    if (!IsReady() || !Token.IsValid() || !IndexUnchanged(Error))
    { Error=TEXT("The selected set changed. Review it again."); return false; }
    Token.Invalidate();
    State=EState::Installing;
    return true;
}

bool FOGSignedDeliverySet::InstallNext(UOGGameCoreSubsystem& Core,FString& Error)
{
    Error.Reset();
    if (!IsInstalling() || !Members.IsValidIndex(InstalledCount)) return false;
    State=EState::Interrupted;
    const FMember& Member=Members[InstalledCount];
    FString Envelope,Archive,Uri;
    // Per-member reauthentication, current-revision checks, native receipts
    // and canonical transaction. No aggregate rollback or activation implied.
    if (!ReadMember(Member,Envelope,Archive,Error)) return false;
#if PLATFORM_ANDROID
    bool bPending=false;
    if (!FOGDeliveryApplicationReview::AdvanceInstall(Core,Envelope,Archive,Uri,bPending,Error)) return false;
    if (bPending) { State=EState::Installing; return true; }
#else
    if (!Core.InstallAuthenticatedOptionalPackage(Envelope,Archive,Uri,Error)) return false;
#endif
    ++InstalledCount;
    State=InstalledCount==Count()?EState::Finished:EState::Installing;
    return true;
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

// The RFC 8032 diagnostic seed/key is public test material, never a compiled
// production trust anchor. Exercise real platform crypto with signed payloads.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGAuthenticatedPackageDeliveryTest,
    "OfflineGame.Runtime.OptionalPackages.AuthenticatedDeliverySignatureAndPayload",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGAuthenticatedPackageDeliveryTest::RunTest(const FString& Parameters)
{
    const FString Key=TEXT("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
    TArray<uint8> Seed;
    if (!DecodeHex32(TEXT("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60"),Seed))
        return false;
    FSignerEd25519 Signer;
    if (!TestTrue(TEXT("Initialize actual Ed25519 signer"),Signer.SetPrivateKey(MakeArrayView(Seed)) && Signer.IsReady())) return false;
    const FString Hash=FString::ChrN(64,TEXT('a'));
    const FString PayloadText=FString::Printf(TEXT("{\"schema\":\"noworld.package-delivery.payload.v1\",\"package_id\":\"test:delivery\",\"version\":2,\"pak_sha256\":\"%s\",\"manifest_json\":\"{\\\"cooked_registry\\\":{\\\"base_sha256\\\":\\\"%s\\\"}}\",\"mount_order\":3,\"target_platform\":\"Android_ASTC\",\"base_apk_sha256\":\"%s\",\"base_registry_sha256\":\"%s\"}"),*Hash,*Hash,*Hash,*Hash);
    const FTCHARToUTF8 Utf8(*PayloadText);
    TArray<uint8> Payload,Signature;
    Payload.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length());
    Signature.SetNumZeroed(64);
    if (!TestTrue(TEXT("Sign diagnostic payload"),Signer.Sign(MakeArrayView(Payload),MakeArrayView(Signature)))) return false;
    const auto Envelope=[&]()
    {
        return FString::Printf(TEXT("{\"schema\":\"noworld.package-delivery.v1\",\"public_key\":\"%s\",\"payload_base64\":\"%s\",\"signature_base64\":\"%s\"}"),
            *Key,*FBase64::Encode(Payload),*FBase64::Encode(Signature));
    };
    FOGTrustedOptionalPackageInstall Decision;
    FString Base,Error;
    TestTrue(TEXT("Known signer authenticates the exact decision"),VerifyDeliveryEnvelope(Envelope(),{Key},Decision,Base,Error));
    TestEqual(TEXT("Exact signed package revision"),Decision.Version,2);
    TestTrue(TEXT("Externally authenticated decision retains origin"),Decision.bAuthenticatedDelivery);
    TestEqual(TEXT("Initial delivery has no forward baseline"),Decision.PreviousVersion,0);
    TestEqual(TEXT("Exact signed APK digest"),Base,Hash);
    TestFalse(TEXT("Delivered key is not a trust anchor"),VerifyDeliveryEnvelope(Envelope(),{},Decision,Base,Error));
    Payload[0]^=1;
    TestFalse(TEXT("Changed payload is refused"),VerifyDeliveryEnvelope(Envelope(),{Key},Decision,Base,Error));
    Payload[0]^=1; Signature[0]^=1;
    TestFalse(TEXT("Changed signature is refused"),VerifyDeliveryEnvelope(Envelope(),{Key},Decision,Base,Error));

    const FString PriorHash=FString::ChrN(64,TEXT('b'));
    FString Update=PayloadText.Replace(TEXT("noworld.package-delivery.payload.v1"),TEXT("noworld.package-delivery.payload.v2"));
    Update.LeftChopInline(1);
    Update+=FString::Printf(TEXT(",\"previous_revision\":{\"version\":1,\"pak_sha256\":\"%s\",\"manifest_sha256\":\"%s\"}}"),*PriorHash,*Hash);
    const FTCHARToUTF8 UpdateUtf8(*Update);
    Payload.Reset(); Payload.Append(reinterpret_cast<const uint8*>(UpdateUtf8.Get()),UpdateUtf8.Length());
    if (!TestTrue(TEXT("Sign diagnostic update"),Signer.Sign(MakeArrayView(Payload),MakeArrayView(Signature)))) return false;
    TestTrue(TEXT("Signed update verifies"),VerifyDeliveryEnvelope(Envelope(),{Key},Decision,Base,Error));
    TestEqual(TEXT("Exact reviewed prior version"),Decision.PreviousVersion,1);
    TestEqual(TEXT("Exact reviewed prior Pak"),Decision.PreviousSha256,PriorHash);
    TestEqual(TEXT("Exact reviewed prior manifest"),Decision.PreviousManifestSha256,Hash);
    return true;
}
#endif
