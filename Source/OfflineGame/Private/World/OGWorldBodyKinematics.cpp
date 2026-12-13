#include "World/OGWorldBodyKinematics.h"
#include "OGSovereigntyJson.h"
#include "GameFramework/CharacterMovementComponent.h"

namespace
{
FOGEntityId PoseId(const FOGEntityId& Entity)
{ return OGSovereigntyJson::StableId(TEXT("world_body_kinematics"),Entity.ToString()); }
TArray<TSharedPtr<FJsonValue>> Vector(const FVector& V)
{ return {MakeShared<FJsonValueNumber>(V.X),MakeShared<FJsonValueNumber>(V.Y),MakeShared<FJsonValueNumber>(V.Z)}; }
bool Numbers(const TSharedPtr<FJsonObject>& Json,const TCHAR* Key,int32 Count,TArray<double>& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Values=nullptr; Out.Reset();
    if (!Json || !Json->TryGetArrayField(Key,Values) || !Values || Values->Num()!=Count) return false;
    for (const auto& Value:*Values)
    { double Number=0; if (!Value || !Value->TryGetNumber(Number) || !FMath::IsFinite(Number)) return false; Out.Add(Number); }
    return true;
}
}

bool FOGWorldBodyKinematics::Validate(FString& Error) const
{
    if (ActorClassPath.IsEmpty() || !ActorClassPath.StartsWith(TEXT("/")) ||
        LocalOrientation.ContainsNaN() || !LocalOrientation.IsNormalized() || LocalVelocity.ContainsNaN() ||
        (bCharacterMovement && (MovementMode>=MOVE_MAX || (MovementMode!=MOVE_Custom && CustomMovementMode!=0))) ||
        (!bCharacterMovement && (MovementMode!=0 || CustomMovementMode!=0)))
    { Error=TEXT("Native body continuity requires its exact source class, finite local motion and supported movement mode."); return false; }
    return true;
}
bool FOGWorldBodyKinematics::Equals(const FOGWorldBodyKinematics& Other) const
{
    return ActorClassPath==Other.ActorClassPath && LocalOrientation==Other.LocalOrientation &&
        LocalVelocity==Other.LocalVelocity && bCharacterMovement==Other.bCharacterMovement &&
        MovementMode==Other.MovementMode && CustomMovementMode==Other.CustomMovementMode;
}
TSharedPtr<FJsonObject> FOGWorldBodyKinematics::ToJson() const
{
    auto Json=MakeShared<FJsonObject>(); Json->SetStringField(TEXT("actor_class"),ActorClassPath);
    Json->SetArrayField(TEXT("orientation"),{MakeShared<FJsonValueNumber>(LocalOrientation.X),
        MakeShared<FJsonValueNumber>(LocalOrientation.Y),MakeShared<FJsonValueNumber>(LocalOrientation.Z),
        MakeShared<FJsonValueNumber>(LocalOrientation.W)});
    Json->SetArrayField(TEXT("velocity"),Vector(LocalVelocity));
    Json->SetBoolField(TEXT("character_movement"),bCharacterMovement);
    Json->SetNumberField(TEXT("movement_mode"),MovementMode); Json->SetNumberField(TEXT("custom_movement_mode"),CustomMovementMode);
    return Json;
}
bool FOGWorldBodyKinematics::FromJson(const TSharedPtr<FJsonObject>& Json,FOGWorldBodyKinematics& Out,FString& Error)
{
    Out={}; TArray<double> Rotation,Velocity; int64 Mode=0,Custom=0;
    if (!Json || !Json->TryGetStringField(TEXT("actor_class"),Out.ActorClassPath) ||
        !Numbers(Json,TEXT("orientation"),4,Rotation) || !Numbers(Json,TEXT("velocity"),3,Velocity) ||
        !Json->TryGetBoolField(TEXT("character_movement"),Out.bCharacterMovement) ||
        !Json->HasField(TEXT("movement_mode")) || !Json->HasField(TEXT("custom_movement_mode")) ||
        !OGSovereigntyJson::Integer(Json,TEXT("movement_mode"),Mode) || Mode<0 || Mode>MAX_uint8 ||
        !OGSovereigntyJson::Integer(Json,TEXT("custom_movement_mode"),Custom) || Custom<0 || Custom>MAX_uint8)
    { Error=TEXT("Saved body motion is not a complete native physical witness."); return false; }
    Out.LocalOrientation=FQuat(Rotation[0],Rotation[1],Rotation[2],Rotation[3]);
    Out.LocalVelocity=FVector(Velocity[0],Velocity[1],Velocity[2]);
    Out.MovementMode=static_cast<uint8>(Mode); Out.CustomMovementMode=static_cast<uint8>(Custom);
    return Out.Validate(Error);
}

bool FOGWorldBodyKinematicsService::Read(IOGWorldStore& Store,const FOGWorldPresenceRecord& Presence,
    const FOGContentId& Version,int64 Tick,bool& Found,FOGWorldBodyKinematics& Out,FString& Error)
{
    Found=false; Out={}; bool Exists=false; TSharedPtr<FJsonObject> State;
    if (!OGSovereigntyJson::Load(Store,PoseId(Presence.EntityId),TEXT("world_body_kinematics"),Exists,State,Error)) return false;
    if (!Exists) return true; // Older saves have position evidence only.
    bool Invalidated=false;
    if (State->TryGetBoolField(TEXT("invalidated"),Invalidated) && Invalidated)
    {
        int64 At=-1;
        if (!OGSovereigntyJson::Integer(State,TEXT("invalidated_tick"),At) || At<0 || At>Tick)
        { Error=TEXT("The superseded native pose has invalid canonical chronology."); return false; }
        return true;
    }
    FOGEntityId Entity,Location,ReceiptId; FString SavedVersion; int64 PresenceTick=-1;
    TArray<double> Position; const TSharedPtr<FJsonObject>* Motion=nullptr;
    if (!OGSovereigntyJson::Id(State,TEXT("entity_id"),Entity) || Entity!=Presence.EntityId ||
        !OGSovereigntyJson::Id(State,TEXT("location_id"),Location) ||
        !OGSovereigntyJson::Id(State,TEXT("receipt_id"),ReceiptId) ||
        !State->TryGetStringField(TEXT("version_id"),SavedVersion) ||
        !OGSovereigntyJson::Integer(State,TEXT("presence_tick"),PresenceTick) || PresenceTick<0 || PresenceTick>Tick ||
        !Numbers(State,TEXT("position"),3,Position) || !State->TryGetObjectField(TEXT("motion"),Motion) || !Motion ||
        !FOGWorldBodyKinematics::FromJson(*Motion,Out,Error))
    { if (Error.IsEmpty()) Error=TEXT("Retained body motion lost its canonical presence source."); return false; }
    FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(ReceiptId,Exists,Receipt,Error)) return false;
    TSharedPtr<FJsonObject> Payload; const TSharedPtr<FJsonObject>* Evidence=nullptr;
    if (!Exists || Receipt.PrimaryEntity!=Entity || Receipt.WorldTick<PresenceTick || Receipt.WorldTick>Tick ||
        Receipt.EventType!=TEXT("world.presence.controlled_checkpointed") ||
        !OGSovereigntyJson::Read(Receipt.PayloadJson,Payload,Error) || !Payload->TryGetObjectField(TEXT("native_kinematics"),Evidence) ||
        !Evidence || !*Evidence ||
        OGSovereigntyJson::Write(*Evidence)!=OGSovereigntyJson::Write(State))
    { Error=TEXT("Body motion does not match its original committed physical checkpoint."); return false; }
    // A real later travel, transformation or other canonical position writer
    // supersedes this frame. Retain the old evidence without applying it.
    Found=Location==Presence.LocationId && PresenceTick==Presence.UpdatedWorldTick &&
        FVector(Position[0],Position[1],Position[2])==Presence.LocalPosition && SavedVersion==Version.ToString();
    if (!Found) Out={};
    return true;
}

TSharedPtr<FJsonObject> FOGWorldBodyKinematicsService::Evidence(const FOGWorldPresenceRecord& Presence,
    const FOGContentId& Version,const FOGEntityId& Receipt,const FOGWorldBodyKinematics& State)
{
    auto Json=MakeShared<FJsonObject>(); Json->SetStringField(TEXT("entity_id"),Presence.EntityId.ToString());
    Json->SetStringField(TEXT("location_id"),Presence.LocationId.ToString());
    Json->SetStringField(TEXT("version_id"),Version.ToString()); Json->SetStringField(TEXT("receipt_id"),Receipt.ToString());
    OGSovereigntyJson::PutInteger(Json,TEXT("presence_tick"),Presence.UpdatedWorldTick);
    Json->SetArrayField(TEXT("position"),Vector(Presence.LocalPosition)); Json->SetObjectField(TEXT("motion"),State.ToJson());
    return Json;
}

bool FOGWorldBodyKinematicsService::Invalidate(IOGWorldStore& Store,const FOGEntityId& Entity,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !Entity.IsValid() || Tick<0)
    { Error=TEXT("Native pose invalidation must share the authoritative presence write."); return false; }
    bool Found=false; TSharedPtr<FJsonObject> Existing;
    if (!OGSovereigntyJson::Load(Store,PoseId(Entity),TEXT("world_body_kinematics"),Found,Existing,Error)) return false;
    if (!Found) return true;
    Existing->SetBoolField(TEXT("invalidated"),true); OGSovereigntyJson::PutInteger(Existing,TEXT("invalidated_tick"),Tick);
    return OGSovereigntyJson::Save(Store,PoseId(Entity),TEXT("world_body_kinematics"),Tick,Existing,Error);
}

bool FOGWorldBodyKinematicsService::Write(IOGWorldStore& Store,const FOGWorldPresenceRecord& Presence,
    const FOGContentId& Version,const FOGWorldEvent& Receipt,const FOGWorldBodyKinematics& State,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !State.Validate(Error) || Receipt.PrimaryEntity!=Presence.EntityId ||
        Receipt.WorldTick<Presence.UpdatedWorldTick || Receipt.EventType!=TEXT("world.presence.controlled_checkpointed"))
    { if (Error.IsEmpty()) Error=TEXT("Body motion must commit with its original canonical presence transaction."); return false; }
    TSharedPtr<FJsonObject> Payload; const TSharedPtr<FJsonObject>* Motion=nullptr;
    if (!OGSovereigntyJson::Read(Receipt.PayloadJson,Payload,Error) || !Payload->TryGetObjectField(TEXT("native_kinematics"),Motion) ||
        !Motion || !*Motion)
    { Error=TEXT("Body motion requires its exact source in the presence receipt."); return false; }
    if (OGSovereigntyJson::Write(*Motion)!=OGSovereigntyJson::Write(Evidence(Presence,Version,Receipt.EventId,State)))
    { Error=TEXT("The native motion differs from its original measured source."); return false; }
    bool Found=false; FOGWorldEvent Saved;
    if (!Store.TryReadWorldEvent(Receipt.EventId,Found,Saved,Error)) return false;
    if (!Found || Saved.PayloadJson!=Receipt.PayloadJson || Saved.PrimaryEntity!=Receipt.PrimaryEntity ||
        Saved.WorldTick!=Receipt.WorldTick || Saved.EventType!=Receipt.EventType)
    { Error=TEXT("The physical checkpoint receipt is not the committed native witness."); return false; }
    return OGSovereigntyJson::Save(Store,PoseId(Presence.EntityId),TEXT("world_body_kinematics"),Receipt.WorldTick,*Motion,Error);
}
