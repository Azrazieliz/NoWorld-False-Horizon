#include "Animation/OGSharedReferenceMotion.h"
#include "Animation/OGSharedPacket.h"
#include "Content/OGDefinitionLibrary.h"
#include "Runtime/OGGameCoreSubsystem.h"

#include "Async/Async.h"
#include "Async/AsyncFileHandle.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/Skeleton.h"
#include "UObject/StrongObjectPtr.h"
#include "Dom/JsonObject.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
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
struct FOriginalWorkingSet
{
    explicit FOriginalWorkingSet(int64 InBytes):Bytes(InBytes) {}
    const int64 Bytes;
};
using FWorkingSetPtr=TSharedPtr<const FOriginalWorkingSet,ESPMode::ThreadSafe>;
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
    TMap<FName, FOGSharedPacket> Deliveries;
    TMap<FName, FOGContentId> ClipOwners;
    TArray<FOGSharedMotionEntry> Routes;
    TMap<FName, TSet<FName>> Aliases;
    TMap<FName, FCachedReference> Cache;
    TMap<FName,TWeakPtr<FOGSharedReferenceStream>> Streams;
    uint64 ColdFrame=MAX_uint64;
    // Workers completing after withdrawal still own their native bytes. Weak
    // accounting survives source revision changes without extending a lease.
    TArray<TWeakPtr<const FOriginalWorkingSet,ESPMode::ThreadSafe>> Staging;
    int64 Outstanding()
    {
        int64 Total=0;
        for (int32 I=Staging.Num()-1;I>=0;--I)
            if (const auto Reservation=Staging[I].Pin()) Total+=Reservation->Bytes;
            else Staging.RemoveAtSwap(I);
        return Total;
    }
    FString CalibrationPath;
    TSharedPtr<const FOGReferenceCalibrationBasis, ESPMode::ThreadSafe> Calibration;
    bool Read(const FString& Text,FString& Error)
    {
        TSharedPtr<FJsonObject> Root;
        if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error)) return false;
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
        TSet<FString> AssignedPaths;
        for (const auto& Value : *Clips)
        {
            const auto Object = Value && Value->Type==EJson::Object ? Value->AsObject() : nullptr;
            if (!Object) return Fail(Error,TEXT("Original source clip is not an object."));
            FOGSharedPacket Delivery;
            if (!Delivery.Read(*Object,Error)) return false;
            const FName Key(*Delivery.Key);
            const FString Folded=Delivery.Relative.ToLower();
            if (Paths.Contains(Key) || AssignedPaths.Contains(Folded))
                return Fail(Error,TEXT("Original source clip identity or physical path is duplicated across installed catalogs."));
            Paths.Add(Key,Delivery.Relative);
            AssignedPaths.Add(Folded);
            Deliveries.Add(Key,MoveTemp(Delivery));
        }
        const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
        if (!Root->TryGetArrayField(TEXT("routes"), Values)) return Fail(Error,TEXT("Original source manifest has no route array."));
        for (const auto& Value : *Values)
        {
            const auto O=Value && Value->Type==EJson::Object ? Value->AsObject() : nullptr;
            if (!O) return Fail(Error,TEXT("Original source route is not an object."));
            bool bValidNames=true;
            auto Name=[&](const TCHAR* Key)
            {
                if (!O->HasField(Key)) return FName();
                FString V;
                if (!O->HasTypedField<EJson::String>(Key) || !O->TryGetStringField(Key,V) ||
                    V.Len()>=NAME_SIZE || V!=V.TrimStartAndEnd() || (!V.IsEmpty() && FName(*V).IsNone()))
                { bValidNames=false; return FName(); }
                return FName(*V);
            };
            for (const TCHAR* Field:{TEXT("approved_legacy"),TEXT("loop"),TEXT("natural_completion_contact"),
                TEXT("root_motion"),TEXT("mature_content"),TEXT("adult_restricted")})
                if (O->HasField(Field) && !O->HasTypedField<EJson::Boolean>(Field))
                    return Fail(Error,TEXT("Source route flag has a non-Boolean value."));
            for (const TCHAR* Field:{TEXT("participants"),TEXT("priority"),TEXT("play_rate"),TEXT("contact_seconds"),
                TEXT("movement_speed_cm_per_second")})
                if (O->HasField(Field) && !O->HasTypedField<EJson::Number>(Field))
                    return Fail(Error,TEXT("Source route timing or count has a non-numeric value."));
            for (const TCHAR* Field:{TEXT("source_hash"),TEXT("source_bundle")})
                if (O->HasField(Field) && !O->HasTypedField<EJson::String>(Field))
                    return Fail(Error,TEXT("Source route provenance must retain its original text."));
            for (const TCHAR* Field:{TEXT("capabilities"),TEXT("morph_tracks")})
                if (O->HasField(Field) && !O->HasTypedField<EJson::Array>(Field))
                    return Fail(Error,TEXT("Invalid source capability or morph list."));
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
            bool bRestricted=false;
            O->TryGetBoolField(TEXT("adult_restricted"),bRestricted);
            O->TryGetBoolField(TEXT("mature_content"), E.bContainsMatureContent);
            E.bContainsMatureContent|=bRestricted;
            E.ContactNotify=Name(TEXT("contact_notify"));
            double Contact=-1;
            const auto* Delivery=Deliveries.Find(E.SourceClipId);
            if (O->HasField(TEXT("contact_seconds")))
            {
                if (!O->TryGetNumberField(TEXT("contact_seconds"),Contact) || !FMath::IsFinite(Contact) ||
                    Contact<0 || Contact>MAX_flt || (Delivery && Delivery->Rate>0 && static_cast<float>(Contact)>Delivery->Duration))
                    return Fail(Error,TEXT("An original contact instant must belong to the measured clip."));
                E.ContactSeconds=static_cast<float>(Contact);
            }
            double Count = 1, Rate = 1, Priority = 0;
            O->TryGetNumberField(TEXT("participants"), Count); O->TryGetNumberField(TEXT("play_rate"), Rate);
            O->TryGetNumberField(TEXT("priority"), Priority);
            if (!bValidNames || !Delivery || E.CompatibleRigProfile.IsNone() ||
                E.GameplayAction.IsNone() || E.GameplayContext.IsNone() ||
                !FMath::IsFinite(Count) || Count < 1 || Count > MAX_int32 || FMath::FloorToDouble(Count) != Count ||
                !FMath::IsFinite(Rate) || Rate <= 0 || Rate > MAX_flt || static_cast<float>(Rate)<=0 ||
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
            {
                const FString Token=Cap && Cap->Type==EJson::String ? Cap->AsString() : FString();
                if (Token.IsEmpty() || Token.Len()>=NAME_SIZE || Token!=Token.TrimStartAndEnd() ||
                    FName(*Token).IsNone() || E.RequiredCapabilities.Contains(FName(*Token)))
                    return Fail(Error,TEXT("Original route capability is missing, invalid or duplicated."));
                E.RequiredCapabilities.Add(FName(*Token));
            }
            const TArray<TSharedPtr<FJsonValue>>* Morphs=nullptr;
            if (O->TryGetArrayField(TEXT("morph_tracks"),Morphs)) for (const auto& MorphValue:*Morphs)
            {
                const auto Morph=MorphValue && MorphValue->Type==EJson::Object ? MorphValue->AsObject() : nullptr;
                FString Layer,MorphName;
                if (!Morph || !Morph->HasTypedField<EJson::String>(TEXT("layer")) ||
                    !Morph->HasTypedField<EJson::String>(TEXT("morph")) ||
                    !Morph->TryGetStringField(TEXT("layer"),Layer) || Layer.Len()>=NAME_SIZE || Layer!=Layer.TrimStartAndEnd() ||
                    !Morph->TryGetStringField(TEXT("morph"),MorphName) || MorphName.Len()>=NAME_SIZE ||
                    MorphName!=MorphName.TrimStartAndEnd() || FName(*Layer).IsNone() || FName(*MorphName).IsNone())
                    return Fail(Error,TEXT("Source morph layer or target identity is missing."));
                FOGSharedMorphTrack Track; Track.Layer=FName(*Layer); Track.Morph=FName(*MorphName);
                for (const auto& Prev:E.MorphTracks)
                    if (Prev.Layer==Track.Layer && Prev.Morph==Track.Morph)
                        return Fail(Error,TEXT("An original morph target is duplicated in the same layer."));
                const TArray<TSharedPtr<FJsonValue>>* Keys=nullptr;
                if (!Morph->TryGetArrayField(TEXT("keys"),Keys) || Keys->IsEmpty())
                    return Fail(Error,TEXT("A source morph requires its original samples."));
                float Previous=-1;
                for (const auto& KeyValue:*Keys)
                {
                    const auto Key=KeyValue && KeyValue->Type==EJson::Object ? KeyValue->AsObject() : nullptr;
                    double Time=0,Weight=0;
                    if (!Key || !Key->HasTypedField<EJson::Number>(TEXT("time")) || !Key->TryGetNumberField(TEXT("time"),Time) ||
                        !Key->HasTypedField<EJson::Number>(TEXT("weight")) || !Key->TryGetNumberField(TEXT("weight"),Weight) ||
                        !FMath::IsFinite(Time) || !FMath::IsFinite(Weight) || FMath::Abs(Weight)>1 ||
                        Time<0 || Time>MAX_flt || static_cast<float>(Time)<=Previous ||
                        (Delivery->Rate>0 && static_cast<float>(Time)>Delivery->Duration))
                        return Fail(Error,TEXT("Invalid or ambiguous original morph timing or weight."));
                    FOGSharedMorphKey Frame; Frame.TimeSeconds=static_cast<float>(Time);
                    Frame.Weight=static_cast<float>(Weight);
                    Track.Keys.Add(Frame); Previous=Frame.TimeSeconds;
                }
                E.MorphTracks.Add(MoveTemp(Track));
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
            Paths.Reset(); Deliveries.Reset(); ClipOwners.Reset(); Routes.Reset(); Aliases.Reset(); Cache.Reset(); Streams.Reset(); Calibration.Reset();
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
        bLoaded=false; Paths.Reset(); Deliveries.Reset(); ClipOwners.Reset(); Routes.Reset(); Aliases.Reset(); Cache.Reset(); Streams.Reset();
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
        Paths=MoveTemp(Candidate.Paths); Deliveries=MoveTemp(Candidate.Deliveries); ClipOwners=MoveTemp(Candidate.ClipOwners);
        Routes=MoveTemp(Candidate.Routes); Aliases=MoveTemp(Candidate.Aliases);
        CalibrationPath=MoveTemp(Candidate.CalibrationPath); bLoaded=true;
    }

};
FReferenceRegistry& Registry() { static FReferenceRegistry Value; return Value; }

using FOriginalClipPtr=TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe>;
struct FAdmittedOriginal
{
    FName Id;
    FOGSharedPacket Packet;
    FOGContentId Owner;
    FString Path;
    uint64 Revision=0;
    TUniquePtr<FOGDefinitionConsumerLease> Lease;
    TUniquePtr<IFileHandle> File;
    FWorkingSetPtr Working;
    TArray<uint8> Bytes;
    int32 Cursor=0;
    bool Current(FOGOptionalPackageHost* Host,FString& Error) const
    {
        const auto& R=Registry();
        if (!Lease || !Lease->ValidateContentFile(Path,Owner.IsValid(),Error)) return false;
        const auto* Definitions=UOGDefinitionLibrary::Get();
        if (R.SourceHost!=Host || R.SourceRevision!=Revision || !R.bLoaded ||
            R.DefinitionOwner.Get()!=Definitions || (Definitions && Definitions->GetRevision()!=R.DefinitionRevision))
            return Fail(Error,TEXT("The installed original motion source changed while it was being acquired."));
        return true;
    }
    bool Bind(FName Key,FOGOptionalPackageHost* Host,bool bRetain,FString& Error)
    {
        const auto& R=Registry();
        const auto* Selected=R.Deliveries.Find(Key);
        const auto* Source=R.ClipOwners.Find(Key);
        if (!Selected || !Source || !R.bLoaded || R.SourceHost!=Host)
            return Fail(Error,TEXT("The requested original motion is not installed."));
        if (Source->IsValid() && !bRetain)
            return Fail(Error,TEXT("An external original motion requires a retained source lease."));
        // Copy before invoking the host. A publication callback can replace
        // every address in the source registry.
        Id=Key; Packet=*Selected; Owner=*Source; Revision=R.SourceRevision;
        Path=LibraryRoot()/Packet.Relative;
        Lease=FOGDefinitionConsumerLease::ForCatalogSource(Host,Owner,Error);
        return Lease && Current(Host,Error);
    }
    FOriginalClipPtr Cached() const
    {
        auto& R=Registry();
        if (auto* Item=R.Cache.Find(Id))
        { Item->Used=++R.Clock; return Item->Clip; }
        return nullptr;
    }
    bool Open(FString& Error)
    {
        File.Reset(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*Path));
        uint8 Header[16];
        const int64 Length=File?File->Size():0;
        if (Length<17 || !File->Read(Header,16))
            return Fail(Error,TEXT("Cannot read the installed original performance header."));
        return Reserve(Header,Length,Error);
    }
    bool Reserve(const uint8 (&Header)[16],int64 Length,FString& Error,bool* Wait=nullptr)
    {
        if (Wait) *Wait=false;
        int64 Required=0;
        if (!Packet.Measure(Header,Length,Required,Error)) return false;
        // Leave headroom for rendering, world streaming and the running
        // game. Evict only idle references before rejecting a cold request.
        auto& R=Registry();
        const int64 Reserved=R.Outstanding();
        auto Headroom=[](){ return static_cast<int64>(FPlatformMemory::GetStats().AvailablePhysical/4); };
        if (Required+Reserved>Headroom())
        {
            FOGSharedReferenceLibrary::TrimCache(0);
            if (Required+Reserved>Headroom())
            {
                if (Wait && Reserved>0 && Required<=Headroom()) *Wait=true;
                return Fail(Error,TEXT("Insufficient current physical memory for the measured original performance."));
            }
        }
        Working=MakeShared<FOriginalWorkingSet,ESPMode::ThreadSafe>(Required);
        R.Staging.Emplace(Working);
        Bytes.SetNumUninitialized(static_cast<int32>(Length));
        FMemory::Memcpy(Bytes.GetData(),Header,16);
        Cursor=16;
        return true;
    }
    bool Read(int32 Allowance,FString& Error,bool Verify=true)
    {
        const int32 Count=FMath::Min(Allowance,Bytes.Num()-Cursor);
        if (!File || Count<=0 || !File->Read(Bytes.GetData()+Cursor,Count))
            return Fail(Error,TEXT("The original motion transport could not be read completely."));
        Cursor+=Count;
        if (Cursor==Bytes.Num())
        {
            File.Reset();
            return !Verify || Packet.CheckTransport(Bytes,Error);
        }
        return true;
    }
    FOriginalClipPtr Publish(FOriginalClipPtr Clip,FOGOptionalPackageHost* Host,FString& Error)
    {
        if (!Clip || !Packet.CheckDecoded(*Clip,Error) || !Current(Host,Error)) return nullptr;
        if (auto Existing=Cached())
        {
            if (Existing->PayloadDigest!=Clip->PayloadDigest)
            { Fail(Error,TEXT("Two reads of one installed original yielded different source data.")); return nullptr; }
            return Existing;
        }
        auto& R=Registry();
        FCachedReference Item; Item.Clip=Clip; Item.Used=++R.Clock;
        R.Cache.Add(Id,MoveTemp(Item));
        const int64 Elastic=static_cast<int64>(FPlatformMemory::GetStats().AvailablePhysical/8);
        FOGSharedReferenceLibrary::TrimCache(FMath::Max<int64>(0,Elastic-R.Outstanding()));
        return Clip;
    }
};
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
}

// The ticket is owned only by live native consumers. The registry stores a
// weak reference, so changing route, rig, Version or World cancels an orphan.
// File I/O is finished before releasing the package. Decode uses only values.
struct FOGSharedReferenceStream
{
    enum class EPhase : uint8 { New, Size, Header, Reserve, Body, Segmented, Decode, Done };
    struct FDecoded { FOriginalClipPtr Clip; FString Error; };
    FAdmittedOriginal Source;
    TUniquePtr<IAsyncReadFileHandle> File;
    TUniquePtr<IAsyncReadRequest> Request;
    TSharedPtr<FThreadSafeBool,ESPMode::ThreadSafe> Cancellation=MakeShared<FThreadSafeBool,ESPMode::ThreadSafe>(false);
    TFuture<FDecoded> Worker;
    EPhase Phase=EPhase::New;
    EAsyncIOPriorityAndFlags Priority=AIOP_BelowNormal;
    uint8 Header[16]{};
    int64 Length=0;
    bool bPumping=false;
    FOriginalClipPtr Result;
    FString Failure;

    ~FOGSharedReferenceStream()
    {
        *Cancellation=true;
        // IAsyncReadRequest cannot be destroyed or its user buffer released
        // until completion, even after Cancel(). Never wait on CPU decoding.
        if (Request && !Request->PollCompletion())
        {
            Request->Cancel();
            while (!Request->PollCompletion()) Request->WaitCompletion(0.f);
        }
        Request.Reset();
        File.Reset();
    }

    EOGOriginalPreparation Stop(const FString& Why,FString& Error)
    {
        Failure=Why.IsEmpty()?TEXT("The original performance could not be prepared."):Why;
        Error=Failure; Phase=EPhase::Done;
        return EOGOriginalPreparation::Unavailable;
    }

    EOGOriginalPreparation Advance(FOGOptionalPackageHost* Host,FString& Error)
    {
        constexpr auto Wait=EOGOriginalPreparation::Waiting;
        if (bPumping) return Wait;
        TGuardValue<bool> Guard(bPumping,true);
        if (!Source.Current(Host,Error)) return Stop(Error,Error);
        if (Phase==EPhase::Done)
        {
            Error=Failure;
            return Result?EOGOriginalPreparation::Resident:EOGOriginalPreparation::Unavailable;
        }
        if (Phase==EPhase::New)
        {
            File.Reset(FPlatformFileManager::Get().GetPlatformFile().OpenAsyncRead(*Source.Path,false));
            if (File) Request.Reset(File->SizeRequest(nullptr));
            if (Request) { Phase=EPhase::Size; return Wait; }
            // Platform adapters without asynchronous file handles retain the
            // same admission but read at most one transport page per update.
            File.Reset();
            if (!Source.Open(Error)) return Stop(Error,Error);
            Phase=EPhase::Segmented; return Wait;
        }
        if (Request && !Request->PollCompletion()) return Wait;
        if (Phase==EPhase::Size)
        {
            Length=Request->GetSizeResults(); Request.Reset();
            if (Length<17 || Length>MAX_int32 || (Source.Packet.HasDelivery() && Length!=Source.Packet.PacketBytes))
                return Stop(TEXT("The installed motion size is missing or differs from its manifest."),Error);
            Request.Reset(File->ReadRequest(0,16,Priority,nullptr,Header));
            if (!Request) return Stop(TEXT("Could not request the original packet header."),Error);
            Phase=EPhase::Header; return Wait;
        }
        if (Phase==EPhase::Header)
        {
            uint8* Data=Request->GetReadResults(); Request.Reset();
            if (Data!=Header) return Stop(TEXT("The original packet header read was interrupted."),Error);
            Phase=EPhase::Reserve;
        }
        if (Phase==EPhase::Reserve)
        {
            bool bDeferred=false;
            if (!Source.Reserve(Header,Length,Error,&bDeferred))
                return bDeferred?Wait:Stop(Error,Error);
            Request.Reset(File->ReadRequest(16,Length-16,Priority,nullptr,Source.Bytes.GetData()+16));
            if (!Request) return Stop(TEXT("Could not request the measured original performance."),Error);
            Phase=EPhase::Body; return Wait;
        }
        if (Phase==EPhase::Decode)
        {
            if (!Worker.IsReady()) return Wait;
            auto Decoded=Worker.Get();
            if (!Decoded.Clip) return Stop(Decoded.Error,Error);
            Result=Source.Publish(MoveTemp(Decoded.Clip),Host,Error);
            Source.Working.Reset();
            if (!Result) return Stop(Error,Error);
            Phase=EPhase::Done;
            return EOGOriginalPreparation::Resident;
        }
        if (Phase==EPhase::Body)
        {
            uint8* Data=Request->GetReadResults(); Request.Reset(); File.Reset();
            if (Data!=Source.Bytes.GetData()+16) return Stop(TEXT("The original motion transport read was interrupted."),Error);
        }
        else if (Phase==EPhase::Segmented)
        {
            const int32 Page=Priority==AIOP_Low?64*1024:256*1024;
            if (!Source.Read(Page,Error,false)) return Stop(Error,Error);
            if (Source.Cursor<Source.Bytes.Num()) return Wait;
        }
        else return Stop(TEXT("The original motion request lost its file state."),Error);
        auto Verify=Source.Packet.MakeVerifier();
        Worker=Async(EAsyncExecution::ThreadPool,
            [Data=MoveTemp(Source.Bytes),Verify=MoveTemp(Verify),Cancel=Cancellation,Reservation=Source.Working]() mutable
            {
                FDecoded Decoded;
                if (Reservation && !*Cancel && Verify(Data,Decoded.Error,Cancel.Get()) && !*Cancel)
                    Decoded.Clip=FOGSharedPacket::Decode(Data,Decoded.Error,Cancel.Get());
                return Decoded;
            });
        Phase=EPhase::Decode;
        return Wait;
    }
};

EOGOriginalPreparation FOGSharedPacket::Prepare(FName Key,FOGOptionalPackageHost* Host,UWorld* World,
    TSharedPtr<FOGSharedReferenceStream>& Ticket,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || !IsValid(World) || Key.IsNone())
    { Error=TEXT("Original performance preparation requires a live native World."); return EOGOriginalPreparation::Unavailable; }
    auto& R=Registry(); R.Ensure(Host);
    if (Ticket && (Ticket->Source.Id!=Key || Ticket->Source.Revision!=R.SourceRevision)) Ticket.Reset();
    if (auto* Item=R.Cache.Find(Key))
    {
        Item->Used=++R.Clock;
        // This is availability only. FindReference must still acquire the
        // current exact route and packet leases and map the requested rig.
        Ticket.Reset();
        return EOGOriginalPreparation::Resident;
    }
    if (!Ticket) Ticket=R.Streams.FindRef(Key).Pin();
    if (!Ticket)
    {
        if (R.ColdFrame==GFrameCounter) return EOGOriginalPreparation::Waiting;
        auto* Game=World->GetGameInstance();
        auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        const auto Budget=Core?Core->GetPerformanceTelemetry():FOGPerformanceTelemetrySnapshot();
        const double FrameMs=1000./FMath::Max(1,Budget.TargetFps);
        const bool Thermal=Budget.Profile==EOGPerformanceProfile::Thermal30;
        const bool Busy=Thermal || Budget.LastFrameMs>FrameMs*2 || Budget.AverageFrameMs>FrameMs;
        const int32 Slots=Busy?1:FMath::Max(1,FPlatformMisc::NumberOfCores()/4);
        for (auto It=R.Streams.CreateIterator();It;++It)
            if (!It.Value().IsValid()) It.RemoveCurrent();
        if (R.Streams.Num()>=Slots) return EOGOriginalPreparation::Waiting;
        R.ColdFrame=GFrameCounter;
        const auto New=MakeShared<FOGSharedReferenceStream>();
        if (!New->Source.Bind(Key,Host,true,Error)) return EOGOriginalPreparation::Unavailable;
        New->Priority=Busy?AIOP_Low:AIOP_BelowNormal;
        Ticket=New;
        R.Streams.Add(Key,TWeakPtr<FOGSharedReferenceStream>(Ticket));
    }
    const auto Current=Ticket;
    const auto Status=Current->Advance(Host,Error);
    if (Status!=EOGOriginalPreparation::Waiting)
    {
        if (R.Streams.FindRef(Key).Pin()==Current) R.Streams.Remove(Key);
        if (Status==EOGOriginalPreparation::Unavailable) Ticket.Reset();
    }
    return Status;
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
    return FOGSharedPacket::Decode(Bytes,Error);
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
    if (RequireInstalledPackets) for (const auto& Pair:Candidate.Deliveries)
    {
        const int64 Size=FPlatformFileManager::Get().GetPlatformFile().FileSize(*(LibraryRoot()/Pair.Value.Relative));
        if (Size<17 || Size>MAX_int32 || (Pair.Value.HasDelivery() && Size!=Pair.Value.PacketBytes))
        { Error=TEXT("Original source packet is missing or has the wrong delivery size: ")+Pair.Key.ToString(); return false; }
    }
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
    FAdmittedOriginal Read;
    if (!Read.Bind(CanonicalId(Id,Host),Host,OutLease!=nullptr,Error)) return nullptr;
    auto Clip=Read.Cached();
    if (!Clip)
    {
        if (!Read.Open(Error) || !Read.Read(MAX_int32,Error)) return nullptr;
        Clip=Read.Publish(Decode(Read.Bytes,Error),Host,Error);
        if (!Clip) return nullptr;
    }
    if (OutLease) *OutLease=MoveTemp(Read.Lease);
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
