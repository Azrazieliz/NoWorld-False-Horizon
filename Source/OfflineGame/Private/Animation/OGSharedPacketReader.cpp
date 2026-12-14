#include "Animation/OGSharedPacket.h"
#include "Animation/OGSharedReferenceMotion.h"

#include "Misc/Compression.h"
#include "Misc/Crc.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"

namespace
{
// Keep one inflated packet, not an FJsonValue allocation for every axis of
// every frame plus a second ragged array. Grow only from actual samples.
// An object may put 'frames' after 'tracks'; never allocate from that count.
struct FOriginalPacketReader
{
    const TSharedRef<TJsonReader<>> Reader;
    const FThreadSafeBool* Cancel;
    EJsonNotation Token=EJsonNotation::Error;
    explicit FOriginalPacketReader(const FString& Text,const FThreadSafeBool* InCancel)
        : Reader(TJsonReaderFactory<>::Create(Text)), Cancel(InCancel) {}

    bool Next()
    {
        return (!Cancel || !*Cancel) && Reader->ReadNext(Token) && Token!=EJsonNotation::Error;
    }
    template<typename Visitor>
    bool Object(Visitor&& Visit)
    {
        if (Token!=EJsonNotation::ObjectStart) return false;
        TSet<FString> Fields;
        while (Next())
        {
            if (Token==EJsonNotation::ObjectEnd) return true;
            const FString Key=Reader->GetIdentifier();
            if (Key.IsEmpty() || Fields.Contains(Key)) return false;
            Fields.Add(Key);
            if (!Visit(Key)) return false;
        }
        return false;
    }
    template<typename Visitor>
    bool Array(Visitor&& Visit)
    {
        if (Token!=EJsonNotation::ArrayStart) return false;
        while (Next())
        {
            if (Token==EJsonNotation::ArrayEnd) return true;
            if (!Visit()) return false;
        }
        return false;
    }
    bool Number(double& Value) const
    {
        if (Token!=EJsonNotation::Number) return false;
        Value=Reader->GetValueAsNumber();
        return FMath::IsFinite(Value) && FMath::Abs(Value)<=MAX_flt;
    }
    bool String(FString& Value) const
    {
        if (Token!=EJsonNotation::String) return false;
        Value=Reader->GetValueAsString();
        return !Value.IsEmpty();
    }
    bool Name(FName& Value) const
    {
        FString Text;
        if (!String(Text) || Text.Len()>=NAME_SIZE || Text!=Text.TrimStartAndEnd()) return false;
        Value=FName(*Text);
        return !Value.IsNone();
    }
    // Forward-compatible annotations do not confer any capability or
    // manufacture missing pose channels. Never recurse over extension data.
    bool Annotation()
    {
        int32 Depth=0;
        do
        {
            if (Token==EJsonNotation::ObjectStart || Token==EJsonNotation::ArrayStart) ++Depth;
            if (Token==EJsonNotation::ObjectEnd || Token==EJsonNotation::ArrayEnd) --Depth;
            if (Depth<=0) return Depth==0;
        }
        while (Next());
        return false;
    }
    template<int32 Width,typename Visitor>
    bool Channel(Visitor&& Append)
    {
        int32 Samples=0;
        return Array([&]
        {
            if (Token!=EJsonNotation::ArrayStart || ++Samples>1000000) return false;
            double Row[Width];
            for (double& Axis:Row) if (!Next() || !Number(Axis)) return false;
            return Next() && Token==EJsonNotation::ArrayEnd && Append(Row);
        }) && Samples>0;
    }
    bool Track(FOGReferenceMotionTrack& Out)
    {
        return Object([&](const FString& Key)
        {
            if (Key==TEXT("bone")) return Name(Out.Bone);
            if (Key==TEXT("calibration_bone")) return Name(Out.CalibrationBone);
            if (Key==TEXT("aliases"))
            {
                TSet<FName> Aliases;
                return Array([&]
                {
                    FName Alias;
                    if (!Name(Alias) || Aliases.Contains(Alias)) return false;
                    Aliases.Add(Alias); Out.Aliases.Add(Alias);
                    return true;
                });
            }
            if (Key==TEXT("rotations")) return Channel<4>([&](const double* Row)
            {
                const FQuat Q(Row[0],Row[1],Row[2],Row[3]);
                if (FMath::Abs(Q.SizeSquared()-1.)>.01) return false;
                Out.Rotations.Add(Q.GetNormalized());
                return true;
            });
            if (Key==TEXT("translations") || Key==TEXT("scales"))
            {
                auto& Data=Key==TEXT("translations")?Out.Translations:Out.Scales;
                return Channel<3>([&](const double* Row)
                { Data.Emplace(Row[0],Row[1],Row[2]); return true; });
            }
            return false; // a new channel requires a reader, not silent omission
        }) && !Out.Bone.IsNone() && !Out.CalibrationBone.IsNone() &&
            (!Out.Rotations.IsEmpty() || !Out.Translations.IsEmpty() || !Out.Scales.IsEmpty());
    }
    bool Read(FOGReferenceMotionClip& Out)
    {
        FString Schema,Id,Basis;
        double Rate=0,Duration=-1,Frames=0;
        bool bIncomplete=false,bDeclaredAbsence=false;
        TSet<FString> Absent;
        if (!Next() || !Object([&](const FString& Key)
        {
            if (Key==TEXT("schema")) return String(Schema);
            if (Key==TEXT("id")) return String(Id);
            if (Key==TEXT("calibration_basis")) return String(Basis);
            if (Key==TEXT("rate")) return Number(Rate);
            if (Key==TEXT("duration")) return Number(Duration);
            if (Key==TEXT("frames")) return Number(Frames);
            if (Key==TEXT("tracks"))
            {
                TSet<FName> Bones;
                return Array([&]
                {
                    if (Out.Tracks.Num()>=8192) return false;
                    auto& Item=Out.Tracks.AddDefaulted_GetRef();
                    if (!Track(Item) || Bones.Contains(Item.Bone)) return false;
                    Bones.Add(Item.Bone);
                    return true;
                });
            }
            if (Key==TEXT("provenance")) return Object([&](const FString& Field)
            {
                if (Field==TEXT("source_bundle_sha256")) return String(Out.SourceBundleSha256);
                if (Field==TEXT("source_path_id")) return String(Out.SourcePathId);
                return Annotation();
            });
            if (Key==TEXT("relative_source_pose_only"))
            {
                if (Token!=EJsonNotation::Boolean) return false;
                Out.bRelativePoseOnly=Reader->GetValueAsBoolean();
                return true;
            }
            if (Key==TEXT("source_data_complete"))
            {
                if (Token!=EJsonNotation::Boolean) return false;
                bIncomplete=!Reader->GetValueAsBoolean();
                return true;
            }
            if (Key==TEXT("source_fields_originally_absent"))
            {
                bDeclaredAbsence=true;
                return Array([&]
                {
                    FString ChannelName;
                    if (!String(ChannelName) || Absent.Contains(ChannelName) ||
                        (ChannelName!=TEXT("translation") && ChannelName!=TEXT("scale"))) return false;
                    Absent.Add(ChannelName);
                    return true;
                });
            }
            return Annotation();
        }) || Reader->ReadNext(Token) || !Reader->GetErrorMessage().IsEmpty() || (Cancel && *Cancel) ||
            Schema!=TEXT("noworld.shared_reference_motion.v1") || Basis!=TEXT("koikatsu.native_original.reference_delta.v1") ||
            Id.IsEmpty() || Id.Len()>=NAME_SIZE || Id!=Id.TrimStartAndEnd() || FName(*Id).IsNone() ||
            Rate<=0 || static_cast<float>(Rate)<=0 || Duration<0 || Frames<1 || Frames>1000000 ||
            FMath::FloorToDouble(Frames)!=Frames || Out.Tracks.IsEmpty()) return false;
        const bool bCalibrated=FOGSharedPacket::IsBundleKey(Id);
        if (bCalibrated && (!FOGSharedPacket::MatchesSource(Id,Out.SourceBundleSha256,Out.SourcePathId) ||
            !Out.bRelativePoseOnly || !bIncomplete || !bDeclaredAbsence ||
            FMath::Abs((Frames-1.)/Rate-Duration)>1./Rate+1.e-6)) return false;
        Out.Id=FName(*Id); Out.Frames=static_cast<int32>(Frames);
        Out.Rate=static_cast<float>(Rate); Out.Duration=static_cast<float>(Duration);
        bool bTranslations=false,bScales=false;
        for (const auto& Item:Out.Tracks)
        {
            if (((bCalibrated || !Item.Rotations.IsEmpty()) && Item.Rotations.Num()!=Out.Frames) ||
                (!Item.Translations.IsEmpty() && Item.Translations.Num()!=Out.Frames) ||
                (!Item.Scales.IsEmpty() && Item.Scales.Num()!=Out.Frames)) return false;
            bTranslations|=!Item.Translations.IsEmpty(); bScales|=!Item.Scales.IsEmpty();
            Out.ResidentBytes+=Item.Aliases.GetAllocatedSize()+Item.Rotations.GetAllocatedSize()+
                Item.Translations.GetAllocatedSize()+Item.Scales.GetAllocatedSize();
        }
        return !bDeclaredAbsence || (Absent.Contains(TEXT("translation"))!=bTranslations &&
            Absent.Contains(TEXT("scale"))!=bScales);
    }
};
}

TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe> FOGSharedPacket::Decode(
    TConstArrayView<uint8> Bytes,FString& Error,const FThreadSafeBool* Cancel)
{
    Error.Reset();
    int64 Working=0;
    if ((Cancel && *Cancel) || !FOGSharedPacket().Measure(Bytes.GetData(),Bytes.Num(),Working,Error)) return nullptr;
    auto U32=[Bytes](int32 At)
    {
        return uint32(Bytes[At]) | uint32(Bytes[At+1])<<8 | uint32(Bytes[At+2])<<16 | uint32(Bytes[At+3])<<24;
    };
    const int32 Length=static_cast<int32>(U32(8));
    TArray<uint8> Plain; Plain.SetNumUninitialized(Length);
    if (!FCompression::UncompressMemory(NAME_Zlib,Plain.GetData(),Length,Bytes.GetData()+16,Bytes.Num()-16) ||
        FCrc::MemCrc32(Plain.GetData(),Plain.Num())!=U32(12))
    { Error=TEXT("Original motion packet failed decompression or checksum verification."); return nullptr; }
    if (Cancel && *Cancel) return nullptr;
    auto Clip=MakeShared<FOGReferenceMotionClip,ESPMode::ThreadSafe>();
    FSHAHash PayloadHash;
    FSHA1::HashBuffer(Plain.GetData(),Plain.Num(),PayloadHash.Hash);
    Clip->PayloadDigest=PayloadHash.ToString();
    FString Json;
    {
        FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Plain.GetData()),Plain.Num());
        Json=FString(Text.Length(),Text.Get());
    }
    Plain.Empty();
    if (!FOriginalPacketReader(Json,Cancel).Read(*Clip))
    { Error=TEXT("Original motion has invalid calibration, timing, provenance or sampled channels."); return nullptr; }
    Clip->ResidentBytes+=sizeof(FOGReferenceMotionClip)+Clip->Tracks.GetAllocatedSize()+
        Clip->PayloadDigest.GetAllocatedSize()+Clip->SourceBundleSha256.GetAllocatedSize()+Clip->SourcePathId.GetAllocatedSize();
    return Clip;
}
