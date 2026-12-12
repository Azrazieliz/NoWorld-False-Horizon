#include "Runtime/OGAuthenticatedPackageDelivery.h"
#include "Content/OGDefinitionLibrary.h"
#include "Containers/StringConv.h"
#include "Dom/JsonObject.h"
#include "EncryptionContextOpenSSL.h"
#include "Misc/Base64.h"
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

bool VerifyDeliveryEnvelope(const FString& Envelope,const TArray<FString>& TrustedKeys,
    FOGTrustedOptionalPackageInstall& Decision,FString& BaseApk,FString& Error)
{
    TSharedPtr<FJsonObject> Outer;
    FString Schema,Key,Payload64,Signature64;
    if (Envelope.IsEmpty() || Envelope.Len()>FOGAuthenticatedPackageDelivery::MaxEnvelopeCharacters ||
        !ReadDeliveryObject(Envelope,Outer,Error) || Outer->Values.Num()!=4 ||
        !StrictString(Outer,TEXT("schema"),Schema) || !Schema.Equals(TEXT("noworld.package-delivery.v1"),ESearchCase::CaseSensitive) ||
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

    // The transport is ASCII JSON (escaped Unicode). No lossy UTF-8 conversion
    // or canonical reserialization occurs before signature verification.
    for (uint8 Byte:Payload)
        if (Byte==0 || Byte>127) { Error=TEXT("Content delivery payload must be ASCII JSON."); return false; }
    const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Payload.GetData()),Payload.Num());
    const FString PayloadJson(Converted.Length(),Converted.Get());
    TSharedPtr<FJsonObject> Data,Manifest;
    FString Id,Hash,ManifestJson,Target,BaseRegistry,ManifestBase;
    int32 Version=0,MountOrder=0;
    TArray<uint8> DigestBytes;
    if (!ReadDeliveryObject(PayloadJson,Data,Error) ||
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
        !InstalledApkSha256(ActualApk,Error)) return false;
    if (!ActualApk.Equals(ExpectedApk,ESearchCase::CaseSensitive))
    { Error=TEXT("Content delivery targets a different application build."); return false; }
    Out=MoveTemp(Candidate);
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
