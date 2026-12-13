#pragma once
#include "CoreMinimal.h"
#include "World/OGWorldStateRecords.h"

class IOGWorldStore;
class FJsonObject;
struct FOGWorldEvent;

/** Measured physical state in the same Location frame as canonical presence.
 * It is never a spawn instruction or an alternative position authority. */
struct OFFLINEGAME_API FOGWorldBodyKinematics
{
    FString ActorClassPath;
    FQuat LocalOrientation=FQuat::Identity;
    FVector LocalVelocity=FVector::ZeroVector;
    bool bCharacterMovement=false;
    uint8 MovementMode=0;
    uint8 CustomMovementMode=0;
    bool Validate(FString& Error) const;
    bool Equals(const FOGWorldBodyKinematics& Other) const;
    TSharedPtr<FJsonObject> ToJson() const;
    static bool FromJson(const TSharedPtr<FJsonObject>& Json,FOGWorldBodyKinematics& Out,FString& Error);
};

/** Companion rows live in the existing WorldStore and prove their original
 * committed presence receipt. Old frames/Versions cannot restore a new body. */
class OFFLINEGAME_API FOGWorldBodyKinematicsService
{
public:
    static TSharedPtr<FJsonObject> Evidence(const FOGWorldPresenceRecord& Presence,
        const FOGContentId& Version,const FOGEntityId& Receipt,const FOGWorldBodyKinematics& State);
    static bool Invalidate(IOGWorldStore& Store,const FOGEntityId& Entity,int64 Tick,FString& Error);
    static bool Read(IOGWorldStore& Store,const FOGWorldPresenceRecord& Presence,
        const FOGContentId& Version,int64 Tick,bool& Found,FOGWorldBodyKinematics& Out,FString& Error);
    static bool Write(IOGWorldStore& Store,const FOGWorldPresenceRecord& Presence,
        const FOGContentId& Version,const FOGWorldEvent& Receipt,const FOGWorldBodyKinematics& State,FString& Error);
};
