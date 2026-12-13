#include "Narrative/OGNarrativeSessionSubsystem.h"
#include "Intelligence/OGNarrativeAuthorshipService.h"
#include "Narrative/OGNarrativeWorldActor.h"
#include "Characters/OGContentCharacterActors.h"
#include "Combat/OGTurnBattle.h"
#include "Runtime/OGCanonicalCharacterPresentation.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "World/OGWorldSimulationReceiver.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"

namespace
{
bool SameContext(const FOGNarrativeContext& A,const FOGNarrativeContext& B)
{ return A.RulerId==B.RulerId && A.InteractorEntityId==B.InteractorEntityId &&
    A.SubjectId==B.SubjectId && A.LocationId==B.LocationId; }
}
void UOGNarrativeSessionSubsystem::ClearAuthoredChoiceReview()
{
    AuthoredReviewDocument={}; AuthoredReviewLine.Reset(); AuthoredReviewChoice.Reset(); AuthoredReviewToken.Reset();
    AuthoredReviewContext={}; AuthoredReviewStore=nullptr; AuthoredReviewDatabaseEpoch=0;
}

bool UOGNarrativeSessionSubsystem::ResolveAuthoredChoiceContext(const FOGEntityId& Document,
    const FString& LineId,const FString& ChoiceId,FOGNarrativeContext& Out,FString& Error,bool AllowTransaction) const
{
    Out={};
    auto* Core=BoundCore.Get(); auto* Store=Core?Core->GetWorldStore():nullptr;
    auto* Ruler=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Mode=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>():nullptr;
    auto* PC=GetWorld()?GetWorld()->GetFirstPlayerController():nullptr;
    auto* Pawn=PC?PC->GetPawn():nullptr;
    if (!IsInGameThread() || !Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() ||
        (!AllowTransaction&&Store->IsWriteTransactionActive()) || !Ruler || !Ruler->IsBoundToStoredRuler() ||
        !PC || !PC->IsLocalController() || !Pawn || !Pawn->IsLocallyControlled() ||
        Pawn->IsActorBeingDestroyed() || Pawn->GetWorld()!=GetWorld() ||
        !Mode || Mode->GetMode()!=EOGPresentationMode::World)
    { Error=TEXT("The actual controlled World context is unavailable for this choice."); return false; }
    const auto* Battle=Core->GetOwnedLuminousTurnBattle();
    if (Battle&&Battle->GetState().Status==EOGTurnBattleStatus::Running)
    { Error=TEXT("Resolve the current encounter before selecting this narrative action."); return false; }
    const int64 Tick=Core->GetCanonicalWorldTick();
    FOGNarrativeContext Expected; bool RequiresSubject=false;
    if (Tick<0 || !FOGNarrativeAuthorshipService(*Store,Core->GetOptionalPackageHost()).ReadChoiceContext(
        Document,Ruler->BoundRulerId,LineId,ChoiceId,Tick,Expected,RequiresSubject,Error)) return false;
    const FOGEntityId Observer=Ruler->SelectedManifestationId.IsValid()?Ruler->SelectedManifestationId:Ruler->BoundRulerId;
    if (Expected.RulerId!=Ruler->BoundRulerId || Expected.InteractorEntityId!=Observer)
    { Error=TEXT("The original choice belongs to another controlled individual."); return false; }
    const auto* Body=Pawn->FindComponentByClass<UOGCanonicalCharacterPresentation>();
    if (!Body || !Body->HasProjection() || Body->GetProjection().Context.EntityId!=Observer ||
        Body->GetProjection().Context.OwnerEntityId!=Ruler->BoundRulerId)
    { Error=TEXT("The current physical body is not bound to this canonical individual."); return false; }
    bool Found=false;
    if (Ruler->SelectedManifestationId.IsValid())
    {
        FOGCharacterManifestationRecord Owned;
        if (!Store->TryReadCharacterManifestation(Observer,Found,Owned,Error) || !Found ||
            Owned.OwningRulerId!=Ruler->BoundRulerId || !Owned.IsLiveLifecycle() ||
            Owned.AcquisitionWorldTick<0 || Owned.AcquisitionWorldTick>Tick ||
            !Body->GetProjection().bHasManifestation ||
            Body->GetProjection().Manifestation.ActiveVersionId!=Owned.ActiveVersionId)
        { if (Error.IsEmpty()) Error=TEXT("The controlled incarnation changed; review its actual available choices."); return false; }
    }
    else if (Body->GetProjection().bHasManifestation)
    { Error=TEXT("The current body no longer represents this Ruler."); return false; }
    if (RequiresSubject)
    {
        if (!Expected.SubjectId.IsValid()) { Error=TEXT("The original choice has no physical subject."); return false; }
        AActor* Subject=nullptr;
        for (TActorIterator<AActor> It(GetWorld());It;++It)
        {
            if (It->IsHidden() || It->IsActorBeingDestroyed()) continue;
            FOGEntityId Id;
            if (const auto* Placed=Cast<AOGNarrativeWorldActor>(*It)) Id=Placed->CanonicalSubjectId;
            else if (const auto* Npc=Cast<AOGNarrativeWorldCharacter>(*It))
            {
                FOGWorldPresenceRecord Presence; FString ReadError;
                const auto* Receiver=Npc->FindComponentByClass<UOGWorldSimulationReceiver>();
                if (Receiver&&Receiver->TryReadResidentNpcPresence(Presence,ReadError)) Id=Presence.EntityId;
            }
            if (Id==Expected.SubjectId)
            {
                if (Subject) { Error=TEXT("The actual narrative subject has ambiguous physical bindings."); return false; }
                Subject=*It;
            }
        }
        if (!Subject || !ResolveWorldSubject(*Subject,Pawn,Out,Error,AllowTransaction))
        { if (Error.IsEmpty()) Error=TEXT("Return within reach of the actual subject to select this choice."); return false; }
    }
    else
    {
        FOGWorldPresenceRecord Presence; FOGLocationRecord Location;
        if (!Store->TryReadWorldPresence(Observer,Found,Presence,Error) || !Found ||
            !Presence.LocationId.IsValid() || Presence.LocalPosition.ContainsNaN() ||
            Presence.UpdatedWorldTick<0 || Presence.UpdatedWorldTick>Tick ||
            !Store->TryReadLocation(Presence.LocationId,Found,Location,Error) || !Found ||
            !Location.bPhysicallyAccessible || Location.LatestGeometryWorldTick>Tick ||
            !Body->GetProjection().bHasPresence || Body->GetProjection().Presence.LocationId!=Presence.LocationId)
        { if (Error.IsEmpty()) Error=TEXT("The current individual has no matching accessible World presence."); return false; }
        Out.RulerId=Ruler->BoundRulerId; Out.InteractorEntityId=Observer;
        Out.LocationId=Presence.LocationId;
        // A remote source-bound subject remains the retained command target.
        // Its permission is checked by the existing narrative command service.
        Out.SubjectId=Expected.SubjectId;
    }
    if (!SameContext(Out,Expected))
    { Error=TEXT("The original choice's participants or location changed."); return false; }
    return true;
}

bool UOGNarrativeSessionSubsystem::ReviewAuthoredChoice(const FOGEntityId& Document,
    const FString& LineId,const FString& ChoiceId,FOGAuthoredNarrativeChoiceReview& Out,FString& Error)
{
    ClearAuthoredChoiceReview(); Out={};
    FOGNarrativeContext Context;
    if (!ResolveAuthoredChoiceContext(Document,LineId,ChoiceId,Context,Error)) return false;
    auto* Core=BoundCore.Get(); auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!Store || !FOGNarrativeAuthorshipService(*Store,Core->GetOptionalPackageHost()).ReviewChoice(
        Document,Context,LineId,ChoiceId,Core->GetCanonicalWorldTick(),Out,Error)) return false;
    if (Out.Preview.bCanApply && !Out.bAlreadySelected && !Out.ChoiceToken.IsEmpty())
    {
        FOGCanonicalReadStamp Stamp;
        if (!Store->TryGetCanonicalReadStamp(Stamp))
        { Error=TEXT("The current canonical choice context could not be retained."); return false; }
        AuthoredReviewDocument=Document; AuthoredReviewLine=LineId; AuthoredReviewChoice=ChoiceId;
        AuthoredReviewToken=Out.ChoiceToken; AuthoredReviewContext=Context;
        AuthoredReviewStore=Store; AuthoredReviewDatabaseEpoch=Stamp.DatabaseEpoch;
    }
    return true;
}

bool UOGNarrativeSessionSubsystem::ConfirmAuthoredChoice(const FOGEntityId& Document,
    const FString& LineId,const FString& ChoiceId,const FString& Token,const FOGEntityId& RequestId,FString& Error)
{
    auto* Core=BoundCore.Get(); auto* Store=Core?Core->GetWorldStore():nullptr;
    FOGCanonicalReadStamp Stamp; FOGNarrativeContext Context;
    if (!RequestId.IsValid() || Token.IsEmpty() || Token!=AuthoredReviewToken ||
        Document!=AuthoredReviewDocument || LineId!=AuthoredReviewLine || ChoiceId!=AuthoredReviewChoice ||
        !Store || Store!=AuthoredReviewStore || !Store->TryGetCanonicalReadStamp(Stamp) ||
        Stamp.DatabaseEpoch!=AuthoredReviewDatabaseEpoch ||
        !ResolveAuthoredChoiceContext(Document,LineId,ChoiceId,Context,Error) || !SameContext(Context,AuthoredReviewContext))
    { if (Error.IsEmpty()) Error=TEXT("The authored choice must be reviewed again in its current context."); ClearAuthoredChoiceReview(); return false; }
    auto* Runtime=Core->GetWorldStrategicRuntime();
    if (!Runtime) { Error=TEXT("Canonical narrative action execution is unavailable."); return false; }
    const auto Expected=Context; const uint64 Epoch=Stamp.DatabaseEpoch;
    bool AlreadyApplied=false;
    const bool Applied=Runtime->ExecuteGameplayAction([&](int64 Tick,const FOGWorldStrategicEffectExecutor& Effects,FString& Failure)
    {
        FOGNarrativeContext Fresh; FOGCanonicalReadStamp Current;
        if (Core->GetWorldStore()!=Store || !Store->TryGetActiveTransactionReadStamp(Current) ||
            Current.DatabaseEpoch!=Epoch || !ResolveAuthoredChoiceContext(Document,LineId,ChoiceId,Fresh,Failure,true) ||
            !SameContext(Fresh,Expected))
        { if (Failure.IsEmpty()) Failure=TEXT("The World changed before the selected narrative action."); return false; }
        return FOGNarrativeAuthorshipService(*Store,Core->GetOptionalPackageHost()).ApplyChoice(
            Document,Fresh,LineId,ChoiceId,Token,RequestId,Tick,Effects,Core->GetCanonicalClockRuntime(),AlreadyApplied,Failure);
    },Error);
    if (Applied) ClearAuthoredChoiceReview();
    return Applied;
}
