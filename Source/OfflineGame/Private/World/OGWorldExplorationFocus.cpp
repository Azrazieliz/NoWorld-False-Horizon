#include "World/OGWorldExplorationFocus.h"
#include "World/OGWorldExplorationPoint.h"
#include "World/OGWorldExplorationService.h"
#include "World/OGWorldConstructionComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "OGSovereigntyJson.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGStartingRegionPresentation.h"
#include "World/OGPackagedWorldSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGNativeUiContent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"

bool FOGExplorationChoice::operator==(const FOGExplorationChoice& Other) const
{ return Point==Other.Point && ExistingOperation==Other.ExistingOperation && Contact==Other.Contact; }

bool FOGExplorationFocus::SameContact(const FOGExplorationFocus& Other) const
{
    return WasPresented() && Point.IsValid() && Body.IsValid() && Point==Other.Point && Body==Other.Body &&
        Definition==Other.Definition && Location==Other.Location && Actor==Other.Actor && Ruler==Other.Ruler &&
        ExistingOperation==Other.ExistingOperation && Revision==Other.Revision && Arrival==Other.Arrival && Contact==Other.Contact;
}

namespace
{
FString ExplorationVerb(const UOGWorldExplorationPoint& Point,const UOGWorldExplorationDefinition& Definition)
{
    if (!Point.ManualPrompt.IsEmpty()) return Point.ManualPrompt.ToString();
    if (Point.bArrivalPoint) return TEXT("Arrive");
    if (Definition.ActionKind==TEXT("survey")) return TEXT("Survey");
    if (Definition.ActionKind==TEXT("traverse")) return TEXT("Cross");
    return TEXT("Examine");
}

// Keep the one existing action chip. Each press advances through a real
// commitment, never a hidden conversion of aim, overlap or a camera gesture
// into a paid order. Arrival does not collect the departure cost a second time.
FString ExplorationReview(const UOGWorldExplorationDefinition& Definition,int32 Step)
{
    for (const auto& Cost:Definition.Costs)
    {
        if (Cost.Amount<=0 || Step--!=0) continue;
        const auto Label=UOGNativeUiContentDefinition::LabelOr(TEXT("resource"),
            Cost.ResourceId,FText::FromString(TEXT("supplies")));
        return TEXT("Spend ")+FText::AsNumber(Cost.Amount).ToString()+TEXT(" ")+Label.ToString();
    }
    if (Definition.AdmissionRequestedIrreversibleLossBps>0 && Step--==0)
        return TEXT("Risk of lasting loss");
    if (Definition.DurationTicks>0 && Step==0)
        return FText::AsNumber(Definition.DurationTicks).ToString()+
            (Definition.bLocalDuration?TEXT(" local ticks"):TEXT(" World ticks"));
    return {};
}
}

bool UOGWorldExplorationPoint::DescribeApproach(FOGExplorationFocus& Out) const
{
    const auto* Source=Construction.Get();
    const auto* Runtime=Source?Source->Core.Get():nullptr;
    if (!Source || !Runtime || !Runtime->IsCoreReady() || !Source->OwnsLandmark(*this,true)) return false;
    const int64 Now=Runtime->GetCanonicalWorldTick();
    FOGExplorationFocus Key=Out;
    Key.ExistingOperation=CachedApproach.ExistingOperation;
    if (ApproachGeneration!=Source->InteractionGeneration || ApproachTick!=Now || !CachedApproach.SameContact(Key))
    {
        auto* Store=Source->Core->GetWorldStore();
        if (!Store || Store->IsWriteTransactionActive()) return false;
        FString Error; FOGWorldPresenceRecord Current; bool Present=false;
        if (!Store->TryReadWorldPresence(Out.Actor,Present,Current,Error)) return false;
        const bool Here=Present && Current.EntityId==Out.Actor && Current.LocationId==Landmark.Origin &&
            Current.UpdatedWorldTick<=Now;
        int64 Created=0,Due=-1;
        TSharedPtr<FJsonObject> State;
        FOGEntityId Operation;
        if (Here && !FOGWorldExplorationService(*Store).FindNativeAction(Out.Ruler,Out.Actor,DefinitionId,
            Landmark.Site,Operation,State,Created,Error)) return false;
        if (Operation.IsValid() && (!State || !OGSovereigntyJson::Integer(State,TEXT("earliest_tick"),Due,-1) || Due<0)) return false;
        CachedApproach=Out; CachedApproach.ExistingOperation=Operation;
        ApproachGeneration=Source->InteractionGeneration; ApproachTick=Now; Earliest=Due; bCanApproach=Here;
    }
    Out.ExistingOperation=CachedApproach.ExistingOperation;
    return bCanApproach;
}

FString UOGWorldExplorationPoint::DescribeManualFocus(FOGExplorationFocus& Out) const
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Definition=Library?Cast<UOGWorldExplorationDefinition>(
        Library->Resolve(UOGWorldExplorationDefinition::SystemId(),DefinitionId)):nullptr;
    if (!Definition || bActivateOnOverlap) return {};
    Out.Definition=DefinitionId; Out.Revision=Library->GetRevision();
    Out.Contact=ContactRevision; Out.Arrival=bArrivalPoint;
    if (Landmark.Site.IsValid())
    {
        Out.Location=Landmark.Site;
        if (LandmarkAction.Get()!=Definition || !DescribeApproach(Out)) return {};
    }
    else Out.Location=bArrivalPoint && Definition->DestinationLocationId.IsValid()?
        Definition->DestinationLocationId:Definition->OriginLocationId;
    if (!Out.Location.IsValid()) return {};
    const auto Verb=ExplorationVerb(*this,*Definition);
    if (bArrivalPoint) return Verb;
    if (Out.ExistingOperation.IsValid())
    {
        if (Earliest>ApproachTick)
            return Verb+TEXT(" · ")+FText::AsNumber(Earliest-ApproachTick).ToString()+TEXT(" World ticks");
        return (Definition->ActionKind==TEXT("traverse")?TEXT("Finish: "):TEXT("Recheck: "))+Verb;
    }
    Out.ReviewStep=Review.SameContact(Out)?Review.ReviewStep:0;
    const auto Detail=ExplorationReview(*Definition,Out.ReviewStep);
    if (Out.ReviewStep==0) return Detail.IsEmpty()?Verb:TEXT("Review: ")+Verb;
    Out.ReviewLine=ExplorationReview(*Definition,Out.ReviewStep-1);
    if (Out.ReviewLine.IsEmpty()) return {};
    Out.bFinalStep=Detail.IsEmpty();
    return Detail.IsEmpty()?TEXT("Confirm: ")+Verb:TEXT("Next: ")+Verb;
}

void UOGWorldExplorationPoint::CancelManualFocus(const FOGExplorationFocus& Presented)
{
    if (Presented.Point.Get()!=this || Presented.ReviewStep<=0 || Presented.ReviewStep!=Review.ReviewStep ||
        Presented.Contact!=ContactRevision || !Review.SameContact(Presented)) return;
    Review={}; ++ContactRevision;
}

bool UOGWorldExplorationPoint::CycleExplorationFocus(const FOGExplorationFocus& Presented)
{
    if (Presented.Point.Get()!=this || Presented.ReviewStep!=0 || Presented.ChoiceCount<2 ||
        Presented.ChoiceCount!=Presented.Choices.Num() || !Presented.Choices.IsValidIndex(Presented.ChoiceOrdinal) ||
        !Presented.Body.IsValid()) return false;
    auto* Character=Cast<AOGWorldPrototypeCharacter>(Presented.Body->GetOwner());
    FOGExplorationFocus Current;
    if (!IsValid(Character) || !Character->ReadHarvestPrompt().IsEmpty() ||
        Character->ReadExplorationPrompt(Current).IsEmpty() || !Current.SameContact(Presented) ||
        Current.ReviewStep!=0 || Current.ChoiceOrdinal!=Presented.ChoiceOrdinal || Current.Choices!=Presented.Choices) return false;
    const auto& Choice=Current.Choices[(Current.ChoiceOrdinal+1)%Current.Choices.Num()];
    auto* Next=Choice.Point.Get();
    if (!IsValid(Next)) return false;
    FOGExplorationFocus Selected;
    Selected.Point=Next; Selected.Body=Current.Body; Selected.Actor=Current.Actor; Selected.Ruler=Current.Ruler;
    if (Next->DescribeManualFocus(Selected).IsEmpty() || Selected.Contact!=Choice.Contact ||
        Selected.ExistingOperation!=Choice.ExistingOperation || Selected.ReviewStep!=0) return false;
    Character->SelectedExplorationChoice=MoveTemp(Selected);
    return true;
}

void UOGWorldExplorationPoint::UseManualFocus(AActor* Participant,const FOGExplorationFocus& Focus,FString& Feedback)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Definition=Library?Cast<UOGWorldExplorationDefinition>(
        Library->Resolve(UOGWorldExplorationDefinition::SystemId(),DefinitionId)):nullptr;
    if (!Definition || bActivateOnOverlap || Focus.Point.Get()!=this || Focus.Revision!=Library->GetRevision() ||
        Focus.Definition!=DefinitionId || Focus.Arrival!=bArrivalPoint || Focus.Contact!=ContactRevision ||
        (Focus.ReviewStep!=0 && (!Review.SameContact(Focus) || Review.ReviewStep!=Focus.ReviewStep)))
    { Review={}; Feedback=TEXT("This interaction has changed."); return; }
    if (Focus.ExistingOperation.IsValid() && Earliest>ApproachTick)
    { Feedback=TEXT("Still underway. No additional cost."); return; }
    if (!bArrivalPoint && !Focus.ExistingOperation.IsValid())
    {
        const auto Detail=ExplorationReview(*Definition,Focus.ReviewStep);
        if (!Detail.IsEmpty())
        {
            Review=Focus; ++Review.ReviewStep;
            if (auto* Character=Cast<AOGWorldPrototypeCharacter>(Participant))
                Character->SelectedExplorationChoice=Focus;
            Feedback=Detail; return;
        }
    }
    Review={};
    if (!ActivateNative(Participant,Landmark.Site.IsValid()?&Focus.ExistingOperation:nullptr))
    { Feedback=bArrivalPoint?TEXT("No matching journey can finish here."):TEXT("You cannot do that here right now."); return; }
    Feedback=bArrivalPoint?TEXT("Arrival recorded."):Focus.ExistingOperation.IsValid()?
        TEXT("Contact recorded. No additional cost."):TEXT("Action underway.");
}

FString AOGWorldPrototypeCharacter::ReadExplorationPrompt(FOGExplorationFocus& Out) const
{
    Out={};
    const auto* Player=Cast<APlayerController>(GetController());
    const auto* Capsule=GetCapsuleComponent();
    auto* World=GetWorld();
    if (!World || !Player || !Player->IsLocalController() || Player->GetPawn()!=this || !Capsule ||
        !IsFoundationWorldInputAllowed() || CurrentCarrier.IsValid() || CanUseContextActor(SelectedContextActor.Get(),450.f)) return {};
    // The local capsule already owns the broad phase. No per-frame World
    // scan, level-wide actor enumeration, or operation-history query.
    TArray<UPrimitiveComponent*> Overlap;
    Capsule->GetOverlappingComponents(Overlap);
    if (Overlap.IsEmpty()) return {};
    auto* Instance=World->GetGameInstance();
    const auto* Packages=Instance?Instance->GetSubsystem<UOGPackagedWorldSubsystem>():nullptr;
    const auto* Session=Instance?Instance->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Receiver=FindComponentByClass<UOGWorldSimulationReceiver>();
    auto* Bodies=World->GetSubsystem<UOGWorldSimulationBodyRegistry>();
    if (!Packages || !Session || !Session->BoundRulerId.IsValid() || !Receiver || !Receiver->IsBodyActive() ||
        !Receiver->IsControlledPresence() || !Bodies || !Bodies->Owns(Receiver->BoundContext.EntityId,Receiver)) return {};
    FVector View; FRotator Rotation;
    Player->GetPlayerViewPoint(View,Rotation);
    const FVector Eye=GetPawnViewLocation(),Facing=Rotation.Vector();
    if (!View.IsFinite() || !Eye.IsFinite() || !Facing.IsFinite()) return {};
    FCollisionQueryParams Sight(SCENE_QUERY_STAT(OGWorldExplorationSight),false,this);
    struct FChoice
    {
        FOGExplorationFocus Focus;
        FString Label;
        int32 Priority=0;
        double Alignment=0,Distance=0;
    };
    TArray<FChoice,TInlineAllocator<4>> Choices;
    for (auto* Part:Overlap)
    {
        auto* Point=Cast<UOGWorldExplorationPoint>(Part);
        if (!IsValid(Point) || !Point->IsRegistered() || Point->bActivateOnOverlap || !Point->DefinitionId.IsValid() ||
            !IsValid(Point->GetOwner()) || Point->GetOwner()->IsActorBeingDestroyed() ||
            !Packages->TracksStreamedLevel(Point->GetOwner()->GetLevel()) || !Packages->IsRegionStreamVisible(World)) continue;
        const auto Position=Point->GetComponentLocation();
        const auto Extent=Point->GetScaledBoxExtent();
        if (!Position.IsFinite() || !Extent.IsFinite() || Extent.GetMin()<=0) continue;
        // Contact across a solid partition is not an invitation. The
        // volume's interaction pivot must be visible from the actual body.
        if (World->LineTraceTestByChannel(Eye,Position,ECC_Visibility,Sight)) continue;
        const auto Aim=FVector::DotProduct(Facing,(Position-View).GetSafeNormal());
        const auto Range=FVector::DistSquared(Eye,Position);
        FOGExplorationFocus Current;
        Current.Point=Point; Current.Body=Receiver;
        Current.Ruler=Session->BoundRulerId; Current.Actor=Receiver->BoundContext.EntityId;
        const auto Prompt=Point->DescribeManualFocus(Current);
        if (Prompt.IsEmpty()) continue;
        auto& Choice=Choices.AddDefaulted_GetRef(); Choice.Focus=MoveTemp(Current);
        Choice.Label=Prompt; Choice.Priority=Point->FocusPriority; Choice.Alignment=Aim; Choice.Distance=Range;
    }
    if (Choices.IsEmpty()) { SelectedExplorationChoice={}; return {}; }
    Choices.Sort([](const FChoice& A,const FChoice& B)
    {
        if (A.Priority!=B.Priority) return A.Priority>B.Priority;
        if (A.Alignment!=B.Alignment) return A.Alignment>B.Alignment;
        if (A.Distance!=B.Distance) return A.Distance<B.Distance;
        if (A.Focus.Location!=B.Focus.Location) return A.Focus.Location.ToString()<B.Focus.Location.ToString();
        if (A.Focus.Definition!=B.Focus.Definition) return A.Focus.Definition.ToString()<B.Focus.Definition.ToString();
        return A.Focus.Point->GetPathName()<B.Focus.Point->GetPathName();
    });
    int32 Selected=Choices.IndexOfByPredicate([&](const auto& Entry){return SelectedExplorationChoice.SameContact(Entry.Focus);});
    if (Selected==INDEX_NONE) { SelectedExplorationChoice={}; Selected=0; }
    Out=Choices[Selected].Focus;
    if (Out.ReviewStep>0) SelectedExplorationChoice=Out;
    Out.ChoiceOrdinal=Selected; Out.ChoiceCount=Choices.Num();
    if (Choices.Num()>1)
        for (const auto& Entry:Choices)
            Out.Choices.Add(FOGExplorationChoice{Entry.Focus.Point,Entry.Focus.ExistingOperation,Entry.Focus.Contact});
    return Choices[Selected].Label;
}

void AOGWorldPrototypeCharacter::TriggerExplorationFromHud(const FOGExplorationFocus& Presented)
{
    if (!IsFoundationWorldInputAllowed()) return;
    FOGExplorationFocus Current;
    if (!ReadHarvestPrompt().IsEmpty() || ReadExplorationPrompt(Current).IsEmpty() ||
        !Presented.SameContact(Current) || Current.ReviewStep!=Presented.ReviewStep)
    { SetContextFeedback(TEXT("Move back into view to interact.")); return; }
    FString Feedback;
    Current.Point.Get()->UseManualFocus(this,Current,Feedback);
    if (IsValid(this) && !Feedback.IsEmpty()) SetContextFeedback(*Feedback);
}
