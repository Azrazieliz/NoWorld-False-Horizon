#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"

class AOGPackagedEcologySource;
class UOGWorldConstructionComponent;
class UOGWorldConstructionDefinition;
class UOGGameCoreSubsystem;
class FJsonObject;
struct FHitResult;
struct FOGWorldConstructionArchetype;
struct FOGConstructedWorldNode;
struct FOGEcologySourceState;

/** Source-authored native motion for the actual admitted population
 * contact. This is not a new person, a second simulation clock, or an
 * alternate authority to grant stock when an Actor moves. */
struct FOGEcologyActivity
{
    static bool Read(const TSharedPtr<FJsonObject>& Properties,TSharedPtr<FOGEcologyActivity>& Out,FString& Error);
    static bool Validate(const UOGWorldConstructionDefinition& Definition,const FOGWorldConstructionArchetype& Source,
        const TSharedPtr<FJsonObject>& Properties,FString& Error);
    void Bind(const FOGConstructedWorldNode& Node,const FTransform& SourcePose);
    bool Owns(const FOGConstructedWorldNode& Node,const FTransform& SourcePose,const FTransform& Actual) const;
    bool Admit(const FOGEcologySourceState& State,const UOGWorldConstructionComponent& Authority,
        const FTransform& Frame,const FVector& WorldPosition);
    bool Step(AOGPackagedEcologySource& Source,UOGGameCoreSubsystem& Core);
    bool Current(const FOGEcologySourceState& State) const;
    bool Witness(const FOGEcologySourceState& State,const FHitResult& Hit,
        const TSharedPtr<FJsonObject>& Receipt,FString& Error) const;

private:
    struct FPoint
    {
        FVector Offset=FVector::ZeroVector;
        int64 RestUntil=0,TravelUntil=0;
    };
    TArray<FPoint> Course;
    FOGEntityId Site,Parent;
    FTransform Anchor,Accepted;
    FQuat LocalAxes=FQuat::Identity;
    FString Medium,EnergyCondition;
    int64 Threshold=0,Epoch=-1,Revision=-1,Observed=-1;
    double Range=0,StepCm=0,GroundClearance=0,MaxRise=0,MinimumNormal=0;
    bool bActive=false,bSweeping=false;

    bool Support(const UOGWorldConstructionComponent& Authority,FVector& Position,bool bAdjust) const;
    FVector Target(int64 LocalTick) const;
};
