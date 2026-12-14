#include "Animation/OGSharedReferenceMotion.h"
#include "Content/OGDefinitionLibrary.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/Skeleton.h"
#include "UObject/StrongObjectPtr.h"
#include "Dom/JsonObject.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Compression.h"
#include "Misc/Crc.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool Fail(FString& Error, const TCHAR* Message) { Error = Message; return false; }
FString LibraryRoot() { return FPaths::ProjectContentDir() / TEXT("NoWorld/Animation/SharedSource"); }
bool EmbeddedFile(FOGOptionalPackageHost* Host,const FString& File,FString& Error)
{
    const auto Source=FOGDefinitionConsumerLease::ForCatalogSource(Host,FOGContentId(),Error);
    return Source && Source->ValidateContentFile(File,false,Error);
}
struct FCachedReference
{
    TSharedPtr<const FOGReferenceMotionClip, ESPMode::ThreadSafe> Clip;
    uint64 Used = 0;
};
struct FReferenceRegistry
{
    bool bLoaded = false;
    bool bAttempted = false;
    int64 DefinitionRevision = -1;
    TWeakObjectPtr<UOGDefinitionLibrary> DefinitionOwner;
    const FOGOptionalPackageHost* SourceHost=nullptr; // Cache discriminator only; never dereferenced.
    uint64 Clock = 0;
    uint64 SourceRevision = 0;
    TMap<FName, FString> Paths;
    TMap<FName, FOGContentId> ClipOwners;
    TArray<FOGSharedMotionEntry> Routes;
    TMap<FName, TSet<FName>> Aliases;
    TMap<FName, FCachedReference> Cache;
    FString CalibrationPath;
    TSharedPtr<const FOGReferenceCalibrationBasis, ESPMode::ThreadSafe> Calibration;
    bool Read(const FString& Text,FString& Error)
    {
        TSharedPtr<FJsonObject> Root;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
            return Fail(Error,TEXT("Original source manifest is not a complete JSON object."));
        FString Schema;
        if (!Root->TryGetStringField(TEXT("schema"), Schema) || Schema != TEXT("noworld.shared_reference_library.v1"))
            return Fail(Error,TEXT("Original source manifest schema differs."));
        FString Basis;
        if (!Root->TryGetStringField(TEXT("calibration_basis"), Basis) ||
            Basis != TEXT("koikatsu.native_original.reference_delta.v1") ||
            !Root->TryGetStringField(TEXT("calibration_skeleton"), CalibrationPath) ||
            !CalibrationPath.StartsWith(TEXT("/Game/")) || CalibrationPath.Contains(TEXT("..")))
            return Fail(Error,TEXT("Original source calibration contract is absent or invalid."));
        const TArray<TSharedPtr<FJsonValue>>* Clips = nullptr;
        if (!Root->TryGetArrayField(TEXT("clips"), Clips)) return Fail(Error,TEXT("Original source manifest has no clip array."));
        for (const auto& Value : *Clips)
        {
            const auto Object = Value.IsValid() ? Value->AsObject() : nullptr;
            FString Id, Path;
            if (!Object || !Object->TryGetStringField(TEXT("id"), Id) || !Object->TryGetStringField(TEXT("path"), Path) ||
                Id.IsEmpty() || !Path.StartsWith(TEXT("Clips/")) || Path.Contains(TEXT("..")) ||
                Path.Contains(TEXT(":")) || Path.Contains(TEXT("\\")) || !Path.EndsWith(TEXT(".nwmotion")))
                return Fail(Error,TEXT("Original source clip identity/path is invalid."));
            const FName Key(*Id);
            if (Paths.Contains(Key)) return Fail(Error,TEXT("Original source clip identity is duplicated across installed catalogs."));
            Paths.Add(Key, Path);
        }
        const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
        if (!Root->TryGetArrayField(TEXT("routes"), Values)) return Fail(Error,TEXT("Original source manifest has no route array."));
        for (const auto& Value : *Values)
        {
            const auto O = Value.IsValid() ? Value->AsObject() : nullptr;
            if (!O) return Fail(Error,TEXT("Original source route is not an object."));
            auto Name = [&O](const TCHAR* Key) { FString V; O->TryGetStringField(Key, V); return FName(*V); };
            FOGSharedMotionEntry E;
            E.SourceClipId = Name(TEXT("clip")); E.MotionId = E.SourceClipId;
            O->TryGetStringField(TEXT("source_hash"),E.SourceObjectHash);
            O->TryGetStringField(TEXT("source_bundle"),E.SourceUnityBundle);
            const FName LegacyId = Name(TEXT("legacy_source_id"));
            E.GameplayAction = Name(TEXT("action")); E.GameplayContext = Name(TEXT("context"));
            E.CompatibleRigProfile = Name(TEXT("rig")); E.AnatomyProfile = Name(TEXT("anatomy"));
            E.AuthoredSceneId = Name(TEXT("scene_id")); E.SceneRole = Name(TEXT("scene_role"));
            O->TryGetBoolField(TEXT("approved_legacy"), E.bApprovedForGameplay);
            O->TryGetBoolField(TEXT("loop"), E.bLoop);
            O->TryGetBoolField(TEXT("natural_completion_contact"), E.bNaturalCompletionContact);
            O->TryGetBoolField(TEXT("root_motion"), E.bUsesRootMotion);
            O->TryGetBoolField(TEXT("mature_content"), E.bContainsMatureContent);
            E.ContactNotify=Name(TEXT("contact_notify"));
            double Contact=-1;
            if (O->TryGetNumberField(TEXT("contact_seconds"), Contact) && FMath::IsFinite(Contact) && Contact>=0 && Contact<=MAX_flt)
                E.ContactSeconds=static_cast<float>(Contact);
            double Count = 1, Rate = 1, Priority = 0;
            O->TryGetNumberField(TEXT("participants"), Count); O->TryGetNumberField(TEXT("play_rate"), Rate);
            O->TryGetNumberField(TEXT("priority"), Priority);
            if (!Paths.Contains(E.SourceClipId) || E.GameplayAction.IsNone() || E.GameplayContext.IsNone() ||
                !FMath::IsFinite(Count) || Count < 1 || Count > MAX_int32 || FMath::FloorToDouble(Count) != Count ||
                !FMath::IsFinite(Rate) || Rate <= 0 || Rate > MAX_flt ||
                !FMath::IsFinite(Priority) || Priority < MIN_int32 || Priority > MAX_int32 || FMath::FloorToDouble(Priority)!=Priority)
                return Fail(Error,TEXT("Original source route has a missing clip/action/context or invalid source timing."));
            E.RequiredParticipants = static_cast<int32>(Count); E.PlayRate = static_cast<float>(Rate);
            double TravelSpeed=0;
            if (O->HasField(TEXT("movement_speed_cm_per_second")) &&
                (!O->TryGetNumberField(TEXT("movement_speed_cm_per_second"),TravelSpeed) ||
                 !FMath::IsFinite(TravelSpeed) || TravelSpeed<0 || TravelSpeed>MAX_flt))
                return Fail(Error,TEXT("Declared source travel speed must retain its actual finite nonnegative measurement."));
            E.MovementSpeedCmPerSecond=static_cast<float>(TravelSpeed);
            E.Priority = static_cast<int32>(Priority);
            if ((E.RequiredParticipants>1 && (E.AuthoredSceneId.IsNone() || E.SceneRole.IsNone())) ||
                (E.RequiredParticipants==1 && !E.SceneRole.IsNone()))
                return Fail(Error,TEXT("Original scene routes require their actual grouped source identity and roles."));
            const TArray<TSharedPtr<FJsonValue>>* Caps = nullptr;
            if (O->TryGetArrayField(TEXT("capabilities"), Caps)) for (const auto& Cap : *Caps)
                if (Cap.IsValid() && Cap->Type == EJson::String) E.RequiredCapabilities.Add(FName(*Cap->AsString()));
            const TArray<TSharedPtr<FJsonValue>>* Morphs=nullptr;
            if (O->TryGetArrayField(TEXT("morph_tracks"),Morphs)) for (const auto& MorphValue:*Morphs)
            {
                const auto Morph=MorphValue.IsValid()?MorphValue->AsObject():nullptr;
                if (!Morph) continue;
                FString Layer,MorphName;
                if (!Morph->TryGetStringField(TEXT("layer"),Layer) || Layer.IsEmpty() ||
                    !Morph->TryGetStringField(TEXT("morph"),MorphName) || MorphName.IsEmpty()) continue;
                FOGSharedMorphTrack Track; Track.Layer=FName(*Layer); Track.Morph=FName(*MorphName);
                const TArray<TSharedPtr<FJsonValue>>* Keys=nullptr;
                if (!Morph->TryGetArrayField(TEXT("keys"),Keys)) continue;
                double Previous=-1; bool Valid=true;
                for (const auto& KeyValue:*Keys)
                {
                    const auto Key=KeyValue.IsValid()?KeyValue->AsObject():nullptr;
                    double Time=0,Weight=0;
                    if (!Key || !Key->TryGetNumberField(TEXT("time"),Time) ||
                        !Key->TryGetNumberField(TEXT("weight"),Weight) ||
                        !FMath::IsFinite(Time) || !FMath::IsFinite(Weight) ||
                        Time<0 || Time<=Previous || Time>MAX_flt)
                    { Valid=false; break; }
                    FOGSharedMorphKey Frame; Frame.TimeSeconds=static_cast<float>(Time);
                    Frame.Weight=FMath::Clamp(static_cast<float>(Weight),-1.f,1.f);
                    Track.Keys.Add(Frame); Previous=Time;
                }
                if (Valid && !Track.Keys.IsEmpty()) E.MorphTracks.Add(MoveTemp(Track));
            }
            if (!LegacyId.IsNone()) Aliases.FindOrAdd(LegacyId).Add(E.SourceClipId);
            Routes.Add(MoveTemp(E));
        }
        struct FSceneRoles { int32 Count=0; TSet<FName> Roles; };
        TMap<FString,FSceneRoles> Scenes;
        for (const auto& Route:Routes) if (Route.RequiredParticipants>1)
        {
            FString Key;
            for (FName Part:{Route.AuthoredSceneId,Route.GameplayAction,Route.GameplayContext})
            { const auto Text=Part.ToString(); Key+=LexToString(Text.Len())+TEXT(":")+Text; }
            auto& Group=Scenes.FindOrAdd(Key);
            if (Group.Count && Group.Count!=Route.RequiredParticipants)
                return Fail(Error,TEXT("Original scene participant counts disagree across source roles."));
            Group.Count=Route.RequiredParticipants; Group.Roles.Add(Route.SceneRole);
        }
        for (const auto& Scene:Scenes) if (Scene.Value.Roles.Num()!=Scene.Value.Count)
            return Fail(Error,TEXT("Original synchronized scene is missing one or more genuine participant tracks."));
        return true;
    }
    bool BindOrigins(const FString& Base,const TArray<FOGPublishedCatalogFragment>& Fragments,FString& Error)
    {
        ClipOwners.Reset(); int32 NextRoute=0;
        const auto Bind=[&](const FString& Json,const FOGContentId& Owner)
        {
            TSharedPtr<FJsonObject> Root; const TArray<TSharedPtr<FJsonValue>>* Clips=nullptr;
            const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root ||
                !Root->TryGetArrayField(TEXT("clips"),Clips) || !Root->TryGetArrayField(TEXT("routes"),Rows)) return false;
            for (const auto& V:*Clips)
            {
                const auto O=V.IsValid()?V->AsObject():nullptr; FString Id,Path;
                if (!O || !O->TryGetStringField(TEXT("id"),Id) || !O->TryGetStringField(TEXT("path"),Path)) return false;
                const FName Key(*Id); const auto* Expected=Paths.Find(Key);
                if (!Expected || *Expected!=Path || ClipOwners.Contains(Key)) return false;
                ClipOwners.Add(Key,Owner);
            }
            for (const auto& V:*Rows)
            {
                const auto O=V.IsValid()?V->AsObject():nullptr; FString Id;
                if (!O || !O->TryGetStringField(TEXT("clip"),Id) || !Routes.IsValidIndex(NextRoute) ||
                    Routes[NextRoute].SourceClipId!=FName(*Id)) return false;
                Routes[NextRoute++].SourceCatalogOwner=Owner;
            }
            return true;
        };
        if (!Bind(Base,FOGContentId())) return Fail(Error,TEXT("Base source-motion provenance mismatch."));
        for (const auto& Fragment:Fragments)
            if (!Bind(Fragment.Json,Fragment.Owner)) return Fail(Error,TEXT("Published source-motion provenance mismatch."));
        return (ClipOwners.Num()==Paths.Num() && NextRoute==Routes.Num()) ||
            Fail(Error,TEXT("Incomplete source-motion provenance."));
    }
    void Ensure(FOGOptionalPackageHost* Host)
    {
        const FString BaseFile=LibraryRoot()/TEXT("SharedReferenceLibrary.json");
        FString Base,Text,Error;
        if (SourceHost!=Host)
        {
            // Do not reuse a hostless or previous native authority's raw bank.
            SourceHost=Host;
            bAttempted=false;
            Calibration.Reset();
        }
        if (!EmbeddedFile(Host,BaseFile,Error))
        {
            if (bAttempted || bLoaded) ++SourceRevision;
            bAttempted=false; bLoaded=false;
            Paths.Reset(); ClipOwners.Reset(); Routes.Reset(); Aliases.Reset(); Cache.Reset(); Calibration.Reset();
            return;
        }
        auto* Definitions=UOGDefinitionLibrary::Get();
        if (Definitions) Definitions->EnsureDiscovered();
        const int64 Revision=Definitions?Definitions->GetRevision():-1;
        if (bAttempted && DefinitionOwner.Get()==Definitions && DefinitionRevision==Revision) return;
        ++SourceRevision;
        bAttempted=true; DefinitionOwner=Definitions; DefinitionRevision=Revision;
        // Never keep a withdrawn declaration or a decoded same-path older revision.
        // Playing clips retain their own shared pointer and live closure.
        bLoaded=false; Paths.Reset(); ClipOwners.Reset(); Routes.Reset(); Aliases.Reset(); Cache.Reset();
        if (!FFileHelper::LoadFileToString(Base,*BaseFile)) return;
        if (!UOGDefinitionLibrary::LoadCatalog(TEXT("source_motion"),Base,Text,Error))
        { UE_LOG(LogTemp,Error,TEXT("Original source catalog could not compose: %s"),*Error); return; }
        TArray<FOGPublishedCatalogFragment> Fragments;
        if (Definitions) Definitions->ListPublishedCatalogFragments(TEXT("source_motion"),Fragments);
        FReferenceRegistry Candidate;
        if (!Candidate.Read(Text,Error) || !Candidate.BindOrigins(Base,Fragments,Error))
        { UE_LOG(LogTemp,Error,TEXT("Original source catalog admission failed: %s"),*Error); return; }
        if (!CalibrationPath.IsEmpty() && CalibrationPath!=Candidate.CalibrationPath)
        { UE_LOG(LogTemp,Error,TEXT("An active source library cannot replace its original calibration Skeleton.")); return; }
        Paths=MoveTemp(Candidate.Paths); ClipOwners=MoveTemp(Candidate.ClipOwners);
        Routes=MoveTemp(Candidate.Routes); Aliases=MoveTemp(Candidate.Aliases);
        CalibrationPath=MoveTemp(Candidate.CalibrationPath); bLoaded=true;
    }

};
FReferenceRegistry& Registry() { static FReferenceRegistry Value; return Value; }
bool BuildBasis(const FReferenceSkeleton& Ref, FOGReferenceCalibrationBasis& Out, FString& Error)
{
    if (!Ref.GetNum()) return Fail(Error, TEXT("Reference basis has no actual bones."));
    Out.Bones.Reset(); Out.Parents.Reset(); Out.ComponentRotations.Reset();
    for (int32 I=0; I<Ref.GetNum(); ++I)
    {
        const int32 Parent=Ref.GetParentIndex(I);
        const FQuat Rotation=Ref.GetRefBonePose()[I].GetRotation();
        if (Out.Bones.Contains(Ref.GetBoneName(I)) || Parent>=I ||
            Parent<INDEX_NONE || Rotation.ContainsNaN() || !Rotation.IsNormalized())
            return Fail(Error, TEXT("Actual reference basis is invalid."));
        Out.Bones.Add(Ref.GetBoneName(I),I); Out.Parents.Add(Parent);
        Out.ComponentRotations.Add((Parent==INDEX_NONE ? Rotation :
            Out.ComponentRotations[Parent]*Rotation).GetNormalized());
    }
    return true;
}
TSharedPtr<const FOGReferenceCalibrationBasis, ESPMode::ThreadSafe> CalibrationBasis(FString& Error,FOGOptionalPackageHost* Host)
{
    if (!IsInGameThread()) { Fail(Error,TEXT("Reference basis loads on the game thread.")); return nullptr; }
    auto& R=Registry(); R.Ensure(Host);
    const FString CalibrationFile=LibraryRoot()/TEXT("Calibration/KoikatsuOriginalReferenceV1.json");
    if (!R.bLoaded || !EmbeddedFile(Host,CalibrationFile,Error))
    { Fail(Error,TEXT("Independent original calibration has no embedded source authority.")); return nullptr; }
    if (R.Calibration) return R.Calibration;
    if (R.CalibrationPath.IsEmpty())
    { Fail(Error,TEXT("Recorded native source calibration is unavailable.")); return nullptr; }
    // The catalog's historical Skeleton identity is provenance, not a runtime asset dependency.
    // These rotations and hierarchy were extracted losslessly from the pinned original UE asset.
    FString Json;
    if (!FFileHelper::LoadFileToString(Json,*CalibrationFile))
    { Fail(Error,TEXT("Independent original source calibration data is not installed.")); return nullptr; }
    auto Basis=MakeShared<FOGReferenceCalibrationBasis,ESPMode::ThreadSafe>();
    if (!FOGSharedReferenceLibrary::DecodeCalibration(Json,R.CalibrationPath,*Basis,Error)) return nullptr;
    R.Calibration=Basis;
    return R.Calibration;
}
bool ScaleAxesMatch(const FQuat& Rotation)
{
    for (const FVector& Axis : {FVector::XAxisVector,FVector::YAxisVector,FVector::ZAxisVector})
    {
        const FVector Mapped=Rotation.RotateVector(Axis).GetAbs();
        if (FMath::Max3(Mapped.X,Mapped.Y,Mapped.Z)<1.-KINDA_SMALL_NUMBER) return false;
    }
    return true;
}
bool UniformScale(const FVector& Scale)
{
    return FMath::IsNearlyEqual(Scale.X,Scale.Y,KINDA_SMALL_NUMBER) &&
        FMath::IsNearlyEqual(Scale.X,Scale.Z,KINDA_SMALL_NUMBER);
}
bool VectorFrames(const TSharedPtr<FJsonObject>& Track, const TCHAR* Key, int32 Width, int32 Frames,
    TArray<TArray<double>>& Out, FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
    if (!Track->HasField(Key)) return true;
    if (!Track->TryGetArrayField(Key, Values) || Values->Num() != Frames)
        return Fail(Error, TEXT("Shared reference channel frame count mismatch."));
    Out.Reserve(Frames);
    for (const auto& Value : *Values)
    {
        if (!Value.IsValid() || Value->Type != EJson::Array || Value->AsArray().Num() != Width)
            return Fail(Error, TEXT("Shared reference channel width mismatch."));
        TArray<double> Row; Row.Reserve(Width);
        for (const auto& Axis : Value->AsArray())
        {
            double Number = 0;
            if (!Axis.IsValid() || !Axis->TryGetNumber(Number) || !FMath::IsFinite(Number) || FMath::Abs(Number) > MAX_flt)
                return Fail(Error, TEXT("Non-finite shared source channel."));
            Row.Add(Number);
        }
        Out.Add(MoveTemp(Row));
    }
    return true;
}
}

bool FOGSharedReferenceLibrary::DecodeCalibration(const FString& Json,const FString& ExpectedSource,
    FOGReferenceCalibrationBasis& Out,FString& Error)
{
    Error.Reset(); Out=FOGReferenceCalibrationBasis();
    TSharedPtr<FJsonObject> Root;
    FString Schema,Basis,Source,Blob;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root ||
        !Root->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.shared_reference_calibration.v1") ||
        !Root->TryGetStringField(TEXT("calibration_basis"),Basis) || Basis!=TEXT("koikatsu.native_original.reference_delta.v1") ||
        !Root->TryGetStringField(TEXT("source_skeleton"),Source) || Source!=ExpectedSource ||
        !Root->TryGetStringField(TEXT("source_git_blob"),Blob) || Blob.Len()!=40 ||
        !Root->TryGetArrayField(TEXT("bones"),Rows) || !Rows || Rows->IsEmpty())
        return Fail(Error,TEXT("Independent reference calibration provenance or schema differs."));
    for (TCHAR C:Blob) if (!FChar::IsHexDigit(C)) return Fail(Error,TEXT("Calibration source digest is invalid."));
    FOGReferenceCalibrationBasis Candidate;
    for (int32 I=0;I<Rows->Num();++I)
    {
        const auto Row=(*Rows)[I].IsValid()?(*Rows)[I]->AsObject():nullptr;
        FString Name; double ParentValue=0;
        const TArray<TSharedPtr<FJsonValue>>* Q=nullptr;
        if (!Row || !Row->TryGetStringField(TEXT("name"),Name) || Name.IsEmpty() ||
            !Row->TryGetNumberField(TEXT("parent"),ParentValue) || !FMath::IsFinite(ParentValue) ||
            FMath::FloorToDouble(ParentValue)!=ParentValue || ParentValue<INDEX_NONE || ParentValue>=I ||
            !Row->TryGetArrayField(TEXT("rotation"),Q) || !Q || Q->Num()!=4)
            return Fail(Error,TEXT("Independent calibration hierarchy is invalid."));
        const FName Bone(*Name); const int32 Parent=static_cast<int32>(ParentValue);
        if (Bone.IsNone() || Candidate.Bones.Contains(Bone)) return Fail(Error,TEXT("Duplicate calibration bone identity."));
        double A[4];
        for (int32 J=0;J<4;++J)
            if (!(*Q)[J].IsValid() || !(*Q)[J]->TryGetNumber(A[J]) || !FMath::IsFinite(A[J]))
                return Fail(Error,TEXT("Invalid calibration quaternion."));
        const FQuat Rotation(A[0],A[1],A[2],A[3]);
        if (Rotation.ContainsNaN() || !Rotation.IsNormalized()) return Fail(Error,TEXT("Nonunit calibration quaternion."));
        Candidate.Bones.Add(Bone,I); Candidate.Parents.Add(Parent);
        Candidate.ComponentRotations.Add((Parent==INDEX_NONE?Rotation:Candidate.ComponentRotations[Parent]*Rotation).GetNormalized());
    }
    Out=MoveTemp(Candidate); return true;
}

TSharedPtr<const FOGReferenceMotionClip, ESPMode::ThreadSafe> FOGSharedReferenceLibrary::Decode(
    const TArray<uint8>& Bytes, FString& Error)
{
    Error.Reset();
    const uint8 Magic[] = {'N','W','M','R','J','0','0','1'};
    if (Bytes.Num() < 17 || FMemory::Memcmp(Bytes.GetData(), Magic, 8) != 0)
    { Fail(Error, TEXT("Invalid shared reference motion header.")); return nullptr; }
    auto U32 = [&Bytes](int32 At)
    {
        return uint32(Bytes[At]) | uint32(Bytes[At+1]) << 8 | uint32(Bytes[At+2]) << 16 | uint32(Bytes[At+3]) << 24;
    };
    const uint32 Length = U32(8), Checksum = U32(12);
    if (!Length || Length > 64u * 1024 * 1024)
    { Fail(Error, TEXT("Shared reference motion exceeds the decoded clip budget.")); return nullptr; }
    TArray<uint8> Plain; Plain.SetNumUninitialized(Length);
    if (!FCompression::UncompressMemory(NAME_Zlib, Plain.GetData(), Length, Bytes.GetData()+16, Bytes.Num()-16) ||
        FCrc::MemCrc32(Plain.GetData(), Plain.Num()) != Checksum)
    { Fail(Error, TEXT("Shared reference motion failed integrity verification.")); return nullptr; }
    FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Plain.GetData()), Plain.Num());
    const FString Json(Text.Length(), Text.Get());
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid())
    { Fail(Error, TEXT("Shared reference motion JSON is invalid.")); return nullptr; }
    FString Schema, Id, Basis; double Rate = 0, Duration = 0, Count = 0;
    if (!Root->TryGetStringField(TEXT("schema"), Schema) || Schema != TEXT("noworld.shared_reference_motion.v1") ||
        !Root->TryGetStringField(TEXT("id"), Id) || Id.IsEmpty() ||
        !Root->TryGetStringField(TEXT("calibration_basis"), Basis) ||
        Basis != TEXT("koikatsu.native_original.reference_delta.v1") ||
        !Root->TryGetNumberField(TEXT("rate"), Rate) || !Root->TryGetNumberField(TEXT("duration"), Duration) ||
        !Root->TryGetNumberField(TEXT("frames"), Count) ||
        !FMath::IsFinite(Rate) || Rate <= 0 || Rate > MAX_flt ||
        !FMath::IsFinite(Duration) || Duration < 0 || Duration > MAX_flt ||
        !FMath::IsFinite(Count) || Count < 1 || Count > 1000000 || FMath::FloorToDouble(Count) != Count)
    { Fail(Error, TEXT("Shared reference motion identity or timing is invalid.")); return nullptr; }
    auto Clip = MakeShared<FOGReferenceMotionClip, ESPMode::ThreadSafe>();
    Clip->Id = FName(*Id); Clip->Rate = static_cast<float>(Rate); Clip->Duration = static_cast<float>(Duration);
    Clip->Frames = static_cast<int32>(Count);
    const TArray<TSharedPtr<FJsonValue>>* Tracks = nullptr;
    if (!Root->TryGetArrayField(TEXT("tracks"), Tracks) || Tracks->IsEmpty() || Tracks->Num() > 8192)
    { Fail(Error, TEXT("Shared reference motion needs actual source tracks.")); return nullptr; }
    TSet<FName> Names;
    for (const auto& Value : *Tracks)
    {
        const auto O = Value.IsValid() ? Value->AsObject() : nullptr;
        FString Bone, CalibrationBone;
        if (!O || !O->TryGetStringField(TEXT("bone"), Bone) || Bone.IsEmpty() || Names.Contains(FName(*Bone)) ||
            !O->TryGetStringField(TEXT("calibration_bone"), CalibrationBone) || CalibrationBone.IsEmpty())
        { Fail(Error, TEXT("Ambiguous source bone identity.")); return nullptr; }
        Names.Add(FName(*Bone));
        auto& Track = Clip->Tracks.AddDefaulted_GetRef(); Track.Bone = FName(*Bone);
        Track.CalibrationBone=FName(*CalibrationBone);
        const TArray<TSharedPtr<FJsonValue>>* Aliases = nullptr;
        if (O->TryGetArrayField(TEXT("aliases"), Aliases)) for (const auto& Alias : *Aliases)
            if (Alias.IsValid() && Alias->Type == EJson::String && !Alias->AsString().IsEmpty())
                Track.Aliases.AddUnique(FName(*Alias->AsString()));
        TArray<TArray<double>> Rotation, Translation, Scale;
        if (!VectorFrames(O, TEXT("rotations"), 4, Clip->Frames, Rotation, Error) ||
            !VectorFrames(O, TEXT("translations"), 3, Clip->Frames, Translation, Error) ||
            !VectorFrames(O, TEXT("scales"), 3, Clip->Frames, Scale, Error)) return nullptr;
        if (Rotation.IsEmpty() && Translation.IsEmpty() && Scale.IsEmpty())
        { Fail(Error, TEXT("Source track contains no sampled channels.")); return nullptr; }
        for (const auto& R : Rotation)
        {
            FQuat Q(R[0], R[1], R[2], R[3]);
            if (Q.SizeSquared() < SMALL_NUMBER || FMath::Abs(Q.SizeSquared()-1.) > .01)
            { Fail(Error, TEXT("Original quaternion delta is not normalized.")); return nullptr; }
            Track.Rotations.Add(Q.GetNormalized());
        }
        for (const auto& T : Translation) Track.Translations.Add(FVector(T[0],T[1],T[2]));
        for (const auto& S : Scale) Track.Scales.Add(FVector(S[0],S[1],S[2]));
        Clip->ResidentBytes += Track.Rotations.GetAllocatedSize() + Track.Translations.GetAllocatedSize() +
            Track.Scales.GetAllocatedSize() + Track.Aliases.GetAllocatedSize();
    }
    FSHAHash PayloadHash;
    FSHA1::HashBuffer(Plain.GetData(),Plain.Num(),PayloadHash.Hash);
    Clip->PayloadDigest=PayloadHash.ToString();
    Clip->ResidentBytes += Clip->Tracks.GetAllocatedSize()+Clip->PayloadDigest.GetAllocatedSize();
    return Clip;
}

FTransform FOGReferenceMotionClip::Sample(int32 Index, double Seconds) const
{
    if (!Tracks.IsValidIndex(Index) || !FMath::IsFinite(Seconds) || Frames < 1) return FTransform::Identity;
    const auto& Track = Tracks[Index];
    const double Time = FMath::Clamp(Seconds, 0., static_cast<double>(Duration));
    const double Frame = FMath::Clamp(Time * static_cast<double>(Rate), 0., static_cast<double>(Frames-1));
    const int32 A = FMath::FloorToInt(Frame);
    const int32 B = FMath::Min(A+1, Frames-1);
    const double Start = A / static_cast<double>(Rate);
    const double End = B == Frames-1 ? static_cast<double>(Duration) : B / static_cast<double>(Rate);
    const double Alpha = A == B || End <= Start ? 0 : FMath::Clamp((Time-Start)/(End-Start),0.,1.);
    const FQuat Q = Track.Rotations.IsEmpty() ? FQuat::Identity :
        FQuat::Slerp(Track.Rotations[A], Track.Rotations[B], Alpha).GetNormalized();
    const FVector T = Track.Translations.IsEmpty() ? FVector::ZeroVector :
        FMath::Lerp(Track.Translations[A],Track.Translations[B],Alpha);
    const FVector S = Track.Scales.IsEmpty() ? FVector::OneVector :
        FMath::Lerp(Track.Scales[A],Track.Scales[B],Alpha);
    return FTransform(Q,T,S);
}

bool FOGReferenceRigAdapter::Bind(USkeletalMeshComponent* Part, FString& Error)
{
    Mesh.Reset(); Bones.Reset(); ReferencePose.Reset(); Parents.Reset();
    ComponentRotations.Reset(); Calibration.Reset();
    USkeletalMesh* Asset=Part?Part->GetSkeletalMeshAsset():nullptr;
    if (!Asset || !Asset->GetSkeleton()) return Fail(Error,TEXT("Actual native rig is unavailable."));
    const auto& Ref=Asset->GetRefSkeleton();
    FOGReferenceCalibrationBasis Actual;
    if (!BuildBasis(Ref,Actual,Error)) return false;
    for (const auto& Pose:Ref.GetRefBonePose())
        if (Pose.ContainsNaN()) return Fail(Error,TEXT("Actual native reference pose is invalid."));
    Bones=MoveTemp(Actual.Bones); Parents=MoveTemp(Actual.Parents);
    ComponentRotations=MoveTemp(Actual.ComponentRotations);
    ReferencePose=Ref.GetRefBonePose(); Mesh=Asset;
    return true;
}
bool FOGReferenceRigAdapter::Map(const FOGReferenceMotionClip& Clip,const TMap<FName,FName>& Aliases,
    TArray<FOGReferenceBoneConnection>& Out,FString& Error,FOGOptionalPackageHost* Host,
    const TMap<FName,double>* SourceLengths,const TArray<FName>* ExcludedTracks) const
{
    Out.Reset();
    if (!Mesh.IsValid()) return Fail(Error,TEXT("Character rig adapter expired."));
    Calibration=CalibrationBasis(Error,Host);
    if (!Calibration) return false;
    TSet<int32> Used;
    for (const auto& Track:Clip.Tracks)
    {
        if (ExcludedTracks && ExcludedTracks->Contains(Track.Bone))
        {
            if (Aliases.Contains(Track.Bone) || (SourceLengths && SourceLengths->Contains(Track.Bone)))
            { Out.Reset(); return Fail(Error,TEXT("Excluded source track also has a native binding.")); }
            FOGReferenceBoneConnection Excluded; Excluded.bExcluded=true; Out.Add(Excluded); continue;
        }
        const int32* Canonical=Calibration->Bones.Find(Track.CalibrationBone);
        const FName* Explicit=Aliases.Find(Track.Bone);
        const int32* Target=Bones.Find(Explicit?*Explicit:Track.CalibrationBone);
        if (!Canonical || !Target || Used.Contains(*Target) ||
            !ComponentRotations.IsValidIndex(*Target) || !Parents.IsValidIndex(*Target))
        { Out.Reset(); return Fail(Error,TEXT("Rig needs a complete calibrated source-bone connection.")); }
        FOGReferenceBoneConnection Connection; Connection.Bone=*Target;
        Connection.RotationBasis=(ComponentRotations[*Target].Inverse()*
            Calibration->ComponentRotations[*Canonical]).GetNormalized();
        const int32 SourceParent=Calibration->Parents[*Canonical],TargetParent=Parents[*Target];
        const FQuat SourceParentRotation=SourceParent==INDEX_NONE?FQuat::Identity:
            Calibration->ComponentRotations[SourceParent];
        const FQuat TargetParentRotation=TargetParent==INDEX_NONE?FQuat::Identity:
            ComponentRotations[TargetParent];
        Connection.TranslationBasis=(TargetParentRotation.Inverse()*SourceParentRotation).GetNormalized();
        if (const double* Length=SourceLengths?SourceLengths->Find(Track.Bone):nullptr)
        {
            if (!Explicit || SourceParent==INDEX_NONE || TargetParent==INDEX_NONE || !ReferencePose.IsValidIndex(*Target) ||
                !FMath::IsFinite(*Length) || *Length<=SMALL_NUMBER)
            { Out.Reset(); return Fail(Error,TEXT("Proportional transfer requires explicit measured non-root joints.")); }
            const double TargetLength=ReferencePose[*Target].GetTranslation().Size();
            Connection.TranslationScale=TargetLength/(*Length);
            if (TargetLength<=SMALL_NUMBER || !FMath::IsFinite(Connection.TranslationScale) || Connection.TranslationScale<=0)
            { Out.Reset(); return Fail(Error,TEXT("A target segment cannot represent the measured source translation.")); }
        }
        Connection.bScaleAxesMatch=ScaleAxesMatch(Connection.RotationBasis);
        if (!Connection.bScaleAxesMatch)
            for (const FVector& Scale:Track.Scales) if (!UniformScale(Scale))
            { Out.Reset(); return Fail(Error,TEXT("Original nonuniform scale needs a shear-compatible native rig.")); }
        Used.Add(*Target); Out.Add(Connection);
    }
    // A genuinely independent appendage may have no channels in this clip.
    // Only explicit exclusions permit that rest pose; the composed controller
    // separately rejects any original track omitted by every part.
    if (Used.IsEmpty() && (!ExcludedTracks || Out.IsEmpty())) { Out.Reset(); return Fail(Error,TEXT("The native part has no mapped or explicitly excluded original tracks.")); }
    return true;
}
bool FOGReferenceRigAdapter::Evaluate(const FOGReferenceMotionClip& Clip,
    const TArray<FOGReferenceBoneConnection>& Connections,double Seconds,TArray<FTransform>& Out) const
{
    return Mesh.IsValid() && EvaluateMapped(Clip,Connections,ReferencePose,Seconds,Out);
}
bool FOGReferenceRigAdapter::EvaluateMapped(const FOGReferenceMotionClip& Clip,
    const TArray<FOGReferenceBoneConnection>& Connections,const TArray<FTransform>& Reference,double Seconds,TArray<FTransform>& Out)
{
    if (Reference.IsEmpty() || Connections.Num()!=Clip.Tracks.Num() || !FMath::IsFinite(Seconds)) return false;
    Out=Reference;
    for (int32 I=0; I<Connections.Num(); ++I)
    {
        const auto& Connection=Connections[I];
        if (Connection.bExcluded) { if (Connection.Bone!=INDEX_NONE) return false; continue; }
        if (!Out.IsValidIndex(Connection.Bone)) return false;
        FTransform& Pose=Out[Connection.Bone];
        const FTransform Delta=Clip.Sample(I,Seconds);
        const FQuat Rotation=Connection.RotationBasis*Delta.GetRotation()*Connection.RotationBasis.Inverse();
        Pose.SetRotation((Pose.GetRotation()*Rotation).GetNormalized());
        if (!FMath::IsFinite(Connection.TranslationScale) || Connection.TranslationScale<=0) return false;
        Pose.AddToTranslation(Connection.TranslationBasis.RotateVector(Delta.GetTranslation())*Connection.TranslationScale);
        if (!Pose.GetTranslation().IsFinite()) return false;
        const FVector SourceScale=Delta.GetScale3D();
        if (UniformScale(SourceScale)) Pose.SetScale3D(Pose.GetScale3D()*SourceScale);
        else
        {
            if (!Connection.bScaleAxesMatch) return false; // A TRS pose cannot represent arbitrary shear.
            const FVector Scale=Connection.RotationBasis.RotateVector(FVector::XAxisVector).GetAbs()*SourceScale.X+
                Connection.RotationBasis.RotateVector(FVector::YAxisVector).GetAbs()*SourceScale.Y+
                Connection.RotationBasis.RotateVector(FVector::ZAxisVector).GetAbs()*SourceScale.Z;
            Pose.SetScale3D(Pose.GetScale3D()*Scale);
        }
    }
    return true;
}

bool FOGSharedReferenceLibrary::ValidateManifestJson(const FString& Json,FString& Error,bool RequireInstalledPackets)
{
    Error.Reset(); FReferenceRegistry Candidate;
    if (!Candidate.Read(Json,Error)) return false;
    if (RequireInstalledPackets) for (const auto& Pair:Candidate.Paths)
        if (!FPlatformFileManager::Get().GetPlatformFile().FileExists(*(LibraryRoot()/Pair.Value)))
        { Error=TEXT("Original source packet is not installed: ")+Pair.Key.ToString(); return false; }
    return true;
}
void FOGSharedReferenceLibrary::RefreshInstalledSources(FOGOptionalPackageHost* Host)
{
    check(IsInGameThread()); auto& R=Registry(); R.bAttempted=false; R.Ensure(Host);
}
uint64 FOGSharedReferenceLibrary::GetSourceRevision(FOGOptionalPackageHost* Host)
{
    check(IsInGameThread()); auto& R=Registry(); R.Ensure(Host); return R.SourceRevision;
}
TSharedPtr<const FOGReferenceMotionClip, ESPMode::ThreadSafe> FOGSharedReferenceLibrary::Load(FName Id, FString& Error,
    FOGOptionalPackageHost* Host,TUniquePtr<FOGDefinitionConsumerLease>* OutLease)
{
    if (OutLease) OutLease->Reset();
    if (!IsInGameThread()) { Fail(Error,TEXT("Shared asset loading requires the game thread.")); return nullptr; }
    auto& R = Registry(); R.Ensure(Host);
    Id = CanonicalId(Id,Host);
    const FString* Path = R.Paths.Find(Id);
    const auto* Owner=R.ClipOwners.Find(Id);
    if (!Path || !Owner) { Fail(Error,TEXT("Original shared motion is not installed.")); return nullptr; }
    const bool bExternal=Owner->IsValid();
    if (bExternal && !OutLease)
    { Fail(Error,TEXT("External source motion requires a retained consumer lease.")); return nullptr; }
    const FString FullPath=LibraryRoot()/ *Path;
    auto Lease=FOGDefinitionConsumerLease::ForCatalogSource(Host,*Owner,Error);
    if (!Lease || !Lease->ValidateContentFile(FullPath,bExternal,Error)) return nullptr;
    if (auto* Cached = R.Cache.Find(Id))
    { Cached->Used = ++R.Clock; if (OutLease) *OutLease=MoveTemp(Lease); return Cached->Clip; }
    TArray<uint8> Bytes;
    if (!FFileHelper::LoadFileToArray(Bytes, *FullPath))
    { Fail(Error,TEXT("Shared source file is unavailable offline.")); return nullptr; }
    auto Clip = Decode(Bytes,Error);
    if (!Clip || Clip->Id!=Id) { if (Error.IsEmpty()) Fail(Error,TEXT("Shared file identity mismatch.")); return nullptr; }
    FCachedReference Item; Item.Clip=Clip; Item.Used=++R.Clock; R.Cache.Add(Id,MoveTemp(Item));
    TrimCache();
    if (OutLease) *OutLease=MoveTemp(Lease);
    return Clip;
}
void FOGSharedReferenceLibrary::TrimCache(int64 Budget)
{
    check(IsInGameThread());
    auto& R=Registry(); int64 Total=0;
    for (const auto& Pair:R.Cache) Total+=Pair.Value.Clip->ResidentBytes;
    while (Total>FMath::Max(int64(0),Budget))
    {
        FName Oldest; uint64 Used=MAX_uint64;
        for (const auto& Pair:R.Cache) if (Pair.Value.Clip.IsUnique() && Pair.Value.Used<Used)
        { Oldest=Pair.Key; Used=Pair.Value.Used; }
        if (Oldest.IsNone()) break; // Playing clips remain resident.
        Total-=R.Cache[Oldest].Clip->ResidentBytes; R.Cache.Remove(Oldest);
    }
}
FName FOGSharedReferenceLibrary::CanonicalId(FName Id,FOGOptionalPackageHost* Host)
{
    if (!IsInGameThread()) return NAME_None;
    auto& R=Registry(); R.Ensure(Host);
    if (R.Paths.Contains(Id)) return Id;
    if (const auto* Choices=R.Aliases.Find(Id); Choices && Choices->Num()==1)
        for (FName Choice:*Choices) return Choice;
    return NAME_None; // Ambiguous historical IDs never select an arbitrary original.
}
TArray<FName> FOGSharedReferenceLibrary::GetClipIds(FOGOptionalPackageHost* Host)
{
    check(IsInGameThread()); auto& R=Registry(); R.Ensure(Host);
    TArray<FName> Ids; R.Paths.GetKeys(Ids); Ids.Sort(FNameLexicalLess()); return Ids;
}
TArray<FOGSharedMotionEntry> FOGSharedReferenceLibrary::Find(FName Action,FName Context,FName Rig,FName Anatomy,
    const TArray<FName>& Capabilities,int32 Count,FName Role,FOGOptionalPackageHost* Host)
{
    TArray<FOGSharedMotionEntry> Out;
    if (!IsInGameThread() || Action.IsNone() || Context.IsNone() || Rig.IsNone() || Count<1) return Out;
    auto& R=Registry(); R.Ensure(Host);
    for (const auto& E:R.Routes)
    {
        if (E.GameplayAction!=Action || E.GameplayContext!=Context ||
            E.CompatibleRigProfile!=Rig || (!E.AnatomyProfile.IsNone() && E.AnatomyProfile!=Anatomy) ||
            E.RequiredParticipants!=Count ||
            (Count>1 ? (Role.IsNone() || E.SceneRole!=Role || E.AuthoredSceneId.IsNone()) : !E.SceneRole.IsNone())) continue;
        bool Missing=false; for (FName Required:E.RequiredCapabilities) if (!Capabilities.Contains(Required)) { Missing=true; break; }
        if (!Missing) Out.Add(E);
    }
    Out.Sort([](const FOGSharedMotionEntry& A,const FOGSharedMotionEntry& B)
    { return A.Priority==B.Priority ? A.SourceClipId.LexicalLess(B.SourceClipId) : A.Priority>B.Priority; });
    return Out;
}
