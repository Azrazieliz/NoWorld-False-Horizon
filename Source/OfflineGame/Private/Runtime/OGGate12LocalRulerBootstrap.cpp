#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "World/OGSovereigntyService.h"
#include "Progression/OGCharacterProgressionService.h"

#include "Dom/JsonObject.h"
#include "Persistence/OGWorldStore.h"
#include "Misc/ScopeExit.h"
#include "World/OGGatheringDispatch.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

FOGEntityId FOGGate12LocalRulerBootstrap::LocalBindingRecordId()
{
    // Internal administrative slot ONLY. Not a Character, Ruler, Registry or
    // owned-Manifestation ID. Persisted with the world so backup/restore works.
    return FOGEntityId(FGuid(
        0x4E4F574F, 0x524C4452, 0x4C4F4341, 0x4C534C54));
}

bool FOGGate12LocalRulerBootstrap::TryLoad(
    IOGWorldStore& Store, bool& bOutFound,
    FOGEntityId& OutRulerId, FString& OutError, FOGEntityId* OutWorldSelection)
{
    if (OutWorldSelection) *OutWorldSelection = FOGEntityId();
    bOutFound = false;
    OutRulerId = FOGEntityId();
    OutError.Reset();

    if (!Store.IsOpen())
    {
        OutError = TEXT("Canonical world store is not open.");
        return false;
    }
    bool bBindingFound = false;
    FName BindingKind;
    FString BindingState;
    int64 BindingRevision = 0;
    if (!Store.TryReadEntity(LocalBindingRecordId(),
            bBindingFound, BindingKind, BindingState,
            BindingRevision, OutError))
        return false;
    if (!bBindingFound)
        return true; // New world: nothing silently created.

    if (BindingKind != FName(TEXT("local_ruler_binding")))
    {
        OutError = TEXT("Reserved local player binding ID collision; refusing overwrite.");
        return false;
    }

    TSharedPtr<FJsonObject> Json;
    const TSharedRef<TJsonReader<>> Reader =
        TJsonReaderFactory<>::Create(BindingState);
    FString RawOwner, Contract;
    if (!FJsonSerializer::Deserialize(Reader, Json) ||
        !Json.IsValid() ||
        !Json->TryGetStringField(TEXT("rulerId"), RawOwner) ||
        !Json->TryGetStringField(TEXT("contract"), Contract) ||
        Contract != TEXT("gate12_local_ruler_v1"))
    {
        OutError = TEXT("Local Ruler binding is invalid or from an unknown contract.");
        return false;
    }

    FGuid Parsed;
    if (!FGuid::Parse(RawOwner, Parsed) || !Parsed.IsValid())
    {
        OutError = TEXT("Local player binding contains an invalid Ruler GUID.");
        return false;
    }
    const FOGEntityId Candidate(Parsed);
    bool bOwnerFound = false;
    FName OwnerKind;
    FString OwnerState;
    int64 OwnerRevision = 0;
    if (!Store.TryReadEntity(Candidate, bOwnerFound, OwnerKind,
            OwnerState, OwnerRevision, OutError))
        return false;

    if (!bOwnerFound || OwnerKind != FName(TEXT("ruler")) ||
        OwnerState.Contains(TEXT("\"diagnosticFixture\"")))
    {
        OutError = TEXT("Bound local player is not an existing canonical Ruler.");
        return false;
    }
    bOutFound = true;
    OutRulerId = Candidate;
    if (OutWorldSelection)
    {
        FString SavedSelection;
        FGuid Selected;
        if (Json->TryGetStringField(TEXT("worldManifestationId"), SavedSelection) &&
            FGuid::Parse(SavedSelection, Selected) && Selected.IsValid())
        {
            *OutWorldSelection = FOGEntityId(Selected);
        }
    }
    return true;
}

bool FOGGate12LocalRulerBootstrap::ReadDeployableWorldManifestation(IOGWorldStore& Store,
    const FOGEntityId& RulerId, const FOGContentId& IdentityId, const FOGEntityId& ManifestationId,
    int64 WorldTick, FOGCharacterManifestationRecord& Out, FString& OutError)
{
    Out = FOGCharacterManifestationRecord();
    bool Found = false;
    FOGEntityId LocalRuler;
    if (!TryLoad(Store, Found, LocalRuler, OutError)) return false;
    if (!Found || LocalRuler != RulerId || (!IdentityId.IsEmpty() && !IdentityId.IsValid()) || !ManifestationId.IsValid() || WorldTick < 0)
    { OutError = TEXT("World deployment requires the actual local Ruler, owned Identity and canonical tick."); return false; }
    FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(ManifestationId, Found, Copy, OutError)) return false;
    bool Commandable=false;
    if (!FOGSovereigntyService(Store).CanCommandManifestation(RulerId,ManifestationId,WorldTick,NAME_None,Commandable,OutError)) return false;
    if (!Found || Copy.ManifestationId != ManifestationId || !Commandable ||
        !Copy.IdentityId.IsValid() || (!IdentityId.IsEmpty() && Copy.IdentityId != IdentityId) ||
        !Copy.ActiveVersionId.IsValid() || !Copy.IsLiveLifecycle() ||
        Copy.AcquisitionWorldTick < 0 || Copy.AcquisitionWorldTick > WorldTick)
    { OutError = TEXT("Selected body is no longer an active, already acquired owned Manifestation."); return false; }
    FName EntityKind;
    FString EntityState;
    int64 EntityRevision = 0;
    if (!Store.TryReadEntity(ManifestationId, Found, EntityKind, EntityState, EntityRevision, OutError))
        return false;
    if (!Found || EntityKind != TEXT("character_manifestation"))
    { OutError = TEXT("Selected body does not match its canonical Manifestation entity."); return false; }
    if (!FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,WorldTick,OutError)) return false;
    bool Assigned = false;
    if (!FOGGatheringDispatch::IsAssigned(Store, Copy.OwningRulerId, ManifestationId, Assigned, OutError)) return false;
    if (!Assigned && Copy.OwningRulerId!=RulerId &&
        !FOGGatheringDispatch::IsAssigned(Store,RulerId,ManifestationId,Assigned,OutError)) return false;
    if (Assigned)
    { OutError = TEXT("This Manifestation is away on a dispatch."); return false; }
    Out = MoveTemp(Copy);
    return true;
}

bool FOGGate12LocalRulerBootstrap::ReadSelectableWorldManifestation(IOGWorldStore& Store,
    const FOGEntityId& RulerId,const FOGContentId& IdentityId,const FOGEntityId& ManifestationId,
    int64 WorldTick,FOGCharacterManifestationRecord& Out,FString& OutError)
{
    Out=FOGCharacterManifestationRecord();
    FOGCharacterManifestationRecord Copy;
    if (!ReadDeployableWorldManifestation(Store,RulerId,IdentityId,ManifestationId,WorldTick,Copy,OutError))
        return false;
    bool Found=false;
    FOGManifestationManagementMetadataRecord Metadata;
    if (!Store.TryReadManifestationManagementMetadata(ManifestationId,Found,Metadata,OutError))
        return false;
    if (Found && (Metadata.ManifestationId!=ManifestationId || Metadata.bLocked))
    {
        OutError=TEXT("This Manifestation is locked or its saved selection authority is invalid.");
        return false;
    }
    Out=MoveTemp(Copy);
    return true;
}

bool FOGGate12LocalRulerBootstrap::SaveWorldSelection(
    IOGWorldStore& Store, const FOGEntityId& RulerId, const FOGEntityId& ManifestationId,
    const FOGContentId& IdentityId, int64 WorldTick, FString& OutError)
{
    OutError.Reset();
    if (WorldTick<0) { OutError=TEXT("World selection requires a nonnegative canonical tick."); return false; }
    if (!Store.BeginTransaction(OutError)) return false;
    bool bCommitted=false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            if (!Store.RollbackTransaction(RollbackError) && OutError.IsEmpty()) OutError=RollbackError;
        }
    };
    bool bBound = false;
    FOGEntityId BoundRuler;
    if (!TryLoad(Store, bBound, BoundRuler, OutError) || !bBound || BoundRuler != RulerId)
    {
        if (OutError.IsEmpty()) OutError = TEXT("Only the stored local Ruler can save a World selection.");
        return false;
    }
    if (ManifestationId.IsValid())
    {
        FOGCharacterManifestationRecord Manifestation;
        if (!ReadSelectableWorldManifestation(
                Store, RulerId, IdentityId, ManifestationId, WorldTick, Manifestation, OutError))
            return false;
    }

    FName Kind;
    FString State;
    int64 CreatedTick = 0;
    if (!Store.TryReadEntity(LocalBindingRecordId(), bBound, Kind, State, CreatedTick, OutError) || !bBound)
    {
        return false;
    }
    TSharedPtr<FJsonObject> Json;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State), Json) || !Json.IsValid())
    {
        OutError = TEXT("The existing local player binding is unreadable.");
        return false;
    }
    if (ManifestationId.IsValid())
    {
        Json->SetStringField(TEXT("worldManifestationId"), ManifestationId.ToString());
    }
    else
    {
        Json->RemoveField(TEXT("worldManifestationId"));
    }
    State.Reset();
    if (!FJsonSerializer::Serialize(Json.ToSharedRef(), TJsonWriterFactory<>::Create(&State)))
    {
        OutError = TEXT("Could not serialize the local World selection.");
        return false;
    }
    if (!Store.UpsertEntity(LocalBindingRecordId(), Kind, CreatedTick, State, OutError) ||
        !Store.CommitTransaction(OutError)) return false;
    bCommitted=true;
    return true;
}

bool FOGGate12LocalRulerBootstrap::Create(
    IOGWorldStore& Store, int64 CanonicalWorldTick,
    FOGEntityId& OutRulerId, FString& OutError)
{
    OutRulerId = FOGEntityId();
    OutError.Reset();
    if (!Store.IsOpen() || CanonicalWorldTick < 0)
    {
        OutError = TEXT("Cannot create a Ruler without an open canonical world and valid tick.");
        return false;
    }
    bool bExisting = false;
    FOGEntityId ExistingOwner;
    if (!TryLoad(Store, bExisting, ExistingOwner, OutError))
        return false;
    if (bExisting)
    {
        OutError = TEXT("A local Ruler already exists; use Continue instead of creating duplicates.");
        return false;
    }

    const FOGEntityId NewRuler = FOGEntityId::NewId();
    if (!NewRuler.IsValid() || NewRuler == LocalBindingRecordId())
    {
        OutError = TEXT("Generated Ruler ID is invalid or reserved.");
        return false;
    }
    bool bCollision = false;
    FName ExistingKind;
    FString ExistingState;
    int64 ExistingRevision = 0;
    if (!Store.TryReadEntity(NewRuler, bCollision, ExistingKind,
            ExistingState, ExistingRevision, OutError))
        return false;
    if (bCollision)
    {
        OutError = TEXT("New Ruler GUID collides with an existing world entity.");
        return false;
    }

    if (!Store.BeginTransaction(OutError))
        return false;

    auto RollBack = [&Store, &OutError]()
    {
        FString RollbackError;
        if (!Store.RollbackTransaction(RollbackError) && OutError.IsEmpty())
            OutError = RollbackError;
        return false;
    };

    // A real locally-created Ruler, not test fixture ownership.
    // Deliberately NO territories, currency, characters or banner records.
    if (!Store.UpsertEntity(NewRuler, FName(TEXT("ruler")),
            CanonicalWorldTick,
            TEXT("{\"origin\":\"explicit_local_creation\",\"schema\":1}"),
            OutError))
        return RollBack();

    const FString BindingJson = FString::Printf(
        TEXT("{\"contract\":\"gate12_local_ruler_v1\",\"rulerId\":\"%s\"}"),
        *NewRuler.ToString());
    if (!Store.UpsertEntity(LocalBindingRecordId(),
            FName(TEXT("local_ruler_binding")),
            CanonicalWorldTick, BindingJson, OutError))
        return RollBack();

    // The opening author observes actual creation in the same transaction.
    // This grants no biography, amnesia, physical location or compulsory quest.
    FOGWorldEvent Origin;
    Origin.EventId=FOGEntityId::NewId(); Origin.EventType=TEXT("ruler.created");
    Origin.PrimaryEntity=NewRuler; Origin.WorldTick=CanonicalWorldTick;
    Origin.PayloadJson=TEXT("{\"schema\":\"noworld.player-origin.v1\",\"origin\":\"player_self\",\"opening_authorship_requested\":true}");
    if (!Store.AppendWorldEvent(Origin,OutError)) return RollBack();

    if (!Store.CommitTransaction(OutError))
        return RollBack();

    bool bLoaded = false;
    FOGEntityId Verified;
    if (!TryLoad(Store, bLoaded, Verified, OutError) ||
        !bLoaded || Verified != NewRuler)
    {
        if (OutError.IsEmpty())
            OutError = TEXT("Persisted Ruler could not be verified after commit.");
        return false;
    }
    OutRulerId = NewRuler;
    return true;
}
