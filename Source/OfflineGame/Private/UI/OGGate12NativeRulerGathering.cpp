#include "UI/OGGate12NativeRulerWidget.h"

#include "Engine/GameInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Persistence/OGWorldStore.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGReportPresentation.h"
#include "UI/OGUiViewModelService.h"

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

// A command relationship is not an entitlement to inspect an individual's
// private dossier. Cache only the visible spelling for this one projection.
struct FDispatchLabels
{
    IOGWorldStore& Store;
    FOGEntityId Ruler;
    int64 Tick;
    TMap<FOGEntityId,FString> Names;
    int32 AnonymousCount=0;

    FDispatchLabels(IOGWorldStore& InStore,const UOGGate12RulerSessionSubsystem& Session,int64 InTick)
        : Store(InStore), Ruler(Session.BoundRulerId), Tick(InTick)
    {
        int32 Index=0;
        for (const auto& Identity:Session.OwnedRoster)
        {
            ++Index;
            FString Display=Identity.DisplayNameKey;
            if (Display.IsEmpty() || Display==Identity.IdentityId.ToString())
                Display=FString::Printf(TEXT("Character %d"),Index);
            const FString Title=UOGNativeUiContentDefinition::LabelOr(TEXT("identity"),Identity.IdentityId,
                FText::FromString(Display)).ToString();
            for (int32 I=0;I<Identity.Manifestations.Num();++I)
            {
                const auto& Copy=Identity.Manifestations[I];
                FString Label=Title;
                if (Identity.Manifestations.Num()>1) Label+=FString::Printf(TEXT(" / copy %d"),I+1);
                if (!Copy.BuildLabel.IsEmpty()) Label+=TEXT(" / ")+Copy.BuildLabel;
                Names.Add(Copy.ManifestationId,MoveTemp(Label));
            }
        }
    }

    FString Name(const FOGEntityId& Member)
    {
        if (const auto* Cached=Names.Find(Member)) return *Cached;
        FString Label,Error;
        int64 Newest=-1;
        for (const TCHAR* Spelling:{TEXT("display_name"),TEXT("entity.name"),TEXT("identity.name"),TEXT("name")})
        {
            FOGKnowledgeFactRecord Fact;
            bool Found=false,Visible=false;
            if (!Store.TryReadKnowledgeFact(Ruler,FName(Spelling),Member,Found,Fact,Error))
            { Label.Reset(); break; }
            if (!Found || Fact.OwnerEntityId!=Ruler || Fact.SubjectEntityId!=Member || Fact.FactKey!=FName(Spelling) ||
                Fact.BeliefState!=TEXT("confirmed") || Fact.UpdatedWorldTick>Tick || Fact.LearnedWorldTick>Tick ||
                Fact.UpdatedWorldTick<=Newest) continue;
            if (!FOGUiViewModelService::VerifyProjectedKnowledgeFact(Store,Fact,Tick,Visible,Error))
            { Label.Reset(); break; }
            if (!Visible) continue;
            FString Candidate=FOGReportPresentation::KnowledgeText(Fact.ValueJson);
            if (Candidate.IsEmpty()) continue;
            Label=MoveTemp(Candidate);
            Newest=Fact.UpdatedWorldTick;
        }
        if (Label.IsEmpty()) Label=FString::Printf(TEXT("Party member %d"),++AnonymousCount);
        Names.Add(Member,Label);
        return Label;
    }

    FString Party(const TArray<FOGEntityId>& Members)
    {
        TArray<FString> Labels;
        for (const auto& Member:Members) Labels.Add(Name(Member));
        return FString::Join(Labels,TEXT(", "));
    }
};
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
    FDispatchLabels Labels(*Store,Session,Tick);
    if (GatheringRequest.IsValid() && GatheringRecallOrder.IsValid())
    {
        FOGDispatchReview Review;
        if (Dispatch.ReviewOrder(Session.BoundRulerId,GatheringRecallOrder,Tick,Review,Error) &&
            Review.bCanRecall && Review.Revision==GatheringRecallRevision)
        {
            AddMessage(Content,TEXT("CALL BACK THE PARTY?"),22,GatheringGold);
            AddMessage(Content,Review.Name,18,GatheringText);
            AddMessage(Content,Labels.Party(Review.ParticipantIds),17,GatheringText);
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
            AddMessage(Content,Labels.Party(Order.ParticipantEntityIds)+TEXT("\n")+Review.Outcome,17,GatheringText);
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
            AddMessage(Content,Labels.Party(Fresh.ParticipantIds)+TEXT("  /  ")+
                DispatchTypeName(Fresh.Type),18,GatheringText);
            if (Fresh.Amount>0)
                AddMessage(Content,Fresh.ResourceName+TEXT(" × ")+FText::AsNumber(Fresh.Amount).ToString(),18,GatheringText);
            AddMessage(Content,TEXT("Duration: ")+FText::AsNumber(Fresh.Duration).ToString()+
                TEXT(" world ticks."),16,GatheringMuted);
            if (Definition->ParticipantRecoveryWorldTicks>0)
                AddMessage(Content,TEXT("After returning, the party needs ")+
                    FText::AsNumber(Definition->ParticipantRecoveryWorldTicks).ToString()+
                    TEXT(" more ticks to recover before accepting another assignment."),16,GatheringMuted);
            if (Fresh.Type==EOGDispatchType::Gathering)
                AddMessage(Content, Fresh.Ecology.OriginalId.IsEmpty()
                    ? TEXT("Collection depends on the holding and its remaining stock at arrival.")
                    : TEXT("The party will collect from the surveyed source if it remains secured and available."),16,GatheringMuted);
            else
            {
                AddMessage(Content,Fresh.Briefing,17,GatheringText);
                AddMessage(Content,Fresh.RiskDescription,16,GatheringMuted);
                if (Fresh.Risk>Fresh.RiskTolerance)
                    AddMessage(Content,TEXT("The risk exceeds the permitted level. This party will return without completing the order."),
                        16,GatheringMuted);
                for (const FString& Objective:Fresh.ObjectiveNames)
                    AddMessage(Content,Objective,16,GatheringText);
                if (Fresh.bHasJourney)
                {
                    AddMessage(Content,TEXT("ROUND TRIP"),16,GatheringGold);
                    AddMessage(Content,TEXT("The whole party must arrive before work begins. The last milestone or a recall starts the return. The deadline ends the assignment, not a guarantee of arrival."),16,GatheringMuted);
                    if (Fresh.bNeedsArrivalWitness)
                        AddMessage(Content,TEXT("A crossing requires a real arrival. Reach the marked passage with the assigned traveler after its travel time."),16,GatheringMuted);
                    for (const auto& Term:Fresh.JourneyTerms)
                    {
                        const FString Name=UOGNativeUiContentDefinition::LabelOr(TEXT("resource"),Term.Resource,
                            FText::FromString(TEXT("supplies"))).ToString();
                        const FString What=Term.bSupply?TEXT("Loaded from the holding"):Term.bHomeward?
                            TEXT("Return fare from your reserves"):TEXT("Outward fare from your reserves");
                        AddMessage(Content,Labels.Name(Term.Participant)+TEXT(" · ")+What+TEXT(": ")+Name+
                            TEXT(" × ")+FText::AsNumber(Term.Amount).ToString(),16,GatheringText);
                    }
                    if (!Fresh.JourneyTerms.IsEmpty())
                        AddMessage(Content,TEXT("Fares are paid at each departure. A shortfall can prevent return. Loaded goods stay with their carrier until handed over."),16,GatheringMuted);
                }
                const auto StoreName=[&](FName Binding)->FString
                {
                    if (Binding==TEXT("origin")) return TEXT("this holding");
                    if (Binding==TEXT("actor") || Binding==TEXT("issuer")) return TEXT("your reserves");
                    if (Binding==TEXT("target") || Binding==TEXT("location")) return TEXT("the destination");
                    for (int32 Index=0;Index<Fresh.ParticipantIds.Num();++Index)
                        if (Binding==FName(*FString::Printf(TEXT("participant_%d"),Index)))
                            return Labels.Name(Fresh.ParticipantIds[Index]);
                    return TEXT("mission stores");
                };
                TArray<int32> Steps;
                for (int32 Index=0;Index<Definition->MissionStages.Num();++Index) Steps.Add(Index);
                Steps.StableSort([&](int32 A,int32 B)
                    { return Definition->MissionStages[A].OffsetWorldTicks<Definition->MissionStages[B].OffsetWorldTicks; });
                for (const int32 Index:Steps)
                {
                    const auto& Stage=Definition->MissionStages[Index];
                    const auto* Objective=Definition->Objectives.FindByPredicate(
                        [&](const auto& Entry){return Entry.ObjectiveId==Stage.ObjectiveId;});
                    if (!Objective) continue;
                    AddMessage(Content,TEXT("+")+FText::AsNumber(Stage.OffsetWorldTicks).ToString()+
                        TEXT(" ticks / ")+Objective->DisplayName.ToString(),16,GatheringGold);
                    for (const auto& Transfer:Stage.ResourceTransfers)
                    {
                        const FString Resource=UOGNativeUiContentDefinition::LabelOr(TEXT("resource"),
                            Transfer.ResourceId,FText::FromString(TEXT("supplies"))).ToString();
                        AddMessage(Content,TEXT("On success: ")+Resource+TEXT(" × ")+FText::AsNumber(Transfer.Amount).ToString()+
                            TEXT(" from ")+StoreName(Transfer.SourceBinding)+TEXT(" to ")+StoreName(Transfer.DestinationBinding)+
                            TEXT("."),16,GatheringMuted);
                    }
                    if (Stage.bAbortOnFailure || Stage.RiskBps>Fresh.RiskTolerance)
                        AddMessage(Content,Stage.RiskBps>Fresh.RiskTolerance?
                            TEXT("Exceeds the risk limit. The party will turn back here if it reaches this step."):
                            TEXT("The party will turn back if this step fails."),16,GatheringMuted);
                }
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
    for (int32 I=0;I<GatheringParticipants.Num();++I)
    {
        const auto& Participant=GatheringParticipants[I];
        const FString Name=Labels.Name(Participant);
        AddAction(Content,FString::Printf(TEXT("%d. %s  /  REMOVE"),I+1,*Name),
            TEXT("gathering/participant/")+Participant.ToString());
        if (I>0)
            AddAction(Content,TEXT("MOVE UP / ")+Name,TEXT("gathering/move-up/")+Participant.ToString());
    }
    TArray<FOGDispatchMember> Roster;
    if (!FOGGatheringDispatch::ReadCommandRoster(*Store,Session.BoundRulerId,Tick,Roster,Error))
    {
        AddMessage(Content,TEXT("The available party list could not be refreshed."),16,GatheringMuted);
        return;
    }
    for (const auto& Member:Roster)
    {
        if (Member.bLocked || Member.bAssigned || Member.EntityId==Session.SelectedManifestationId ||
            GatheringParticipants.Contains(Member.EntityId)) continue;
        AddAction(Content,TEXT("ADD / ")+Labels.Name(Member.EntityId),
            TEXT("gathering/participant/")+Member.EntityId.ToString());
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
        if (GatheringParticipants.IsEmpty())
            AddAction(Content,TEXT("SUGGEST A PARTY / ")+Quote.Name,TEXT("gathering/suggest/")+Quote.DefinitionId.ToString());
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
        const FString MovePrefix=TEXT("gathering/move-up/"),SuggestPrefix=TEXT("gathering/suggest/");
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
        else if (Action.StartsWith(MovePrefix))
        {
            FGuid Guid;
            if (!FGuid::Parse(Action.Mid(MovePrefix.Len()),Guid) || !Guid.IsValid()) return;
            const int32 Index=GatheringParticipants.IndexOfByKey(FOGEntityId(Guid));
            if (Index>0) GatheringParticipants.Swap(Index-1,Index);
        }
        else if (Action.StartsWith(SuggestPrefix) && GatheringParticipants.IsEmpty())
        {
            const auto* Definition=FOGGatheringDispatch::FindDefinition(FOGContentId(Action.Mid(SuggestPrefix.Len())));
            const int64 Tick=Core->GetCanonicalWorldTick();
            FOGGatheringDispatchQuote Visible,Suggestion;
            if (!Definition || Definition->LocationId!=Holding->RootLocationId ||
                !Dispatch.PreviewParty(*Definition,Session.BoundRulerId,Holding->TerritoryId,{},Tick,Visible,Error) ||
                !Visible.bVisible) return;
            if (!Dispatch.SelectParty(*Definition,Session.BoundRulerId,Holding->TerritoryId,Tick,Suggestion,Error,
                Session.SelectedManifestationId))
                GatheringFeedback=TEXT("A party could not be suggested. Choose members manually.");
            else if (Suggestion.bVisible && Suggestion.bCanStart)
            {
                GatheringParticipants=Suggestion.ParticipantIds;
                GatheringFeedback=TEXT("Suggested party for ")+Suggestion.Name+TEXT(". Adjust the order or review it before dispatch.");
            }
            else GatheringFeedback=Suggestion.Reason.IsEmpty()?TEXT("No available party fits this order."):Suggestion.Reason;
        }
        else if (Action.StartsWith(ParticipantPrefix))
        {
            FGuid Guid;
            if (FGuid::Parse(Action.Mid(ParticipantPrefix.Len()),Guid) && Guid.IsValid())
            {
                const FOGEntityId Participant(Guid);
                if (GatheringParticipants.RemoveSingle(Participant)==0 && Participant!=Session.SelectedManifestationId)
                {
                    TArray<FOGDispatchMember> Roster;
                    if (FOGGatheringDispatch::ReadCommandRoster(*Store,Session.BoundRulerId,
                        Core->GetCanonicalWorldTick(),Roster,Error) && Roster.ContainsByPredicate([&](const auto& Member)
                        { return Member.EntityId==Participant && !Member.bLocked && !Member.bAssigned; }))
                        GatheringParticipants.Add(Participant);
                    else GatheringFeedback=TEXT("That party member is no longer available.");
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
