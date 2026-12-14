#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Characters/OGCharacterVersionReceipts.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Persistence/OGWorldStore.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool SameBodyField(const FJsonObject& Row,const TCHAR* Field,const FString& Expected)
{
    FString Value;
    return Row.TryGetStringField(Field,Value) && Value.Equals(Expected,ESearchCase::CaseSensitive);
}

bool SameOriginalRole(const FOGInteractionActionNode& Node,const FOGInteractionParticipantState& Current,
    const FOGContentId& PreviousVersion,const FOGContentId& PreviousRig,FString& Error)
{
    // Do not change the authored meaning of the active occurrence. Reopen
    // both source selectors, including exact Manifestation/Version overrides.
    auto Previous=Current;
    Previous.Binding.RigFamilyId=PreviousRig;
    Previous.Character.Manifestation.ActiveVersionId=PreviousVersion;
    const FOGInteractionAnimationBinding *From=nullptr,*To=nullptr;
    if (!Node.ResolveAnimationBinding(Previous,From,Error) || !Node.ResolveAnimationBinding(Current,To,Error)) return false;
    if (!From || !To)
        return !From && !To && !Node.RequiredRoles.Contains(Current.Binding.Role) && Current.OriginalMotion.IsEmpty();
    if (From->SharedGameplayAction!=To->SharedGameplayAction || From->SharedGameplayContext!=To->SharedGameplayContext ||
        From->SharedSceneRole!=To->SharedSceneRole || From->Animation.AssetPath!=To->Animation.AssetPath ||
        From->Animation.PackageId!=To->Animation.PackageId) return false;
    // An optional montage has no measured cross-rig phase witness. Keep that
    // occurrence suspended rather than claiming compatible retargeting.
    if (!From->Animation.AssetPath.IsNull() && PreviousRig!=Current.Binding.RigFamilyId) return false;
    return true;
}

bool ReadPreparedVersion(const FOGWorldEvent& Receipt,const FOGCharacterManifestationRecord& Copy,
    const FOGContentId& ExpectedTarget,const UOGSharedMotionControllerComponent* Latest,
    FOGContentId& Before,FString& Error)
{
    TSharedPtr<FJsonObject> Proof;
    FString Former,Rig;
    bool Native=false;
    double Parts=0;
    const TArray<TSharedPtr<FJsonValue>> *Prepared=nullptr,*Capabilities=nullptr;
    if (Receipt.PrimaryEntity!=Copy.ManifestationId || Receipt.EventType!=TEXT("character.version_transition") ||
        !Receipt.RelatedEntities.Contains(Copy.OwningRulerId) ||
        !UOGDefinitionLibrary::ValidateUnambiguousJson(Receipt.PayloadJson,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Proof) || !Proof ||
        !SameBodyField(*Proof,TEXT("transition_id"),Receipt.EventId.ToString()) ||
        !SameBodyField(*Proof,TEXT("prepared_transition_id"),Receipt.EventId.ToString()) ||
        !SameBodyField(*Proof,TEXT("owner_id"),Copy.OwningRulerId.ToString()) ||
        !SameBodyField(*Proof,TEXT("manifestation_id"),Copy.ManifestationId.ToString()) ||
        !SameBodyField(*Proof,TEXT("identity_id"),Copy.IdentityId.ToString()) ||
        !SameBodyField(*Proof,TEXT("to_version"),ExpectedTarget.ToString()) ||
        !Proof->TryGetStringField(TEXT("from_version"),Former) ||
        !Proof->TryGetBoolField(TEXT("prepared_live_body"),Native) || !Native ||
        !Proof->TryGetNumberField(TEXT("prepared_assembly_parts"),Parts) || !FMath::IsFinite(Parts) ||
        Parts<1 || Parts>MAX_int32 || static_cast<int32>(Parts)!=Parts ||
        !Proof->TryGetArrayField(TEXT("prepared_native_parts"),Prepared) || !Prepared ||
        !Proof->TryGetArrayField(TEXT("prepared_capabilities"),Capabilities) || !Capabilities ||
        !Proof->TryGetStringField(TEXT("prepared_rig"),Rig) || Rig.IsEmpty() || Rig.Len()>=NAME_SIZE ||
        FName(*Rig).IsNone() || (Latest && Latest->RigProfile!=FName(*Rig)) ||
        (Latest && Proof->HasField(TEXT("prepared_actor_class")) && (!IsValid(Latest->GetOwner()) ||
            !SameBodyField(*Proof,TEXT("prepared_actor_class"),Latest->GetOwner()->GetClass()->GetPathName()))))
    { if (Error.IsEmpty()) Error=TEXT("A Version change lacks its exact prepared native body and source receipt."); return false; }
    Before=FOGContentId(Former);
    return Before.IsValid() && Before!=ExpectedTarget;
}
}

bool FOGSystemicInteractionRuntime::ProvePerformedVersion(FOGInteractionParticipantState& P,
    const FOGContentId& PreviousVersion,const FOGContentId& PreviousRig,const FOGWorldEvent& Frontier,FString& Error)
{
    const auto& Copy=P.Character.Manifestation;
    auto* Actor=P.Binding.Actor.Get();
    const auto* Participant=Actor?Actor->FindComponentByClass<UOGInteractionParticipantComponent>():nullptr;
    const auto* Motion=Participant?Participant->GetMotionController():nullptr;
    if (!PreviousVersion.IsValid() || !PreviousRig.IsValid() || !P.AdmittedLife.IsValid() ||
        Graph.SourceContractHash.IsEmpty() || !Entry.World.IsValid() || !IsValid(Actor) ||
        Actor->GetWorld()!=Entry.World.Get() || !Participant || Participant->GetBoundCanonicalEntityId()!=Copy.ManifestationId ||
        !IsValid(Motion) || !Motion->IsRegistered() || Motion->GetOwner()!=Actor || !Copy.IsLiveLifecycle() ||
        !Frontier.RelatedEntities.Contains(Copy.ManifestationId) || Frontier.PrimaryEntity!=RulerId ||
        Frontier.EventType!=TEXT("interaction.suspended") || Frontier.EventId!=SessionFrontier ||
        Frontier.WorldTick<Copy.AcquisitionWorldTick || Frontier.WorldTick>LastWorldTick)
    { Error=TEXT("Only the original, deliberately suspended physical role can be reconstituted."); return false; }
    FOGContentId Target=Copy.ActiveVersionId;
    FOGEntityId Latest;
    if (!OGCharacterVersionReceipts::VisitAfter(Store,Copy.ManifestationId,Frontier,[&](const FOGWorldEvent& Change)
    {
        FOGContentId From;
        if (Change.WorldTick>LastWorldTick || !ReadPreparedVersion(Change,Copy,Target,Latest.IsValid()?nullptr:Motion,From,Error))
            return false;
        if (!Latest.IsValid()) Latest=Change.EventId;
        Target=MoveTemp(From);
        return true;
    },Error) || !Latest.IsValid() || Target!=PreviousVersion)
    { if (Error.IsEmpty()) Error=TEXT("The saved body has no continuous native Version history."); return false; }
    if (const auto* Node=FindNode(CurrentNode))
        if (!SameOriginalRole(*Node,P,PreviousVersion,PreviousRig,Error))
        { if (Error.IsEmpty()) Error=TEXT("The new body has no continuation for this original role."); return false; }
    P.VerifiedVersionTransition=Latest;
    P.bRetargetOriginal=P.OriginalMotion.IsSet();
    return true;
}

bool FOGSystemicInteractionRuntime::RestorePerformedBodies(const FJsonObject& Record,bool Suspended,FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>> *Bindings=nullptr,*Bodies=nullptr;
    const TSharedPtr<FJsonObject>* Cursor=nullptr;
    if (!Record.TryGetArrayField(TEXT("participants"),Bindings) || !Bindings || Bindings->Num()!=Participants.Num()) return false;
    if (Record.TryGetObjectField(TEXT("motion_cursor"),Cursor) && Cursor && *Cursor && (*Cursor)->HasField(TEXT("bodies")) &&
        (!(*Cursor)->TryGetArrayField(TEXT("bodies"),Bodies) || !Bodies || Bodies->Num()>Participants.Num())) return false;
    TMap<FString,TSharedPtr<FJsonObject>> Sources;
    if (Bodies) for (const auto& Value:*Bodies)
    {
        FString Entity;
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        if (!Row || !Row->TryGetStringField(TEXT("entity"),Entity) || Entity.IsEmpty() || Sources.Contains(Entity))
        { Error=TEXT("The journal contains an unbound or repeated body source."); return false; }
        Sources.Add(Entity,Row);
    }
    FOGWorldEvent Frontier; bool HasFrontier=false;
    for (int32 I=0;I<Participants.Num();++I)
    {
        auto& P=Participants[I];
        const auto& Copy=P.Character.Manifestation;
        const auto Row=(*Bindings)[I]->AsObject();
        FString Version,Rig;
        if (!Row || !Row->TryGetStringField(TEXT("version_id"),Version) ||
            !Row->TryGetStringField(TEXT("rig_family"),Rig)) return false;
        const bool Unchanged=Rig.Equals(P.Binding.RigFamilyId.ToString(),ESearchCase::CaseSensitive) &&
            Version.Equals(P.Character.bHasManifestation?Copy.ActiveVersionId.ToString():FString(),ESearchCase::CaseSensitive);
        // Original records without a bodily witness can rejoin only the same
        // exact Version and rig. Never infer a previous life or transition.
        if (!Bodies || !P.AdmittedLife.IsValid())
        {
            if (!Unchanged) { Error=TEXT("This saved role requires its exact original Version and rig."); return false; }
            continue;
        }
        TSharedPtr<FJsonObject> Source;
        if (!P.Character.bHasManifestation || !Sources.RemoveAndCopyValue(Copy.ManifestationId.ToString(),Source) ||
            !Source || !SameBodyField(*Source,TEXT("owner"),Copy.OwningRulerId.ToString()) ||
            !SameBodyField(*Source,TEXT("identity"),Copy.IdentityId.ToString()) ||
            !SameBodyField(*Source,TEXT("role"),P.Binding.Role.ToString()) ||
            !SameBodyField(*Source,TEXT("life"),P.AdmittedLife.ToString()) ||
            !SameBodyField(*Source,TEXT("location"),P.Character.bHasPresence?P.Character.Presence.LocationId.ToString():FString()) ||
            !SameBodyField(*Source,TEXT("rig"),Rig) || !SameBodyField(*Source,TEXT("version"),Version))
        { Error=TEXT("The actual role, life or body context no longer matches its saved receipt."); return false; }
        if (!Unchanged)
        {
            if (!Suspended || (!HasFrontier && (!Store.TryReadWorldEvent(SessionFrontier,HasFrontier,Frontier,Error) || !HasFrontier)) ||
                !ProvePerformedVersion(P,FOGContentId(Version),FOGContentId(Rig),Frontier,Error))
            { if (Error.IsEmpty()) Error=TEXT("Only a proved Version change after suspension can rebind this role."); return false; }
            continue;
        }
        if (!Source->HasField(TEXT("retarget_pending")) && !Source->HasField(TEXT("version_receipt"))) continue;
        FString Claim; FGuid Id; bool Pending=false;
        if (!Source->TryGetStringField(TEXT("version_receipt"),Claim) || !FGuid::Parse(Claim,Id) || !Id.IsValid() ||
            FOGEntityId(Id).ToString()!=Claim || !Source->TryGetBoolField(TEXT("retarget_pending"),Pending)) return false;
        if (!Pending) continue;
        // A privacy-masked session can retain the original without loading
        // or revealing it. Its one-shot rebind remains bound to that receipt.
        FOGWorldEvent Change; bool Found=false; FOGContentId Prior;
        const auto* Binding=P.Binding.Actor.IsValid()?P.Binding.Actor->FindComponentByClass<UOGInteractionParticipantComponent>():nullptr;
        const auto* Motion=Binding?Binding->GetMotionController():nullptr;
        if (!IsValid(Motion) || !P.OriginalMotion.IsSet() || CurrentNode.IsNone() ||
            !Store.TryReadWorldEvent(FOGEntityId(Id),Found,Change,Error) || !Found || Change.WorldTick>LastWorldTick ||
            !ReadPreparedVersion(Change,Copy,Copy.ActiveVersionId,Motion,Prior,Error) ||
            !OGCharacterVersionReceipts::IsCurrent(Store,Copy.ManifestationId,FOGEntityId(Id),Change.WorldTick,Error)) return false;
        P.VerifiedVersionTransition=FOGEntityId(Id); P.bRetargetOriginal=true;
    }
    if (!Sources.IsEmpty()) { Error=TEXT("An original body no longer belongs to the recovered cast."); return false; }
    return true;
}
