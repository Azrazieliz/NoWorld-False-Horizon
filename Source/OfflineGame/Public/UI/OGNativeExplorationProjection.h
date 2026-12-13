#pragma once
#include "CoreMinimal.h"

/** Native map projection only. The existing exploration journal owns knowledge.
 * The established World heading convention calls yaw zero (+X) North. */
struct FOGNativeExplorationProjection
{
    static FVector2D NorthUpDelta(const FVector2D& WorldDelta)
    { return FVector2D(WorldDelta.Y,-WorldDelta.X); }
    static FVector2D NorthUpHeading(double YawDegrees)
    {
        const double Radians=FMath::DegreesToRadians(YawDegrees);
        return NorthUpDelta(FVector2D(FMath::Cos(Radians),FMath::Sin(Radians)));
    }
    static bool ProjectKnownSample(const FVector2D& Position,const FVector2D& Player,
        const FVector2D& Center,double Radius,double WorldRadius,FVector2D& Out)
    {
        if (Position.ContainsNaN()||Player.ContainsNaN()||Center.ContainsNaN()||
            !FMath::IsFinite(Radius)||!FMath::IsFinite(WorldRadius)||Radius<=0||WorldRadius<=0) return false;
        const FVector2D Delta=NorthUpDelta(Position-Player);
        if (Delta.ContainsNaN()||Delta.SizeSquared()>FMath::Square(WorldRadius)) return false;
        Out=Center+Delta*(Radius/WorldRadius);
        return !Out.ContainsNaN();
    }
};
