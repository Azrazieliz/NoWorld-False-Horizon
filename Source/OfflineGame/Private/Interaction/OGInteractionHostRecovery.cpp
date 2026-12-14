#include "Interaction/OGFoundationInteractionHost.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGTurnBattle.h"
#include "World/OGStartingRegionPresentation.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Engine/World.h"
#include "EngineUtils.h"

bool UOGFoundationInteractionHost::ListRecoverableSessions(TArray<FOGEntityId>& Sessions,FString& Error)
{
    Sessions.Reset();
    if (!Initialize() || !Runtime || !BoundStore) { Error=Status; return false; }
    return FOGSystemicInteractionRuntime::ListRecoverableSessions(*BoundStore,BoundRulerId,Sessions,Error);
}
bool UOGFoundationInteractionHost::AbandonSession(const FOGEntityId& Session,FString& Error)
{
    if (!Initialize() || !Runtime || IsActive())
    { Error=IsActive()?TEXT("Exit the active native interaction first."):Status; return false; }
    const bool Abandoned=Runtime->AbandonSavedSession(Session,Core->GetCanonicalWorldTick(),Error);
    SetStatus(Abandoned?EOGPlayerActivityStatus::Completed:EOGPlayerActivityStatus::SavePending, Abandoned?TEXT("Saved interaction ended without completing its interrupted action."):Error);
    return Abandoned;
}
bool UOGFoundationInteractionHost::SuspendForRecovery(FName Reason,FString& Error)
{
    if (!Runtime || !Runtime->IsActive()) { PendingSuspensionReason=NAME_None; return true; }
    if (PendingSuspensionReason.IsNone()) PendingSuspensionReason=Reason.IsNone()?FName(TEXT("presentation_lost")):Reason;
    const int64 Tick=Core.IsValid() && Core->GetCanonicalWorldTick()>=0?Core->GetCanonicalWorldTick():LastTick;
    const bool Saved=Runtime->Suspend(PendingSuspensionReason,Tick,Error);
    if (Runtime->IsActive())
    {
        UpdateAnimationPacing();
        SetStatus(EOGPlayerActivityStatus::SavePending, Error);
        return false;
    }
    PendingSuspensionReason=NAME_None;
    RestoreGameplay();
    SetStatus(Saved?EOGPlayerActivityStatus::Interrupted:EOGPlayerActivityStatus::SavePending, Saved?TEXT("Interaction suspended with its exact action phase and participant identities."):Error);
    return Saved;
}
bool UOGFoundationInteractionHost::ResumeSession(const FOGEntityId& Session,FString& Error)
{
    if (!Initialize() || !Runtime || IsActive() || PendingResumeSession.IsValid())
    { Error=IsActive()?TEXT("Finish the active native interaction before recovering another session."):Status; return false; }
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    TSharedPtr<FJsonObject> Record;
    if (!BoundStore->TryReadEntity(Session,Found,Kind,Json,Revision,Error) || !Found || Kind!=TEXT("interaction_session") ||
        !UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Record) || !Record)
    { if (Error.IsEmpty()) Error=TEXT("The selected interaction has no canonical recovery record."); return false; }
    FString Ruler,GraphId,Context,ContextId,LocationId;
    const TArray<TSharedPtr<FJsonValue>>* Roles=nullptr;
    if (!Record->TryGetStringField(TEXT("ruler_id"),Ruler) || Ruler!=BoundRulerId.ToString() ||
        !Record->TryGetStringField(TEXT("graph_id"),GraphId) || !Record->TryGetStringField(TEXT("context"),Context) ||
        !Record->TryGetStringField(TEXT("context_event_id"),ContextId) || !Record->TryGetStringField(TEXT("location_id"),LocationId) ||
        !Record->TryGetArrayField(TEXT("participants"),Roles))
    { Error=TEXT("Saved interaction context does not belong to this actual Ruler."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library?Cast<UOGInteractionDefinition>(Library->Resolve(TEXT("interaction"),FOGContentId(GraphId))):nullptr;
    if (!Definition)
        for (const auto& Candidate:AvailableDefinitions)
            if (Candidate.IsValid() && Candidate->GraphId==FOGContentId(GraphId))
            {
                if (Definition) { Error=TEXT("The recovered interaction source is ambiguous."); return false; }
                Definition=Candidate.Get();
            }
    if (!Definition) { Error=TEXT("Recovery waits for the exact installed original interaction source."); return false; }
    auto Consumer=Library?Library->AcquireAssetConsumer(Definition,Core->GetOptionalPackageHost(),Error,true):
        FOGDefinitionConsumerLease::ForBase(Core->GetOptionalPackageHost(),FSoftObjectPath(Definition),Error);
    if (!Consumer) return false;
    FOGInteractionActionGraph Graph;
    if (!Definition->BuildGraph(Graph,Error)) return false;
    FGuid ContextGuid,LocationGuid;
    if (!FGuid::Parse(ContextId,ContextGuid) || !FGuid::Parse(LocationId,LocationGuid))
    { Error=TEXT("Saved interaction context contains invalid canonical identities."); return false; }
    FOGInteractionEntry Entry; Entry.Context=FName(*Context); Entry.ContextEventId=FOGEntityId(ContextGuid);
    Entry.LocationId=FOGEntityId(LocationGuid); Entry.World=GetWorld();
    auto* Controller=GetWorld()?GetWorld()->GetFirstPlayerController():nullptr;
    if (!Controller || !Controller->IsLocalController())
    { Error=TEXT("Recovery requires the real local World controller."); return false; }
    Entry.ReturnController=Controller;
    if (const auto* Player=Cast<AOGWorldPrototypeCharacter>(Controller->GetPawn())) Entry.bPrivacyPresentation=Player->GetSfwPresentation();
    for (const auto& Value:*Roles)
    {
        FString EntityText,RoleText; FGuid Guid;
        if (!Value || Value->Type!=EJson::Object ||
            !Value->AsObject()->TryGetStringField(TEXT("entity_id"),EntityText) || !FGuid::Parse(EntityText,Guid) || !Guid.IsValid() ||
            !Value->AsObject()->TryGetStringField(TEXT("role"),RoleText) || RoleText.IsEmpty())
        { Error=TEXT("Saved interaction role is not a canonical individual."); return false; }
        const FOGEntityId Entity(Guid); FOGInteractionParticipant Bound; bool HasBody=false;
        for (TActorIterator<AActor> It(GetWorld());It;++It)
        {
            if (!IsValid(*It) || It->IsActorBeingDestroyed()) continue;
            const auto* Participant=It->FindComponentByClass<UOGInteractionParticipantComponent>();
            if (!Participant || Participant->GetBoundCanonicalEntityId()!=Entity) continue;
            FOGInteractionParticipant Current;
            if (!Participant->BuildParticipant(FName(*RoleText),Current,Error)) return false;
            if (HasBody) { Error=TEXT("A recovery role has more than one actual canonical body."); return false; }
            Bound=MoveTemp(Current); HasBody=true;
        }
        if (!HasBody) { Error=TEXT("Recovery waits for every original participant's actual native body."); return false; }
        Bound.bExplicitSourceRole=true;
        if (Definition->bContainsAdultSource)
        {
            const auto* Source=Bound.Actor->FindComponentByClass<UOGInteractionParticipantComponent>();
            if (!Source || !Source->HasCanonicalAdultSource(Error)) return false;
        }
        if (Entity==BoundRulerId) Entry.PreferredLocation=Bound.Actor->GetActorLocation();
        Entry.Participants.Add(MoveTemp(Bound));
    }
    const auto PreviousDefinition=SelectedDefinition; const auto PreviousGraph=SelectedGraphId;
    SelectedDefinition=Definition; SelectedGraphId=Definition->GraphId;
    ActiveDefinitionConsumer=MoveTemp(Consumer);
    TGuardValue<FOGEntityId> Recovery(PendingResumeSession,Session);
    if (!EnterAuthored(Entry,Graph))
    {
        Error=Status;
        if (!IsActive()) { ActiveDefinitionConsumer.Reset(); SelectedDefinition=PreviousDefinition; SelectedGraphId=PreviousGraph; }
        return false;
    }
    return true;
}
