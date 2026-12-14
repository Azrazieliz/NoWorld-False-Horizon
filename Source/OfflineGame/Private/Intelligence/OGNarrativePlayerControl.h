#pragma once

#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "Persistence/OGWorldStore.h"

// The retained local selection constrains what an author may offer. It is
// not a possession claim: actual pawn, contact, native control and current
// command authority are all checked again by the presenter and service.
namespace OGNarrativePlayerControl
{
inline bool Selected(IOGWorldStore& Store,const FOGEntityId& Player,int64 Tick,bool& Local,
    FOGEntityId& Body,FString& Error)
{
    Local=false; Body={};
    bool Found=false;
    FOGEntityId Ruler,Selection;
    if (!FOGGate12LocalRulerBootstrap::TryLoad(Store,Found,Ruler,Error,&Selection)) return false;
    if (!Found || Player!=Ruler || !Player.IsValid() || Tick<0) return true;
    Local=true;
    if (!Selection.IsValid()) { Body=Player; return true; }
    FOGCharacterManifestationRecord Copy; FString Unavailable;
    // A selected but unavailable body is not permission to substitute a
    // different owned Copy, or to place the Ruler at the Copy's location.
    if (FOGGate12LocalRulerBootstrap::ReadSelectableWorldManifestation(
            Store,Player,FOGContentId(),Selection,Tick,Copy,Unavailable) &&
        Copy.OwningRulerId==Player && Copy.ManifestationId==Selection)
        Body=Selection;
    return true;
}

inline bool PresentAt(const FOGWorldPresenceRecord& Presence,const FOGEntityId& Entity,int64 Tick)
{
    return Entity.IsValid() && Presence.EntityId==Entity && Presence.LocationId.IsValid() &&
        !Presence.LocalPosition.ContainsNaN() && Presence.UpdatedWorldTick>=0 && Presence.UpdatedWorldTick<=Tick;
}
}
