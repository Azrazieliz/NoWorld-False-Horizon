#include "Combat/OGNativeCombatSpatialQuery.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGTurnBattle.h"
#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

namespace
{
bool ResolvePoint(const AActor& Body,const FOGNativeSpatialEndpoint& Point,FVector& Out,FString& Error)
{
    if (!Point.Validate(Error)) return false;
    if (Point.Point==EOGNativeSpatialPoint::ActorOrigin) Out=Body.GetActorLocation();
    else
    {
        USceneComponent* Selected=nullptr; TArray<USceneComponent*> Components; Body.GetComponents(Components);
        for (auto* Component:Components)
            if (Component && Component->GetFName()==Point.ComponentName)
            {
                if (Selected)
                { Error=TEXT("The authored spatial endpoint is ambiguous on its actual native body."); return false; }
                Selected=Component;
            }
        if (!Selected || !Selected->IsRegistered())
        { Error=TEXT("The authored spatial endpoint has no connected component on the actual native body."); return false; }
        if (Point.Point==EOGNativeSpatialPoint::Socket)
        {
            if (!Selected->DoesSocketExist(Point.SocketName))
            { Error=TEXT("The actual native component has no authored spatial socket."); return false; }
            Out=Selected->GetSocketLocation(Point.SocketName);
        }
        else Out=Selected->GetComponentLocation();
    }
    if (Out.ContainsNaN()) { Error=TEXT("An actual native spatial endpoint is not finite."); return false; }
    return true;
}
bool CompareDistance(double Actual,double Authored,EOGNativeConditionComparison Comparison)
{
    switch (Comparison)
    {
    case EOGNativeConditionComparison::Equal: return Actual==Authored;
    case EOGNativeConditionComparison::NotEqual: return Actual!=Authored;
    case EOGNativeConditionComparison::Less: return Actual<Authored;
    case EOGNativeConditionComparison::AtMost: return Actual<=Authored;
    case EOGNativeConditionComparison::Greater: return Actual>Authored;
    case EOGNativeConditionComparison::AtLeast: return Actual>=Authored;
    }
    return false;
}
}
bool FOGNativeCombatSpatialQuery::LineOfSight(UWorld& World,const AActor& Source,const AActor& Target,
    const FVector& From,const FVector& To,ECollisionChannel Channel,bool TraceComplex,
    bool& Visible,FString& Error,const AActor* AdditionalIgnored)
{
    Visible=false;
    if (!IsInGameThread() || Source.GetWorld()!=&World || Target.GetWorld()!=&World ||
        From.ContainsNaN() || To.ContainsNaN() || static_cast<uint8>(Channel)>=static_cast<uint8>(ECC_MAX))
    { Error=TEXT("Line of sight requires actual finite native endpoints in the same World and an authored collision channel."); return false; }
    FHitResult Hit; FCollisionQueryParams Query(SCENE_QUERY_STAT(NoWorldNativeSpatialVisibility),TraceComplex,&Source);
    if (AdditionalIgnored) Query.AddIgnoredActor(AdditionalIgnored);
    Visible=!World.LineTraceSingleByChannel(Hit,From,To,Channel,Query) || Hit.GetActor()==&Target;
    return true;
}
bool FOGNativeCombatSpatialQuery::Evaluate(UWorld& World,const FOGTurnBattleState& State,
    const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,
    const FOGNativeConditionNode& Node,bool& Matched,FString& Error)
{
    Matched=false;
    const bool Sight=Node.Kind==EOGNativeConditionKind::SpatialLineOfSight;
    if (!IsInGameThread() || (!Sight && Node.Kind!=EOGNativeConditionKind::SpatialDistance) ||
        !State.BattleId.IsValid() || !Node.Spatial.Validate(Sight,Error))
    { if (Error.IsEmpty()) Error=TEXT("A spatial condition requires the owning native battle and supported authored query."); return false; }
    const auto* SourceBody=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(&World,State.BattleId,Source.UnitEntityId);
    const auto* TargetBody=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(&World,State.BattleId,Target.UnitEntityId);
    if (!SourceBody || !TargetBody)
    { Error=TEXT("A spatial condition waits for both participants' actual bound native bodies."); return false; }
    FVector From,To;
    if (!ResolvePoint(*SourceBody,Node.Spatial.Source,From,Error) || !ResolvePoint(*TargetBody,Node.Spatial.Target,To,Error)) return false;
    if (Sight) return LineOfSight(World,*SourceBody,*TargetBody,From,To,Node.Spatial.VisibilityChannel.GetValue(),
        Node.Spatial.bTraceComplex,Matched,Error);
    const double Distance=(To-From).Size();
    if (!FMath::IsFinite(Distance))
    { Error=TEXT("The actual native separation cannot be represented as a finite distance."); return false; }
    Matched=CompareDistance(Distance,Node.Spatial.DistanceCentimeters,Node.Comparison); return true;
}
