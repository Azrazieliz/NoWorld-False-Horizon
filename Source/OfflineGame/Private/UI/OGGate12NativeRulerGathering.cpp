#include "UI/OGGate12NativeRulerWidget.h"

#include "Engine/GameInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"

namespace
{
const FLinearColor GatheringGold(.77f,.67f,.45f,1.f);
const FLinearColor GatheringText(.90f,.88f,.92f,1.f);
const FLinearColor GatheringMuted(.60f,.60f,.67f,1.f);
constexpr int32 DispatchHistoryPageSize=8;

const TCHAR* DispatchTypeName(EOGDispatchType Type)
{
    switch (Type)
    {
    case EOGDispatchType::Exploration: return TEXT("Exploration");
    case EOGDispatchType::Gathering: return TEXT("Gathering");
    case EOGDispatchType::Reconnaissance: return TEXT("Reconnaissance");
    case EOGDispatchType::Espionage: return TEXT("Espionage");
    case EOGDispatchType::Support: return TEXT("Support");
    default: return TEXT("Dispatch");
    }
}

FString CopyName(const UOGGate12RulerSessionSubsystem& Session,const FOGEntityId& Id)
{
    for (const auto& Identity:Session.OwnedRoster)
        for (int32 I=0;I<Identity.Manifestations.Num();++I)
            if (Identity.Manifestations[I].ManifestationId==Id)
            {
                const FString Name=Identity.DisplayNameKey.IsEmpty()?Identity.IdentityId.ToString():Identity.DisplayNameKey;
                return Identity.Manifestations.Num()==1?Name:Name+FString::Printf(TEXT(" / copy %d"),I+1);
            }
    return TEXT("Assigned character / ")+Id.ToString();
}

FString PartyName(const UOGGate12RulerSessionSubsystem& Session,const TArray<FOGEntityId>& Participants)
{
    TArray<FString> Names;
    for (const auto& Participant:Participants) Names.Add(CopyName(Session,Participant));
    return FString::Join(Names,TEXT(", "));
}
}

void UOGGate12NativeRulerWidget::ResetGathering()
{
    bGatheringOpen=false; bGatheringRefresh=false;
    GatheringRulerId=FOGEntityId(); GatheringTerritoryId=FOGEntityId(); GatheringParticipants.Reset();
    GatheringRequest=FOGEntityId(); PendingGathering=FOGGatheringDispatchQuote(); GatheringFeedback.Reset();
    GatheringRecallOrder={}; GatheringRecallRevision=-1; GatheringHistoryPage=0;
}

void UOGGate12NativeRulerWidget::HandleGatheringEvents(const TArray<FOGWorldEvent>& Events)
{
    if (bGatheringOpen && Events.ContainsByPredicate([&](const auto& Event)
    { return (Event.PrimaryEntity==GatheringRulerId &&
        (Event.EventType==TEXT("dispatch.gathering_started") || Event.EventType==TEXT("dispatch.authored_started") ||
        Event.EventType==TEXT("dispatch.gathering_resolved") || Event.EventType==TEXT("dispatch.authored_resolved") ||
        Event.EventType==TEXT("dispatch.return_ordered") || Event.EventType==TEXT("dispatch.participants_recovered") ||
        Event.EventType==TEXT("world.strategic_resolved") || Event.EventType==TEXT("ecology.source_surveyed"))) || Event.EventType==TEXT("ecology.source_extracted") ||
        Event.EventType==TEXT("ecology.source_harvested") || Event.EventType==TEXT("ecology.source_reintroduced"); }))
        bGatheringRefresh=true;
}

void UOGGate12NativeRulerWidget::BuildGathering(UOGGate12RulerSessionSubsystem& Session,const FOGTerritorySummaryViewModel& Holding)
{
    if (GatheringRulerId!=Session.BoundRulerId || GatheringTerritoryId!=Holding.TerritoryId)
    {
        ResetGathering(); GatheringRulerId=Session.BoundRulerId; GatheringTerritoryId=Holding.TerritoryId;
    }
    AddAction(Content,bGatheringOpen?TEXT("CLOSE DISPATCH ORDERS"):TEXT("DISPATCH ORDERS"),TEXT("gathering/toggle"));
    if (!bGatheringOpen) return;
    if (!GatheringFeedback.IsEmpty()) AddMessage(Content,GatheringFeedback,17,GatheringText);

    auto* Core=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
    auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    if (!Store) return;
    FOGGatheringDispatch Dispatch(*Store);
    FString Error;
    const int64 Tick=Core->GetCanonicalWorldTick();
    if (GatheringRequest.IsValid() && GatheringRecallOrder.IsValid())
    {
        FOGDispatchReview Review;
        if (Dispatch.ReviewOrder(Session.BoundRulerId,GatheringRecallOrder,Tick,Review,Error) &&
            Review.bCanRecall && Review.Revision==GatheringRecallRevision)
        {
            AddMessage(Content,TEXT("CALL BACK THE PARTY?"),22,GatheringGold);
            AddMessage(Content,Review.Name,18,GatheringText);
            AddMessage(Content,PartyName(Session,Review.ParticipantIds),17,GatheringText);
            AddMessage(Content,TEXT("Work stops now. Completed milestones and spent resources stay as they are."),17,GatheringText);
            for (const auto& Result:Review.Milestones) AddMessage(Content,Result,16,GatheringMuted);
            FString ReturnTime=TEXT("The party remains assigned until world tick ")+FText::AsNumber(Review.Deadline).ToString();
            if (Review.RecoveryDuration>0)
                ReturnTime+=TEXT(", then recovers for ")+FText::AsNumber(Review.RecoveryDuration).ToString()+TEXT(" ticks");
            AddMessage(Content,ReturnTime+TEXT("."),16,GatheringText);
            AddAction(Content,TEXT("CALL BACK"),TEXT("gathering/return-confirm/")+GatheringRequest.ToString());
            AddAction(Content,TEXT("KEEP CURRENT ORDERS"),TEXT("gathering/cancel"));
            return;
        }
        GatheringRequest={}; GatheringRecallOrder={}; GatheringRecallRevision=-1;
        AddMessage(Content,TEXT("The party's orders changed. Review its latest progress before calling it back."),16,GatheringMuted);
    }
    AddMessage(Content,TEXT("PARTIES AND REPORTS"),20,GatheringGold);
    TArray<FOGDispatchRecord> Orders;
    if (!Dispatch.ReadOrders(Session.BoundRulerId,Orders,Error))
        AddMessage(Content,TEXT("The latest orders could not be read. Reopen this holding to try again."),16,GatheringMuted);
    else if (Orders.IsEmpty()) AddMessage(Content,TEXT("No parties have been dispatched."),16,GatheringMuted);
    else
    {
        int32 Total=0;
        for (const auto& Order:Orders) if (Order.Status!=EOGDispatchStatus::Active) ++Total;
        const int32 LastPage=Total>0?(Total-1)/DispatchHistoryPageSize:0;
        GatheringHistoryPage=FMath::Clamp(GatheringHistoryPage,0,LastPage);
        const auto ShowOrder=[&](const FOGDispatchRecord& Order)
        {
            FOGDispatchReview Review;
            if (!Dispatch.ReviewOrder(Session.BoundRulerId,Order.DispatchId,Tick,Review,Error))
            {
                AddMessage(Content,TEXT("This party's latest report is unavailable."),16,GatheringMuted);
                return;
            }
            AddMessage(Content,FString(DispatchTypeName(Order.Type))+TEXT("  /  ")+Review.Name,18,GatheringGold);
            AddMessage(Content,PartyName(Session,Order.ParticipantEntityIds)+TEXT("\n")+Review.Outcome,17,GatheringText);
            for (const auto& Result:Review.Milestones) AddMessage(Content,Result,16,GatheringMuted);
            if (Review.NextMilestone>=0)
                AddMessage(Content,Review.NextMilestone<=Tick?FString(TEXT("Awaiting the next report.")):
                    TEXT("Next milestone at world tick ")+FText::AsNumber(Review.NextMilestone).ToString()+TEXT("."),16,GatheringMuted);
            if (Review.RecoveryUntil>=0)
                AddMessage(Content,TEXT("Recovering until world tick ")+FText::AsNumber(Review.RecoveryUntil).ToString()+TEXT("."),16,GatheringMuted);
            if (Review.bCanRecall && !GatheringRequest.IsValid())
                AddAction(Content,TEXT("REVIEW RETURN"),TEXT("gathering/return-review/")+Order.DispatchId.ToString());
        };
        for (const auto& Order:Orders) if (Order.Status==EOGDispatchStatus::Active) ShowOrder(Order);
        int32 Completed=0;
        for (const auto& Order:Orders)
        {
            if (Order.Status==EOGDispatchStatus::Active) continue;
            if (Completed++/DispatchHistoryPageSize==GatheringHistoryPage) ShowOrder(Order);
        }
        if (!GatheringRequest.IsValid() && LastPage>0)
        {
            if (GatheringHistoryPage>0) AddAction(Content,TEXT("NEWER REPORTS"),TEXT("gathering/newer"));
            if (GatheringHistoryPage<LastPage) AddAction(Content,TEXT("OLDER REPORTS"),TEXT("gathering/older"));
        }
    }
    if (GatheringRequest.IsValid())
    {
        const auto* Definition=FOGGatheringDispatch::FindDefinition(PendingGathering.DefinitionId);
        FOGGatheringDispatchQuote Fresh;
        if (Definition && !GatheringParticipants.Contains(Session.SelectedManifestationId) &&
            Dispatch.PreviewParty(*Definition,Session.BoundRulerId,Holding.TerritoryId,GatheringParticipants,
                Core->GetCanonicalWorldTick(),Fresh,Error) && Fresh.bCanStart && Fresh.Token==PendingGathering.Token)
        {
            AddMessage(Content,Fresh.Name,22,GatheringGold);
            AddMessage(Content,PartyName(Session,Fresh.ParticipantIds)+TEXT("  /  ")+
                DispatchTypeName(Fresh.Type),18,GatheringText);
            if (Fresh.Amount>0)
                AddMessage(Content,Fresh.ResourceName+TEXT(" × ")+FText::AsNumber(Fresh.Amount).ToString(),18,GatheringText);
            AddMessage(Content,TEXT("Duration: ")+FText::AsNumber(Fresh.Duration).ToString()+
                TEXT(" world ticks."),16,GatheringMuted);
            if (Fresh.Type==EOGDispatchType::Gathering)
                AddMessage(Content, Fresh.Ecology.OriginalId.IsEmpty()
                    ? TEXT("Collection depends on the holding and its remaining stock at arrival.")
                    : TEXT("The party will collect from the surveyed source if it remains secured and available."),16,GatheringMuted);
            else
            {
                AddMessage(Content,Fresh.Briefing,17,GatheringText);
                AddMessage(Content,Fresh.RiskDescription,16,GatheringMuted);
                if (Fresh.Risk>Fresh.RiskTolerance)
                    AddMessage(Content,TEXT("The authored risk policy calls for return without completing this order."),
                        16,GatheringMuted);
                for (const FString& Objective:Fresh.ObjectiveNames)
                    AddMessage(Content,Objective,16,GatheringText);
            }
            AddAction(Content,TEXT("DISPATCH"),TEXT("gathering/confirm/")+GatheringRequest.ToString());
            AddAction(Content,TEXT("CANCEL"),TEXT("gathering/cancel"));
            return;
        }
        GatheringRequest=FOGEntityId(); PendingGathering=FOGGatheringDispatchQuote();
        AddMessage(Content,Error.IsEmpty()?FString(TEXT("The dispatch changed. Review it again.")):Error,16,GatheringMuted);
    }

    auto* Library=UOGDefinitionLibrary::Get();
    TArray<UDataAsset*> Assets;
    if (Library) Library->List(TEXT("gathering_dispatch"),UOGGatheringDispatchDefinition::StaticClass(),Assets);
    Assets.RemoveAll([&](const UDataAsset* Asset)
    { return CastChecked<UOGGatheringDispatchDefinition>(Asset)->LocationId!=Holding.RootLocationId; });
    if (Assets.IsEmpty())
    { AddMessage(Content,TEXT("No dispatch orders are available from this holding."),16,GatheringMuted); return; }

    AddMessage(Content,FString::Printf(TEXT("DISPATCH PARTY / %d SELECTED"),GatheringParticipants.Num()),20,GatheringGold);
    for (const auto& Participant:GatheringParticipants)
        AddAction(Content,TEXT("REMOVE / ")+CopyName(Session,Participant),
            TEXT("gathering/participant/")+Participant.ToString());

    TSet<FOGEntityId> Assigned;
    if (!FOGGatheringDispatch::ReadAssignedParticipants(*Store,Assigned,Error))
    {
        AddMessage(Content,Error,16,GatheringMuted);
        return;
    }
    for (const auto& Identity:Session.OwnedRoster)
        for (const auto& Copy:Identity.Manifestations)
        {
            if (Copy.bLocked || Copy.ManifestationId==Session.SelectedManifestationId ||
                GatheringParticipants.Contains(Copy.ManifestationId) || Assigned.Contains(Copy.ManifestationId)) continue;
            AddAction(Content,TEXT("ADD / ")+CopyName(Session,Copy.ManifestationId),
                TEXT("gathering/participant/")+Copy.ManifestationId.ToString());
        }
    if (GatheringParticipants.Contains(Session.SelectedManifestationId))
    {
        AddMessage(Content,TEXT("Remove the character you currently control from the party."),16,GatheringMuted);
        return;
    }

    bool bVisibleOrder=false;
    for (const auto* Asset:Assets)
    {
        const auto* Definition=CastChecked<UOGGatheringDispatchDefinition>(Asset);
        FOGGatheringDispatchQuote Quote;
        if (!Dispatch.PreviewParty(*Definition,Session.BoundRulerId,Holding.TerritoryId,GatheringParticipants,
            Core->GetCanonicalWorldTick(),Quote,Error) || !Quote.bVisible) continue;
        bVisibleOrder=true;
        const FString PartyLimit=Quote.MinimumPartySize==Quote.MaximumPartySize
            ? FString::Printf(TEXT("%d"),Quote.MinimumPartySize)
            : FString::Printf(TEXT("%d–%d"),Quote.MinimumPartySize,Quote.MaximumPartySize);
        FString Label=FString(DispatchTypeName(Quote.Type))+TEXT(" / ")+Quote.Name+
            TEXT(" / party size ")+PartyLimit;
        if (Quote.Amount>0)
            Label+=TEXT(" / ")+Quote.ResourceName+TEXT(" × ")+FText::AsNumber(Quote.Amount).ToString();
        if (Quote.bCanStart)
            AddAction(Content,Label,TEXT("gathering/review/")+Quote.DefinitionId.ToString());
        else AddMessage(Content,Label+TEXT(" / ")+Quote.Reason,16,GatheringMuted);
    }
    if (!bVisibleOrder)
        AddMessage(Content,TEXT("No known orders are available for this character."),16,GatheringMuted);
}

void UOGGate12NativeRulerWidget::HandleGatheringAction(const FString& Action,UOGGate12RulerSessionSubsystem& Session)
{
    if (bGatheringBusy || !Session.IsBoundToStoredRuler() || Session.CurrentDestination!=EOGRulerPrimaryDestination::Territory ||
        GatheringRulerId!=Session.BoundRulerId || GatheringTerritoryId!=SelectedTerritoryId) return;
    TGuardValue<bool> Busy(bGatheringBusy,true);
    if (Action==TEXT("gathering/toggle"))
    {
        bGatheringOpen=!bGatheringOpen;
        GatheringRequest=FOGEntityId(); PendingGathering=FOGGatheringDispatchQuote(); GatheringFeedback.Reset();
        GatheringRecallOrder={}; GatheringRecallRevision=-1; GatheringHistoryPage=0;
        BuildCurrentPage(); return;
    }
    if (!bGatheringOpen) return;
    const auto* Holding=Session.TerritoryProjection.Territories.FindByPredicate(
        [&](const auto& Row){return Row.TerritoryId==GatheringTerritoryId;});
    auto* Core=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
    auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    auto* Clock=Core?Core->GetCanonicalClockRuntime():nullptr;
    if (!Holding || !Store || !Clock) return;
    FOGGatheringDispatch Dispatch(*Store);
    FString Error;
    if (Action.StartsWith(TEXT("gathering/return-confirm/")))
    {
        if (!GatheringRequest.IsValid() || !GatheringRecallOrder.IsValid() ||
            Action!=TEXT("gathering/return-confirm/")+GatheringRequest.ToString()) return;
        const auto Request=GatheringRequest;
        const auto Order=GatheringRecallOrder;
        const int64 Revision=GatheringRecallRevision;
        GatheringRequest={}; GatheringRecallOrder={}; GatheringRecallRevision=-1;
        GatheringFeedback=Dispatch.Recall(Session.BoundRulerId,Order,Revision,Request,*Clock,Error)
            ? TEXT("Return ordered. Other parties keep their orders.")
            : TEXT("The party could not be recalled. Review its latest report.");
    }
    else if (Action.StartsWith(TEXT("gathering/confirm/")))
    {
        if (GatheringRecallOrder.IsValid() || !GatheringRequest.IsValid() || Action!=TEXT("gathering/confirm/")+GatheringRequest.ToString() ||
            PendingGathering.ParticipantIds!=GatheringParticipants ||
            GatheringParticipants.Contains(Session.SelectedManifestationId)) return;
        const auto Review=PendingGathering; const auto Request=GatheringRequest;
        GatheringRequest=FOGEntityId(); PendingGathering=FOGGatheringDispatchQuote();
        if (Dispatch.Start(Review,Request,*Clock,Error))
        {
            GatheringParticipants.Reset();
            GatheringFeedback=Error.IsEmpty()?TEXT("Party dispatched."):Error;
        }
        else GatheringFeedback=Error;
    }
    else
    {
        GatheringRequest=FOGEntityId(); PendingGathering=FOGGatheringDispatchQuote(); GatheringFeedback.Reset();
        GatheringRecallOrder={}; GatheringRecallRevision=-1;
        const FString ParticipantPrefix=TEXT("gathering/participant/"),ReviewPrefix=TEXT("gathering/review/");
        const FString ReturnPrefix=TEXT("gathering/return-review/");
        if (Action.StartsWith(ReturnPrefix))
        {
            FGuid Guid;
            FOGDispatchReview Review;
            if (FGuid::Parse(Action.Mid(ReturnPrefix.Len()),Guid) && Guid.IsValid() &&
                Dispatch.ReviewOrder(Session.BoundRulerId,FOGEntityId(Guid),Core->GetCanonicalWorldTick(),Review,Error) &&
                Review.bCanRecall)
            {
                GatheringRecallOrder=Review.DispatchId;
                GatheringRecallRevision=Review.Revision;
                GatheringRequest=FOGEntityId::NewId();
            }
            else GatheringFeedback=TEXT("The party can no longer be called back.");
        }
        else if (Action==TEXT("gathering/newer")) GatheringHistoryPage=FMath::Max(0,GatheringHistoryPage-1);
        else if (Action==TEXT("gathering/older")) ++GatheringHistoryPage;
        else if (Action.StartsWith(ParticipantPrefix))
        {
            FGuid Guid;
            if (FGuid::Parse(Action.Mid(ParticipantPrefix.Len()),Guid) && Guid.IsValid())
            {
                const FOGEntityId Participant(Guid);
                if (GatheringParticipants.RemoveSingle(Participant)==0 && Participant!=Session.SelectedManifestationId)
                {
                    const bool bOwnedSelectable=Session.OwnedRoster.ContainsByPredicate([&](const auto& Identity)
                    {
                        return Identity.Manifestations.ContainsByPredicate([&](const auto& Copy)
                        { return Copy.ManifestationId==Participant && !Copy.bLocked; });
                    });
                    bool Assigned=false;
                    if (bOwnedSelectable && FOGGatheringDispatch::IsAssigned(
                        *Store,Session.BoundRulerId,Participant,Assigned,Error) && !Assigned)
                        GatheringParticipants.Add(Participant);
                    GatheringFeedback=Error;
                }
            }
        }
        else if (Action.StartsWith(ReviewPrefix) && !GatheringParticipants.Contains(Session.SelectedManifestationId))
        {
            const auto* Definition=FOGGatheringDispatch::FindDefinition(FOGContentId(Action.Mid(ReviewPrefix.Len())));
            FOGGatheringDispatchQuote Review;
            if (Definition && Definition->LocationId==Holding->RootLocationId &&
                Dispatch.PreviewParty(*Definition,Session.BoundRulerId,Holding->TerritoryId,GatheringParticipants,
                    Core->GetCanonicalWorldTick(),Review,Error))
            {
                if (Review.bCanStart) { PendingGathering=MoveTemp(Review); GatheringRequest=FOGEntityId::NewId(); }
                else Error=Review.Reason;
            }
            GatheringFeedback=Error;
        }
        else if (Action!=TEXT("gathering/cancel")) return;
    }
    BuildCurrentPage();
}
