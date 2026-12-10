#include "Progression/OGHigherOrderProgressionService.h"
#include "Combat/OGCombatVitalityService.h"
#include "Events/OGWorldEvent.h"
#include "Misc/ScopeExit.h"

namespace
{
// This is the persistence boundary for an already qualified breakthrough.
// Qualification/grade selection is still supplied by the actual history and
// content authority, not inferred from a caller's level or a universal ladder.
bool CheckOwnedProgression(IOGWorldStore& Store,const FOGEntityId& Entity,
    int64 Tick,bool bRequireManifestation,bool& bFound,FOGCharacterManifestationRecord& Copy,FString& Error)
{
    if (!Entity.IsValid() || Tick<0)
    { Error=TEXT("Higher-order progression requires a valid entity and nonnegative World tick."); return false; }
    if (!Store.TryReadCharacterManifestation(Entity,bFound,Copy,Error)) return false;
    if (bFound)
    {
        if (!Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick>Tick)
        { Error=TEXT("Higher-order progression cannot modify a retired or not-yet-acquired Manifestation."); return false; }
    }
    else if (bRequireManifestation)
    { Error=TEXT("World Fantasm requires an owned Manifestation."); return false; }
    else
    {
        bool Exists=false; FName Kind; FString State; int64 Revision=0;
        if (!Store.TryReadEntity(Entity,Exists,Kind,State,Revision,Error)) return false;
        if (!Exists)
        { Error=TEXT("Higher-order progression requires an existing canonical entity."); return false; }
    }
    return FOGCombatVitalityService(Store).RequireOutsideCommittedEncounter(Entity,Error);
}
}

bool FOGHigherOrderProgressionService::CommitValidatedTranscendence(
    const FOGEntityTranscendenceStateRecord& State,FString& OutError)
{
    OutError.Reset();
    if (!Store.BeginTransaction(OutError)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT
    {
        if (!Committed)
        {
            FString Failure;
            if (!Store.RollbackTransaction(Failure)) OutError+=TEXT("; Transcendence rollback failed: ")+Failure;
        }
    };
    bool HasCopy=false; FOGCharacterManifestationRecord Copy;
    if (!CheckOwnedProgression(Store,State.EntityId,State.BreakthroughWorldTick,false,HasCopy,Copy,OutError)) return false;
    if (HasCopy && Copy.CurrentRarity!=TEXT("MR"))
    { OutError=TEXT("Ordinary Manifestation Transcendence requires Current Rarity MR."); return false; }
    bool Existing=false; FOGEntityTranscendenceStateRecord Prior;
    if (!Store.TryReadEntityTranscendenceState(State.EntityId,Existing,Prior,OutError)) return false;
    if (Existing)
    { OutError=TEXT("Transcendence is an irreversible one-time ordinary progression commitment."); return false; }
    if (!Store.UpsertEntityTranscendenceState(State,OutError)) return false;
    FOGWorldEvent Event;
    Event.EventId=FOGEntityId::NewId();
    Event.EventType=TEXT("progression.transcended");
    Event.WorldTick=State.BreakthroughWorldTick;
    Event.PrimaryEntity=State.EntityId;
    Event.bChronicleEligible=true;
    Event.PayloadJson=FString::Printf(TEXT("{\"grade\":\"%s\"}"),*State.GradeId.ToString());
    if (!Store.AppendWorldEvent(Event,OutError) || !Store.CommitTransaction(OutError)) return false;
    Committed=true;
    return true;
}

bool FOGHigherOrderProgressionService::UnlockOrEvolveWorldFantasm(
    const FOGManifestationWorldFantasmStateRecord& State,FString& OutError)
{
    OutError.Reset();
    if (!Store.BeginTransaction(OutError)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT
    {
        if (!Committed)
        {
            FString Failure;
            if (!Store.RollbackTransaction(Failure)) OutError+=TEXT("; World Fantasm rollback failed: ")+Failure;
        }
    };
    bool HasCopy=false; FOGCharacterManifestationRecord Copy;
    if (!CheckOwnedProgression(Store,State.ManifestationId,State.UnlockedWorldTick,true,HasCopy,Copy,OutError)) return false;
    bool Existing=false; FOGManifestationWorldFantasmStateRecord Prior;
    if (!Store.TryReadManifestationWorldFantasmState(State.ManifestationId,Existing,Prior,OutError)) return false;
    if (!Existing && Copy.CurrentRarity!=TEXT("MR"))
    { OutError=TEXT("World Fantasm first unlock requires Current Rarity MR."); return false; }
    // The base grade is supplied by the resolved immutable Origin Rarity
    // authority; the canonical store prohibits subsequent grade replacement.
    if (!Store.UpsertManifestationWorldFantasmState(State,OutError) || !Store.CommitTransaction(OutError)) return false;
    Committed=true;
    return true;
}

bool FOGHigherOrderProgressionService::UnlockOrEvolveProtagonistWorldManifestation(
    const FOGProtagonistWorldManifestationStateRecord& State,FString& OutError)
{
    OutError.Reset();
    if (!Store.BeginTransaction(OutError)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT
    {
        if (!Committed)
        {
            FString Failure;
            if (!Store.RollbackTransaction(Failure)) OutError+=TEXT("; personal World Manifestation rollback failed: ")+Failure;
        }
    };
    bool HasCopy=false; FOGCharacterManifestationRecord Copy;
    if (!CheckOwnedProgression(Store,State.OwnerEntityId,State.UnlockedWorldTick,false,HasCopy,Copy,OutError)) return false;
    if (HasCopy)
    { OutError=TEXT("Collectible Manifestations do not use the protagonist's intrinsic World Manifestation record."); return false; }
    // No collectible rarity or hidden pseudo-rarity is consulted. Provenance
    // describes the separately qualified emergent personal-history synthesis.
    if (!Store.UpsertProtagonistWorldManifestationState(State,OutError) || !Store.CommitTransaction(OutError)) return false;
    Committed=true;
    return true;
}
