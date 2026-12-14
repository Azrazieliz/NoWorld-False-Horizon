#include "Animation/OGSharedPacket.h"
#include "Animation/OGSharedReferenceMotion.h"

#include "Dom/JsonObject.h"
#include "Misc/Compression.h"
#include "IPlatformCrypto.h"
#include "PlatformCryptoTypes.h"

namespace
{
bool IsPacketDigest(const FString& Value)
{
    if (Value.Len()!=64) return false;
    for (const TCHAR Char:Value) if (!FChar::IsHexDigit(Char)) return false;
    return true;
}
bool DeliveryCount(const FJsonObject& Source,const TCHAR* Field,int32 Minimum,int32 Maximum,int32& Out)
{
    double Count=0;
    if (!Source.HasTypedField<EJson::Number>(Field) || !Source.TryGetNumberField(Field,Count) ||
        !FMath::IsFinite(Count) || Count<Minimum || Count>Maximum || static_cast<int32>(Count)!=Count) return false;
    Out=static_cast<int32>(Count);
    return true;
}
}

bool FOGSharedPacket::IsBundleKey(const FString& Id)
{
    return Id.Len()==84 && Id.StartsWith(TEXT("kk."),ESearchCase::CaseSensitive) && Id[67]==TEXT('.');
}

bool FOGSharedPacket::MatchesSource(const FString& Id,const FString& Hash,const FString& SignedPath)
{
    int64 Path=0;
    if (!IsBundleKey(Id) || !IsPacketDigest(Hash) || !LexTryParseString(Path,*SignedPath) ||
        !LexToString(Path).Equals(SignedPath,ESearchCase::CaseSensitive)) return false;
    const auto Expected=TEXT("kk.")+Hash.ToLower()+FString::Printf(TEXT(".%016llx"),
        static_cast<unsigned long long>(static_cast<uint64>(Path)));
    return Id.Equals(Expected,ESearchCase::CaseSensitive);
}

bool FOGSharedPacket::Read(const FJsonObject& Row,FString& Error)
{
    if (!Row.HasTypedField<EJson::String>(TEXT("id")) || !Row.TryGetStringField(TEXT("id"),Key) ||
        Key.IsEmpty() || Key.Len()>=NAME_SIZE || Key!=Key.TrimStartAndEnd() || FName(*Key).IsNone() ||
        !Row.TryGetStringField(TEXT("path"),Relative) || !Relative.StartsWith(TEXT("Clips/"),ESearchCase::CaseSensitive) ||
        !Relative.EndsWith(TEXT(".nwmotion"),ESearchCase::CaseSensitive) || Relative.Contains(TEXT("..")) ||
        Relative.Contains(TEXT(":")) || Relative.Contains(TEXT("\\")) || Relative.Contains(TEXT("//")) ||
        Relative.Contains(TEXT("/./")) || Relative.Contains(TEXT("?")) || Relative.Contains(TEXT("#")))
    { Error=TEXT("Invalid shared packet manifest identity or location."); return false; }
    if (IsBundleKey(Key) || Row.HasField(TEXT("source_path_id")))
    {
        if (!Row.HasTypedField<EJson::String>(TEXT("source_path_id")) || !Row.TryGetStringField(TEXT("source_path_id"),ObjectId) ||
            !Row.TryGetStringField(TEXT("source_hash"),BundleHash) || !MatchesSource(Key,BundleHash,ObjectId) ||
            !Relative.Equals(TEXT("Clips/")+Key+TEXT(".nwmotion"),ESearchCase::CaseSensitive))
        { Error=TEXT("Original bundle, exact signed source object, stable key and packet path disagree."); return false; }
    }
    if (Row.HasField(TEXT("rate")) || Row.HasField(TEXT("duration")) || !BundleHash.IsEmpty() || Row.HasField(TEXT("native_delivery")))
    {
        double Hz=0,Seconds=0;
        if (!Row.HasTypedField<EJson::Number>(TEXT("rate")) || !Row.TryGetNumberField(TEXT("rate"),Hz) ||
            !Row.HasTypedField<EJson::Number>(TEXT("duration")) || !Row.TryGetNumberField(TEXT("duration"),Seconds) ||
            !FMath::IsFinite(Hz) || Hz<=0 || Hz>MAX_flt || static_cast<float>(Hz)<=0 ||
            !FMath::IsFinite(Seconds) || Seconds<0 || Seconds>MAX_flt)
        { Error=TEXT("Original shared packet timing is invalid."); return false; }
        Rate=static_cast<float>(Hz); Duration=static_cast<float>(Seconds);
    }
    if (!Row.HasField(TEXT("native_delivery"))) return true;
    const TSharedPtr<FJsonObject>* Object=nullptr;
    FString Schema; bool RelativeOnly=false;
    if (!Row.TryGetObjectField(TEXT("native_delivery"),Object) || !Object || !*Object)
    { Error=TEXT("Original packet measurement is missing."); return false; }
    const auto& Data=**Object;
    if (!Data.TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.original_motion_delivery.v1") ||
        !Data.TryGetStringField(TEXT("packet_sha256"),PacketDigest) || !IsPacketDigest(PacketDigest) ||
        !DeliveryCount(Data,TEXT("packet_bytes"),17,MAX_int32,PacketBytes) ||
        !DeliveryCount(Data,TEXT("decoded_bytes"),1,MaxDecoded,DecodedBytes) ||
        !DeliveryCount(Data,TEXT("frames"),1,1000000,Frames) || !DeliveryCount(Data,TEXT("tracks"),1,8192,Tracks) ||
        !DeliveryCount(Data,TEXT("aliases"),0,DecodedBytes,Aliases) ||
        !DeliveryCount(Data,TEXT("rotation_channels"),0,Tracks,Rotations) ||
        !DeliveryCount(Data,TEXT("translation_channels"),0,Tracks,Translations) ||
        !DeliveryCount(Data,TEXT("scale_channels"),0,Tracks,Scales) ||
        !Data.HasTypedField<EJson::Boolean>(TEXT("relative_source_pose_only")) ||
        !Data.TryGetBoolField(TEXT("relative_source_pose_only"),RelativeOnly) || !RelativeOnly ||
        Rotations+Translations+Scales<Tracks ||
        int64(Frames)*(10ll*Rotations+8ll*(Translations+Scales))>DecodedBytes)
    { Error=TEXT("Invalid measured source packet envelope or pose classification."); return false; }
    return true;
}

bool FOGSharedPacket::Measure(const uint8* Header,int64 FileBytes,int64& WorkingBytes,FString& Error) const
{
    WorkingBytes=0;
    if (!Header || FileBytes<17 || FileBytes>MAX_int32 || FMemory::Memcmp(Header,"NWMRJ001",8)!=0)
    { Error=TEXT("Invalid offline reference packet header."); return false; }
    const uint32 Plain=uint32(Header[8]) | uint32(Header[9])<<8 | uint32(Header[10])<<16 | uint32(Header[11])<<24;
    if (!Plain || Plain>MaxDecoded || FileBytes>16ll+FCompression::CompressMemoryBound(NAME_Zlib,static_cast<int32>(Plain)) ||
        (HasDelivery() && (FileBytes!=PacketBytes || Plain!=static_cast<uint32>(DecodedBytes))))
    { Error=TEXT("Original packet size disagrees with its format or measured delivery."); return false; }
    // Reserve the transport, inflate/text working set and native output, never
    // all clips or all actors at once. Sparse rows do not imply dense arrays.
    const int64 Native=HasDelivery()
        ?int64(Frames)*(Rotations*sizeof(FQuat)+(Translations+Scales)*sizeof(FVector))+
            int64(Tracks)*sizeof(FOGReferenceMotionTrack)+int64(Aliases)*sizeof(FName)
        :int64(Plain)*4;
    WorkingBytes=2*FileBytes+int64(Plain)*(1+3*sizeof(TCHAR))+Native+Native/2;
    return true;
}

bool FOGSharedPacket::CheckTransport(TConstArrayView<uint8> Bytes,FString& Error) const
{
    return MakeVerifier()(Bytes,Error,nullptr);
}

FOGSharedPacket::FVerifier FOGSharedPacket::MakeVerifier() const
{
    // Resolve modules on the game thread. The verifier then has exclusive
    // ownership of its context, with no host or UObject on the decode worker.
    if (!HasDelivery()) return [Descriptor=*this](TConstArrayView<uint8> Bytes,FString& Error,const FThreadSafeBool*)
    {
        int64 Working=0;
        return Descriptor.Measure(Bytes.GetData(),Bytes.Num(),Working,Error);
    };
    return [Descriptor=*this,Context=IPlatformCrypto::Get().CreateContext()](
        TConstArrayView<uint8> Bytes,FString& Error,const FThreadSafeBool* Cancel) mutable
    {
        int64 Working=0;
        if (!Descriptor.Measure(Bytes.GetData(),Bytes.Num(),Working,Error)) return false;
        if (!Context) { Error=TEXT("The native motion digest provider is unavailable."); return false; }
        auto Hash=Context->CreateSHA256Hasher(); uint8 Digest[32];
        if (Hash.Init()!=EPlatformCryptoResult::Success)
        { Error=TEXT("The native motion digest could not be initialized."); return false; }
        for (int32 At=0;At<Bytes.Num();)
        {
            if (Cancel && *Cancel) return false;
            const int32 Count=FMath::Min(256*1024,Bytes.Num()-At);
            if (Hash.Update(MakeArrayView(Bytes.GetData()+At,Count))!=EPlatformCryptoResult::Success)
            { Error=TEXT("Could not verify the full original motion delivery."); return false; }
            At+=Count;
        }
        if (Hash.Finalize(MakeArrayView(Digest))!=EPlatformCryptoResult::Success ||
            !BytesToHex(Digest,UE_ARRAY_COUNT(Digest)).Equals(Descriptor.PacketDigest,ESearchCase::IgnoreCase))
        { Error=TEXT("The installed packet differs from the original measured delivery."); return false; }
        return true;
    };
}

bool FOGSharedPacket::CheckDecoded(const FOGReferenceMotionClip& Clip,FString& Error) const
{
    if (Clip.Id!=FName(*Key) || (Rate>0 && (Clip.Rate!=Rate || Clip.Duration!=Duration)) ||
        (!BundleHash.IsEmpty() && (!Clip.SourceBundleSha256.Equals(BundleHash,ESearchCase::IgnoreCase) ||
            !Clip.SourcePathId.Equals(ObjectId,ESearchCase::CaseSensitive))))
    { Error=TEXT("Decoded motion does not match the admitted original identity, timing or provenance."); return false; }
    if (!HasDelivery()) return true;
    int64 Count=0,R=0,T=0,S=0;
    for (const auto& Track:Clip.Tracks)
    {
        Count+=Track.Aliases.Num();
        R+=!Track.Rotations.IsEmpty(); T+=!Track.Translations.IsEmpty(); S+=!Track.Scales.IsEmpty();
    }
    if (!Clip.bRelativePoseOnly || Clip.Frames!=Frames || Clip.Tracks.Num()!=Tracks ||
        Count!=Aliases || R!=Rotations || T!=Translations || S!=Scales)
    { Error=TEXT("The actual decoded channels differ from the original delivery measurements."); return false; }
    return true;
}
