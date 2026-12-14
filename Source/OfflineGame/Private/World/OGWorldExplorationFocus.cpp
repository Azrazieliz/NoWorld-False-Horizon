#include "World/OGWorldExplorationFocus.h"
#include "World/OGWorldExplorationPoint.h"
#include "World/OGWorldExplorationService.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGStartingRegionPresentation.h"
#include "World/OGPackagedWorldSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGNativeUiContent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"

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

FString UOGWorldExplorationPoint::DescribeManualFocus(FOGExplorationFocus& Out) const
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Definition=Library?Cast<UOGWorldExplorationDefinition>(
        Library->Resolve(UOGWorldExplorationDefinition::SystemId(),DefinitionId)):nullptr;
    if (!Definition || bActivateOnOverlap) return {};
    Out.Definition=DefinitionId; Out.Revision=Library->GetRevision();
    Out.Contact=ContactRevision; Out.Arrival=bArrivalPoint;
    Out.Location=bArrivalPoint && Definition->DestinationLocationId.IsValid()?
        Definition->DestinationLocationId:Definition->OriginLocationId;
    if (!Out.Location.IsValid()) return {};
    const auto Verb=ExplorationVerb(*this,*Definition);
    if (bArrivalPoint) return Verb;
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

void UOGWorldExplorationPoint::UseManualFocus(AActor* Participant,const FOGExplorationFocus& Focus,FString& Feedback)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Definition=Library?Cast<UOGWorldExplorationDefinition>(
        Library->Resolve(UOGWorldExplorationDefinition::SystemId(),DefinitionId)):nullptr;
    if (!Definition || bActivateOnOverlap || Focus.Point.Get()!=this || Focus.Revision!=Library->GetRevision() ||
        Focus.Definition!=DefinitionId || Focus.Arrival!=bArrivalPoint || Focus.Contact!=ContactRevision ||
        (Focus.ReviewStep!=0 && (!Review.SameContact(Focus) || Review.ReviewStep!=Focus.ReviewStep)))
    { Review={}; Feedback=TEXT("This interaction has changed."); return; }
    if (!bArrivalPoint)
    {
        const auto Detail=ExplorationReview(*Definition,Focus.ReviewStep);
        if (!Detail.IsEmpty())
        {
            Review=Focus; ++Review.ReviewStep;
            Feedback=Detail; return;
        }
    }
    Review={};
    if (!ActivateFor(Participant))
    { Feedback=bArrivalPoint?TEXT("No matching journey can finish here."):TEXT("You cannot do that here right now."); return; }
    Feedback=bArrivalPoint?TEXT("Arrival recorded."):TEXT("Action underway.");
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
    int32 Priority=MIN_int32;
    double Alignment=0,Distance=0;
    FString Path,Label;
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
        const auto Rank=Point->FocusPriority;
        if (Out.WasPresented())
        {
            if (Rank<Priority || (Rank==Priority && Aim<Alignment)) continue;
            if (Rank==Priority && Aim==Alignment &&
                (Range>Distance || (Range==Distance && Point->GetPathName()>=Path))) continue;
        }
        FOGExplorationFocus Current;
        Current.Point=Point; Current.Body=Receiver;
        Current.Ruler=Session->BoundRulerId; Current.Actor=Receiver->BoundContext.EntityId;
        const auto Prompt=Point->DescribeManualFocus(Current);
        if (Prompt.IsEmpty()) continue;
        Out=Current; Label=Prompt; Priority=Rank; Alignment=Aim; Distance=Range; Path=Point->GetPathName();
    }
    return Label;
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
