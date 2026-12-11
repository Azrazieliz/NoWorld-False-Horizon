#include "Runtime/OGGate12LocalRulerBootstrap.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Persistence/OGSQLiteWorldStore.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGGate12LocalPlayerCreateRestoreTest,
    "OfflineGame.Gate12.Ruler.LocalPlayerCreateRestoreNoFabricatedOwnership",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOGGate12LocalPlayerCreateRestoreTest::RunTest(const FString&)
{
    const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(),
        TEXT("Automation"), FGuid::NewGuid().ToString(EGuidFormats::Digits));
    IFileManager::Get().MakeDirectory(*Directory, true);
    const FString Database = FPaths::Combine(Directory, TEXT("ruler.db"));

    bool bPassed = true;
    FOGEntityId ExpectedCreatedOwner;
    {
        FOGSQLiteWorldStore Store;
        FString Error;
        if (!TestTrue(TEXT("Isolated SQLite fixture opens"), Store.Open(Database, Error)))
        {
            AddError(Error);
            return false;
        }

        bool bFound = false;
        FOGEntityId Existing;
        bPassed &= TestTrue(TEXT("Empty world binding reads without writing"),
            FOGGate12LocalRulerBootstrap::TryLoad(Store, bFound, Existing, Error));
        bPassed &= TestFalse(TEXT("No synthetic Ruler appeared"), bFound);
        bPassed &= TestFalse(TEXT("Empty binding has no owner"), Existing.IsValid());

        FOGEntityId Created;
        bPassed &= TestTrue(TEXT("Explicit new local Ruler transaction succeeds"),
            FOGGate12LocalRulerBootstrap::Create(Store, 17, Created, Error));
        bPassed &= TestTrue(TEXT("New Ruler ID is a genuine generated UUID"), Created.IsValid());
        ExpectedCreatedOwner = Created;
        if (!Error.IsEmpty()) AddError(Error);

        bFound = false;
        Existing = FOGEntityId();
        bPassed &= TestTrue(TEXT("Real local Ruler is recovered from same world"),
            FOGGate12LocalRulerBootstrap::TryLoad(Store, bFound, Existing, Error));
        bPassed &= TestTrue(TEXT("Existing owner is recognized"), bFound);
        bPassed &= TestTrue(TEXT("Recovered owner exactly matches created owner"),
            Existing == Created);

        FOGEntityId Duplicate;
        bPassed &= TestFalse(TEXT("Repeated new-game call must fail closed"),
            FOGGate12LocalRulerBootstrap::Create(Store, 18, Duplicate, Error));
        bPassed &= TestFalse(TEXT("Failed duplicate creates no Ruler ID"), Duplicate.IsValid());

        TArray<FOGCharacterManifestationRecord> Owned;
        bPassed &= TestTrue(TEXT("Owned roster remains queryable"),
            Store.ListCharacterManifestationsByOwner(Created, Owned, Error));
        bPassed &= TestEqual(TEXT("No fabricated Manifestations"), Owned.Num(), 0);
        TArray<FOGTerritoryClaimRecord> Claims;
        bPassed &= TestTrue(TEXT("Canonical territory claims remain queryable"),
            Store.ListTerritoryClaimsByRuler(Created, Claims, Error));
        bPassed &= TestEqual(TEXT("No fabricated controlled territories"), Claims.Num(), 0);
        bool bGachaFound = false;
        FOGGachaStateRecord Gacha;
        bPassed &= TestTrue(TEXT("Missing gacha banner state reads without writes"),
            Store.TryReadGachaState(Created, FName(TEXT("missing_banner")),
                bGachaFound, Gacha, Error));
        bPassed &= TestFalse(TEXT("No fictitious gacha banner created"), bGachaFound);
        Store.Close();
    }
    {
        FOGSQLiteWorldStore Reopened;
        FString Error;
        bPassed &= TestTrue(TEXT("Persisted world reopened without app-local sidecar"),
            Reopened.Open(Database, Error));
        bool bFound = false;
        FOGEntityId Recovered;
        bPassed &= TestTrue(TEXT("Reload resolves existing Ruler after process/world restart"),
            FOGGate12LocalRulerBootstrap::TryLoad(Reopened, bFound, Recovered, Error));
        bPassed &= TestTrue(TEXT("Reload found owner"), bFound);
        bPassed &= TestTrue(TEXT("Reload preserved exact owner UUID"),
            Recovered == ExpectedCreatedOwner);
        Reopened.Close();
    }

    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return bPassed;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOwnedWorldDeploymentAuthorityTest,
    "OfflineGame.Gate12.Ruler.WorldDeploymentRechecksPhysicalAvailability",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGOwnedWorldDeploymentAuthorityTest::RunTest(const FString&)
{
    const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"),
        FGuid::NewGuid().ToString(EGuidFormats::Digits));
    IFileManager::Get().MakeDirectory(*Directory, true);
    FOGSQLiteWorldStore Store;
    FString Error;
    FOGEntityId Ruler;
    if (!Store.Open(FPaths::Combine(Directory, TEXT("world.db")), Error) ||
        !FOGGate12LocalRulerBootstrap::Create(Store, 0, Ruler, Error))
    { AddError(Error); return false; }
    FOGCharacterManifestationRecord Copy, Out;
    Copy.ManifestationId = FOGEntityId::NewId(); Copy.OwningRulerId = Ruler;
    Copy.IdentityId = FOGContentId(TEXT("test:identity.deployment"));
    Copy.ActiveVersionId = FOGContentId(TEXT("test:version.deployment"));
    Copy.AcquisitionWorldTick = 10;
    if (!Store.UpsertCharacterManifestation(Copy, 0, Error)) { AddError(Error); return false; }
    auto Available = [&](int64 Tick)
    {
        return FOGGate12LocalRulerBootstrap::ReadDeployableWorldManifestation(
            Store, Ruler, Copy.IdentityId, Copy.ManifestationId, Tick, Out, Error);
    };
    TestFalse(TEXT("Saved roster row cannot grant deployment before acquisition"), Available(9));
    TestFalse(TEXT("Raw selection save cannot bypass acquisition admission"),
        FOGGate12LocalRulerBootstrap::SaveWorldSelection(Store, Ruler, Copy.ManifestationId, Copy.IdentityId, 9, Error));
    TestTrue(TEXT("Acquire and save the exact choice once it actually exists"),
        FOGGate12LocalRulerBootstrap::SaveWorldSelection(Store, Ruler, Copy.ManifestationId, Copy.IdentityId, 10, Error));
    TestTrue(TEXT("No new blanket anchor gate on a valid legacy-owned copy"), Available(10));
    FOGManifestationManagementMetadataRecord Flags;
    Flags.ManifestationId=Copy.ManifestationId; Flags.UpdatedWorldTick=10;
    Flags.bProtected=true; Flags.bLocked=true;
    if (!Store.UpsertManifestationManagementMetadata(Flags,Error)) { AddError(Error); return false; }
    TestFalse(TEXT("New selection cannot bypass the existing canonical roster lock"),
        FOGGate12LocalRulerBootstrap::ReadSelectableWorldManifestation(
            Store,Ruler,Copy.IdentityId,Copy.ManifestationId,10,Out,Error));
    TestFalse(TEXT("Direct saved selection cannot bypass the roster lock"),
        FOGGate12LocalRulerBootstrap::SaveWorldSelection(Store,Ruler,Copy.ManifestationId,Copy.IdentityId,10,Error));
    TestTrue(TEXT("Lock does not invent a physical checkpoint revocation rule"),Available(10));
    Flags.bLocked=false;
    if (!Store.UpsertManifestationManagementMetadata(Flags,Error)) { AddError(Error); return false; }
    TestTrue(TEXT("Protected alone does not remove selection"),
        FOGGate12LocalRulerBootstrap::SaveWorldSelection(Store,Ruler,Copy.ManifestationId,Copy.IdentityId,10,Error));
    // Emulate retained/imported data where generic entity kind and ownership
    // row diverged. The historical typed row persists, but cannot admit a body.
    if (!Store.UpsertEntity(Copy.ManifestationId, TEXT("character"), 10, TEXT("{}"), Error))
    { AddError(Error); return false; }
    TestFalse(TEXT("Live ownership row cannot authorize a different canonical entity kind"), Available(10));
    TestFalse(TEXT("Rejected projection exposes no Manifestation"), Out.ManifestationId.IsValid());
    TestFalse(TEXT("World selection cannot save a mismatched physical entity"),
        FOGGate12LocalRulerBootstrap::SaveWorldSelection(Store, Ruler, Copy.ManifestationId, Copy.IdentityId, 10, Error));
    if (!Store.UpsertEntity(Copy.ManifestationId, TEXT("character_manifestation"), 10, TEXT("{}"), Error))
    { AddError(Error); return false; }
    TestTrue(TEXT("The exact restored canonical kind can deploy"), Available(10));
    FOGDispatchRecord Order;
    Order.DispatchId = FOGEntityId::NewId(); Order.OwnerEntityId = Ruler;
    Order.Status = EOGDispatchStatus::Active; Order.StartWorldTick = 11; Order.ResolveWorldTick = 20;
    Order.ParticipantEntityIds.Add(Copy.ManifestationId);
    if (!Store.UpsertDispatch(Order, 11, Error)) { AddError(Error); return false; }
    TestFalse(TEXT("A later physical reservation invalidates the previously deployable choice"), Available(12));
    TestTrue(TEXT("Deployment denial identifies actual dispatch reservation"), Error.Contains(TEXT("away on a dispatch")));
    TestFalse(TEXT("Restored UUID derives Identity but still cannot ignore reservation"),
        FOGGate12LocalRulerBootstrap::ReadDeployableWorldManifestation(
            Store, Ruler, FOGContentId(), Copy.ManifestationId, 12, Out, Error));
    TestTrue(TEXT("Player can always select the Ruler without a deployment gate"),
        FOGGate12LocalRulerBootstrap::SaveWorldSelection(Store, Ruler, FOGEntityId(), FOGContentId(), 12, Error));
    Order.Status = EOGDispatchStatus::Succeeded;
    if (!Store.UpsertDispatch(Order, 11, Error)) { AddError(Error); return false; }
    TestTrue(TEXT("Legitimate return restores deployment"), Available(20));
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGGate12LocalPlayerBindingCollisionTest,
    "OfflineGame.Gate12.Ruler.ReservedBindingCollisionFailsClosed",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOGGate12LocalPlayerBindingCollisionTest::RunTest(const FString&)
{
    const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(),
        TEXT("Automation"), FGuid::NewGuid().ToString(EGuidFormats::Digits));
    IFileManager::Get().MakeDirectory(*Directory, true);
    FOGSQLiteWorldStore Store;
    FString Error;
    if (!TestTrue(TEXT("Collision fixture opened"),
            Store.Open(FPaths::Combine(Directory, TEXT("collision.db")), Error)))
        return false;

    const bool bReserved = Store.UpsertEntity(
        FOGGate12LocalRulerBootstrap::LocalBindingRecordId(),
        FName(TEXT("unrelated_existing_data")), 0, TEXT("{}"), Error);
    TestTrue(TEXT("Existing unrelated record staged without alteration"), bReserved);

    bool bFound = false;
    FOGEntityId Owner;
    const bool bRead = FOGGate12LocalRulerBootstrap::TryLoad(
        Store, bFound, Owner, Error);
    TestFalse(TEXT("Foreign owner-binding collision rejected"), bRead);
    TestFalse(TEXT("No stolen owner"), Owner.IsValid());

    FOGEntityId Created;
    TestFalse(TEXT("No overwrite of another world's reserved record"),
        FOGGate12LocalRulerBootstrap::Create(Store, 0, Created, Error));
    TestFalse(TEXT("Failure does not invent an ID"), Created.IsValid());

    bool bSame = false;
    FName Kind;
    FString Payload;
    int64 Revision = -1;
    TestTrue(TEXT("Original record can still be read"), Store.TryReadEntity(
        FOGGate12LocalRulerBootstrap::LocalBindingRecordId(),
        bSame, Kind, Payload, Revision, Error));
    TestTrue(TEXT("Original reserved slot still exists"), bSame);
    TestEqual(TEXT("Foreign record type remains unchanged"),
        Kind, FName(TEXT("unrelated_existing_data")));

    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}
#endif
