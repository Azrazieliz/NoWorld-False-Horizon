#if WITH_DEV_AUTOMATION_TESTS
#include "Runtime/OGFoundationWorldSimulationRuntime.h"
#include "Characters/OGCharacterConstitution.h"
#include "Misc/ScopeExit.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGWorldDirectorService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGSharedWorldStateService.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonWriter.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
struct FWorldBodyFixture
{
    FOGSQLiteWorldStore Store;
    FString Path, Error;
    FOGEntityId Entity = FOGEntityId::NewId(), Location = FOGEntityId::NewId();
    FOGWorldDirectorScheduleRecord Schedule;
    TStrongObjectPtr<UOGWorldSimulationDefinition> Definition{NewObject<UOGWorldSimulationDefinition>()};
    ~FWorldBodyFixture() { Store.Close(); if (!Path.IsEmpty()) IFileManager::Get().Delete(*Path); }
    FString State(const FString& Availability = TEXT("ready")) const
    {
        return FString::Printf(TEXT("{\"active_schedule\":\"%s\",\"state\":\"%s\",\"retained\":\"unchanged\"}"),
            *Schedule.ScheduleId.ToString(), *Availability);
    }
    bool Open()
    {
        const auto Folder = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"));
        IFileManager::Get().MakeDirectory(*Folder, true);
        Path = FPaths::Combine(Folder, FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".worldbody.db"));
        Definition->DefinitionId = FOGContentId(TEXT("test:world_body"));
        Definition->EntityKind = TEXT("test_body");
        Definition->ScheduleIdField = TEXT("active_schedule");
        Definition->MovementContext = TEXT("test_context");
        Definition->RequiredStateValues.Add(TEXT("state"), TEXT("ready"));
        Definition->AbsentStateValues.Add(TEXT("state"), TEXT("absent"));
        Definition->ArrivalStateField = TEXT("state"); Definition->ArrivalStateValue = TEXT("arrived");
        Definition->AcceptanceRadiusCm = 2.f; Definition->RefreshIntervalSeconds = 1.f;
        Definition->CheckpointIntervalWorldTicks = 5;
        if (!Store.Open(Path, Error) ||
            !Store.UpsertEntity(Location, TEXT("test_location"), 0, TEXT("{}"), Error) ||
            !Store.UpsertEntity(Entity, Definition->EntityKind, 0, TEXT("{}"), Error)) return false;
        FOGLocationRecord L; L.LocationId = Location; L.Kind = TEXT("test_location");
        if (!Store.UpsertLocation(L, 0, Error)) return false;
        FOGWorldPresenceRecord P; P.EntityId = Entity; P.LocationId = Location;
        P.MovementContext = Definition->MovementContext;
        if (!FOGSharedWorldStateService(Store).UpdatePhysicalPresence(P, Error)) return false;
        auto J = MakeShared<FJsonObject>();
        J->SetStringField(TEXT("audit_reason"), TEXT("Isolated native regression fixture"));
        J->SetObjectField(TEXT("world_state_inputs"), MakeShared<FJsonObject>());
        J->SetObjectField(TEXT("package_versions"), MakeShared<FJsonObject>());
        J->SetStringField(TEXT("resolver_key"), FOGFoundationWorldSimulationRuntime::ResolverKey().ToString());
        J->SetStringField(TEXT("definition_id"), Definition->DefinitionId.ToString());
        J->SetStringField(TEXT("subject_id"), Entity.ToString());
        J->SetStringField(TEXT("location_id"), Location.ToString());
        J->SetStringField(TEXT("movement_context"), Definition->MovementContext.ToString());
        TArray<TSharedPtr<FJsonValue>> Position;
        Position.Add(MakeShared<FJsonValueNumber>(100.)); Position.Add(MakeShared<FJsonValueNumber>(0.));
        Position.Add(MakeShared<FJsonValueNumber>(0.)); J->SetArrayField(TEXT("local_position"), Position);
        FOGWorldDirectorScheduleRequest R; R.ContentId = FOGContentId(TEXT("test:world_body_route"));
        R.EarliestStartWorldTick = R.LatestStartWorldTick = 10;
        FJsonSerializer::Serialize(J, TJsonWriterFactory<>::Create(&R.DecisionProvenanceJson));
        return FOGWorldDirectorService(Store).ScheduleEligibleContent(R, Schedule, Error) &&
            Store.UpsertEntity(Entity, Definition->EntityKind, 0, State(), Error);
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGWorldBodyArrivalReplayTest,
    "OfflineGame.Foundation.WorldBody.ArrivalReopenAndReplayAreAtomic",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGWorldBodyArrivalReplayTest::RunTest(const FString&)
{
    FWorldBodyFixture F; if (!TestTrue(TEXT("Open isolated canonical fixture"), F.Open())) return false;
    FOGFoundationWorldSimulationRuntime Runtime(F.Store); FOGFoundationWorldBodyState Before, Active;
    if (!TestTrue(TEXT("Read existing schedule"), Runtime.Read(*F.Definition, F.Entity, 9, Before, F.Error))) return false;
    TestFalse(TEXT("A future schedule cannot activate"), Runtime.ActivateDue(*F.Definition, Before, 9, F.Error));
    auto RawActive = F.Schedule;
    RawActive.Status = TEXT("active");
    if (!F.Store.BeginTransaction(F.Error) || !F.Store.UpsertWorldDirectorSchedule(RawActive, 10, F.Error))
        return false;
    TestFalse(TEXT("A raw active row cannot authorize native movement"),
        Runtime.Read(*F.Definition, F.Entity, 10, Active, F.Error));
    auto ForgedCheckpoint = Before;
    ForgedCheckpoint.Schedule = RawActive;
    bool ForgedChange = false;
    TestFalse(TEXT("Raw active state cannot persist a narrative physical checkpoint"),
        Runtime.Checkpoint(*F.Definition, ForgedCheckpoint, FVector(50,0,0), 10, false, ForgedChange, F.Error));
    if (!F.Store.RollbackTransaction(F.Error)) return false;
    if (!TestTrue(TEXT("Activate at canonical deadline"), Runtime.ActivateDue(*F.Definition, Before, 10, F.Error)) ||
        !TestTrue(TEXT("Read active authority"), Runtime.Read(*F.Definition, F.Entity, 10, Active, F.Error))) return false;
    bool Changed = false;
    TestTrue(TEXT("A stationary checkpoint is accepted without a consequence"),
        Runtime.Checkpoint(*F.Definition, Active, FVector::ZeroVector, 10, false, Changed, F.Error));
    TestFalse(TEXT("No duplicate progress receipt for a stationary body"), Changed);
    TestFalse(TEXT("Generic Director completion cannot settle native navigation without the physical writer"),
        FOGWorldDirectorService(F.Store).CompleteSchedule(F.Schedule.ScheduleId,10,TEXT("{}"),F.Error));
    FOGWorldDirectorScheduleRecord StillActive; bool FoundSchedule=false;
    if (!F.Store.TryReadWorldDirectorSchedule(F.Schedule.ScheduleId,FoundSchedule,StillActive,F.Error)) return false;
    TestTrue(TEXT("Rejected generic settlement leaves the physical schedule active"),
        FoundSchedule && StillActive.Status==TEXT("active"));
    TestFalse(TEXT("Path completion far from goal cannot arrive"),
        Runtime.Checkpoint(*F.Definition, Active, FVector::ZeroVector, 10, true, Changed, F.Error));
    if (!TestTrue(TEXT("Actual intermediate motion checkpoints"),
        Runtime.Checkpoint(*F.Definition, Active, FVector(50,0,0), 11, false, Changed, F.Error)) ||
        !TestTrue(TEXT("Read checkpoint"), Runtime.Read(*F.Definition, F.Entity, 11, Active, F.Error))) return false;
    TestEqual(TEXT("Canonical physical position retained"), Active.Presence.LocalPosition, FVector(50,0,0));
    if (!TestTrue(TEXT("Measured arrival commits"), Runtime.Checkpoint(*F.Definition, Active,
        FVector(100,0,0), 12, true, Changed, F.Error))) return false;
    TestTrue(TEXT("First arrival changes state"), Changed);
    F.Store.Close();
    if (!TestTrue(TEXT("Reopen same canonical database"), F.Store.Open(F.Path, F.Error))) return false;
    FOGFoundationWorldSimulationRuntime Reopened(F.Store);
    if (!TestTrue(TEXT("Crash/rebind replay is inert"), Reopened.Checkpoint(*F.Definition, Active,
        FVector(100,0,0), 13, true, Changed, F.Error))) return false;
    TestFalse(TEXT("No duplicate state transition"), Changed);
    FOGFoundationWorldBodyState Final;
    if (!TestTrue(TEXT("Read recovered authority"), Reopened.Read(*F.Definition, F.Entity, 13, Final, F.Error))) return false;
    TestEqual(TEXT("Director remains completed"), Final.Schedule.Status, FName(TEXT("completed")));
    TestTrue(TEXT("Unrelated canonical state survives"), Final.EntityJson.Contains(TEXT("unchanged")));
    TestTrue(TEXT("Authored activity transition survives"), Final.EntityJson.Contains(TEXT("arrived")));
    TArray<FOGWorldEvent> Events;
    if (!F.Store.ListWorldEvents(F.Entity, FOGFoundationWorldSimulationRuntime::ArrivalEventType(),
        false, 32, Events, F.Error)) return false;
    TestEqual(TEXT("Exactly one arrival consequence after reopen"), Events.Num(), 1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGWorldControlledBodyAcquisitionChronologyTest,
    "OfflineGame.Foundation.WorldBody.ControlRequiresAcquiredManifestation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGWorldControlledBodyAcquisitionChronologyTest::RunTest(const FString&)
{
    FWorldBodyFixture F;
    if (!F.Open()) { AddError(F.Error); return false; }
    FOGEntityId Ruler;
    if (!FOGGate12LocalRulerBootstrap::Create(F.Store, 0, Ruler, F.Error))
    { AddError(F.Error); return false; }
    auto* Definition = F.Definition.Get();
    Definition->bControlledPresence = true;
    Definition->EntityKind = TEXT("character_manifestation");
    Definition->RequiredStateValues.Reset();
    Definition->RequiredStateValues.Add(TEXT("state"), TEXT("ready"));
    Definition->AbsentStateValues.Reset();
    Definition->ScheduleIdField = NAME_None;
    Definition->ArrivalStateField = NAME_None;
    Definition->ArrivalStateValue.Reset();
    Definition->AcceptanceRadiusCm = 0.f;

    FOGCharacterManifestationRecord Copy;
    Copy.ManifestationId = FOGEntityId::NewId(); Copy.OwningRulerId = Ruler;
    Copy.IdentityId = FOGContentId(TEXT("test:identity.control"));
    Copy.ActiveVersionId = FOGContentId(TEXT("test:version.control"));
    Copy.CurrentRarity = TEXT("MR"); Copy.AcquisitionWorldTick = 8;
    FOGWorldPresenceRecord Presence;
    Presence.EntityId = Copy.ManifestationId; Presence.LocationId = F.Location;
    Presence.MovementContext = Definition->MovementContext;
    if (!F.Store.UpsertCharacterManifestation(Copy, 0, F.Error) ||
        !F.Store.UpsertEntity(Copy.ManifestationId, TEXT("character_manifestation"), 0, TEXT("{\"state\":\"ready\"}"), F.Error) ||
        !F.Store.UpsertWorldPresence(Presence, F.Error))
    { AddError(F.Error); return false; }

    FOGFoundationWorldSimulationRuntime Runtime(F.Store);
    FOGFoundationWorldBodyState Proof;
    TestFalse(TEXT("Physical presence alone cannot authorize control before acquisition"),
        Runtime.Read(*Definition, Copy.ManifestationId, 7, Proof, F.Error));
    if (!TestTrue(TEXT("Existing owned controlled route remains available exactly at acquisition"),
        Runtime.Read(*Definition, Copy.ManifestationId, 8, Proof, F.Error))) return false;
    bool Changed = false;
    TestFalse(TEXT("An acquired proof cannot be reused for a backdated movement"),
        Runtime.CheckpointControlled(*Definition, Proof, FVector(10,0,0), 7, Changed, F.Error));
    TestFalse(TEXT("Rejected movement does not commit"), Changed);
    TestTrue(TEXT("No blanket first-anchor gate on the already-authorized physical control route"),
        Runtime.CheckpointControlled(*Definition, Proof, FVector(10,0,0), 8, Changed, F.Error));
    TestTrue(TEXT("Current acquired movement commits"), Changed);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGWorldControlledReturnAnchoringTest,
    "OfflineGame.Foundation.WorldBody.PhysicalReturnAnchorsOnlyAtUniqueProvenLocation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGWorldControlledReturnAnchoringTest::RunTest(const FString&)
{
    FWorldBodyFixture F;
    if (!F.Open()) { AddError(F.Error); return false; }
    FOGEntityId Ruler;
    if (!FOGGate12LocalRulerBootstrap::Create(F.Store, 0, Ruler, F.Error))
    { AddError(F.Error); return false; }

    auto* Definition = F.Definition.Get();
    Definition->bControlledPresence = true;
    Definition->EntityKind = TEXT("ruler");
    Definition->RequiredStateValues.Reset();
    Definition->RequiredStateValues.Add(TEXT("origin"), TEXT("explicit_local_creation"));
    Definition->ScheduleIdField = NAME_None;
    Definition->ArrivalStateField = NAME_None;
    Definition->ArrivalStateValue.Reset();
    Definition->AcceptanceRadiusCm = 0.f;

    FOGWorldPresenceRecord Presence;
    Presence.EntityId = Ruler;
    Presence.LocationId = F.Location;
    Presence.MovementContext = Definition->MovementContext;
    if (!F.Store.UpsertWorldPresence(Presence, F.Error)) { AddError(F.Error); return false; }

    const FOGEntityId SecondLocation = FOGEntityId::NewId(), TerritoryA = FOGEntityId::NewId(),
        TerritoryB = FOGEntityId::NewId(), CopyId = FOGEntityId::NewId(),
        ExistingId = FOGEntityId::NewId(), RetiredId = FOGEntityId::NewId(), FutureId = FOGEntityId::NewId();
    auto SeedCopy = [&](const FOGEntityId& Id, int64 Tick, FName Status)
    {
        FOGCharacterManifestationRecord Copy;
        Copy.ManifestationId = Id; Copy.OwningRulerId = Ruler;
        Copy.IdentityId = FOGContentId(TEXT("test:identity.return"));
        Copy.ActiveVersionId = FOGContentId(TEXT("test:version.return"));
        Copy.CurrentRarity = TEXT("MR"); Copy.AcquisitionWorldTick = Tick; Copy.LifecycleState = Status;
        return F.Store.UpsertCharacterManifestation(Copy, Tick, F.Error);
    };
    if (!SeedCopy(CopyId, 0, TEXT("active")) || !SeedCopy(ExistingId, 0, TEXT("active")) ||
        !SeedCopy(RetiredId, 0, TEXT("converged")) || !SeedCopy(FutureId, 8, TEXT("active")))
    { AddError(F.Error); return false; }

    FOGFoundationWorldSimulationRuntime Runtime(F.Store);
    auto Checkpoint = [&](int64 Tick)
    {
        FOGFoundationWorldBodyState Proof;
        bool Changed = false;
        return Runtime.Read(*Definition, Ruler, Tick, Proof, F.Error) &&
            Runtime.CheckpointControlled(*Definition, Proof, FVector(Tick * 10,0,0), Tick, Changed, F.Error) && Changed;
    };
    auto CheckAnchor = [&](const TCHAR* Label, const FOGEntityId& Id, const FOGEntityId& Territory, int64 Tick)
    {
        FOGCharacterManifestationRecord Copy;
        bool Found = false;
        return TestTrue(Label, F.Store.TryReadCharacterManifestation(Id, Found, Copy, F.Error) && Found &&
            Copy.WorldModeAnchorTerritoryId == Territory && Copy.WorldModeAnchorTick == Tick);
    };
    if (!TestTrue(TEXT("Movement with no canonical claim still commits"), Checkpoint(1))) return false;
    CheckAnchor(TEXT("No location claim does not anchor"), CopyId, FOGEntityId(), 0);

    FOGLocationRecord OtherLocation;
    OtherLocation.LocationId = SecondLocation; OtherLocation.Kind = TEXT("test_location");
    if (!F.Store.UpsertLocation(OtherLocation, 0, F.Error)) return false;
    auto SeedTerritory = [&](const FOGEntityId& Id)
    {
        FOGTerritoryRecord Territory; Territory.TerritoryId = Id;
        Territory.RulerId = Ruler; Territory.RootLocationId = F.Location;
        Territory.bMainTerritory = Id == TerritoryB;
        FOGLocationTerritoryRecord Membership;
        Membership.LocationId = F.Location; Membership.TerritoryId = Id;
        FOGTerritoryClaimRecord Claim; Claim.ClaimId = FOGEntityId::NewId();
        Claim.TerritoryId = Id; Claim.RulerId = Ruler; Claim.ControlState = TEXT("effective");
        Claim.ClaimStartWorldTick = Claim.UpdatedWorldTick = 3;
        return F.Store.UpsertTerritory(Territory, 0, F.Error) &&
            F.Store.UpsertLocationTerritory(Membership, F.Error, 0) &&
            F.Store.UpsertTerritoryClaim(Claim, 3, F.Error);
    };
    if (!SeedTerritory(TerritoryA) || !SeedTerritory(TerritoryB))
    { AddError(F.Error); return false; }
    if (!TestTrue(TEXT("Future and ambiguous evidence still permits movement"), Checkpoint(2) && Checkpoint(3)))
    { AddError(F.Error); return false; }
    CheckAnchor(TEXT("No winner is guessed among overlapping controlled territories"), CopyId, FOGEntityId(), 0);

    FOGLocationTerritoryRecord Exclusive;
    Exclusive.LocationId = SecondLocation; Exclusive.TerritoryId = TerritoryA;
    Presence.LocationId = SecondLocation; Presence.UpdatedWorldTick = 4;
    FOGEntityId HistoricalAnchor;
    if (!F.Store.UpsertLocationTerritory(Exclusive, F.Error, 4) ||
        !F.Store.UpsertWorldPresence(Presence, F.Error) ||
        !FOGTerritoryControlService(F.Store).AnchorManifestationForWorldMode(Ruler, ExistingId, 4, HistoricalAnchor, F.Error) ||
        HistoricalAnchor != TerritoryB ||
        !TestTrue(TEXT("Measured movement at the uniquely proven location commits"), Checkpoint(5)))
    { AddError(F.Error); return false; }
    CheckAnchor(TEXT("First return anchors the owned acquired copy"), CopyId, TerritoryA, 5);
    CheckAnchor(TEXT("Existing first anchor stays untouched"), ExistingId, TerritoryB, 4);
    CheckAnchor(TEXT("Non-live ownership is not anchored"), RetiredId, FOGEntityId(), 0);
    CheckAnchor(TEXT("Future ownership is not anchored"), FutureId, FOGEntityId(), 0);
    TArray<FOGWorldEvent> Receipts;
    TestTrue(TEXT("Movement and first anchor share one retained receipt"),
        F.Store.ListWorldEvents(Ruler, FOGFoundationWorldSimulationRuntime::ControlledCheckpointEventType(),
            true, 10, Receipts, F.Error) && Receipts.Num() == 1 &&
        Receipts[0].WorldTick == 5 && Receipts[0].RelatedEntities.Contains(CopyId));
    FOGWorldPresenceRecord Saved;
    bool Found = false;
    TestTrue(TEXT("Same canonical checkpoint retains chosen exact Location and real movement"),
        F.Store.TryReadWorldPresence(Ruler, Found, Saved, F.Error) && Found && Saved.LocationId == SecondLocation &&
        Saved.LocalPosition == FVector(50,0,0) && Saved.UpdatedWorldTick == 5);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGWorldBodyAuthorityFenceTest,
    "OfflineGame.Foundation.WorldBody.ExternalStateAndPresenceInvalidateMotion",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGWorldBodyAuthorityFenceTest::RunTest(const FString&)
{
    FWorldBodyFixture F; if (!F.Open()) return false;
    FOGFoundationWorldSimulationRuntime Runtime(F.Store); FOGFoundationWorldBodyState Before, Active, Absent;
    if (!Runtime.Read(*F.Definition, F.Entity, 10, Before, F.Error) ||
        !Runtime.ActivateDue(*F.Definition, Before, 10, F.Error) ||
        !Runtime.Read(*F.Definition, F.Entity, 10, Active, F.Error)) return false;
    auto External = Active.Presence; External.LocalPosition = FVector(25,0,0); External.UpdatedWorldTick = 10;
    if (!FOGSharedWorldStateService(F.Store).UpdatePhysicalPresence(External, F.Error)) return false;
    bool Changed = false;
    TestFalse(TEXT("Same-tick external presence cannot be overwritten by stale body"),
        Runtime.Checkpoint(*F.Definition, Active, FVector(50,0,0), 11, false, Changed, F.Error));
    if (!Runtime.Read(*F.Definition, F.Entity, 11, Active, F.Error) ||
        !F.Store.UpsertEntity(F.Entity, F.Definition->EntityKind, 11, F.State(TEXT("absent")), F.Error)) return false;
    TestFalse(TEXT("World state changes stop obsolete arrival"), Runtime.Checkpoint(*F.Definition,
        Active, FVector(100,0,0), 12, true, Changed, F.Error));
    if (!Runtime.Read(*F.Definition, F.Entity, 12, Absent, F.Error)) return false;
    TestTrue(TEXT("Body suppression is derived from canonical state"), Absent.bAbsent);
    TestFalse(TEXT("Absent body cannot execute schedule"), Absent.bAvailable);
    TestEqual(TEXT("Rejected writes preserve external position"), Absent.Presence.LocalPosition, FVector(25,0,0));
    TestEqual(TEXT("Arrival was not fabricated"), Absent.Schedule.Status, FName(TEXT("active")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGWorldBodyProvenanceAndTransactionTest,
    "OfflineGame.Foundation.WorldBody.ForeignSubjectAndUncommittedEffectsAreRejected",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGWorldBodyProvenanceAndTransactionTest::RunTest(const FString&)
{
    FWorldBodyFixture F; if (!F.Open()) return false;
    FOGFoundationWorldSimulationRuntime Runtime(F.Store); FOGFoundationWorldBodyState State;
    if (!Runtime.Read(*F.Definition, F.Entity, 10, State, F.Error) ||
        !F.Store.BeginTransaction(F.Error)) return false;
    TestFalse(TEXT("A body cannot accept effects inside another caller's uncommitted transaction"),
        Runtime.ActivateDue(*F.Definition, State, 10, F.Error));
    if (!F.Store.RollbackTransaction(F.Error)) return false;
    auto Tampered = F.Schedule;
    TSharedPtr<FJsonObject> Json;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Tampered.DecisionProvenanceJson), Json) || !Json) return false;
    Json->SetStringField(TEXT("subject_id"), FOGEntityId::NewId().ToString());
    FJsonSerializer::Serialize(Json.ToSharedRef(), TJsonWriterFactory<>::Create(&Tampered.DecisionProvenanceJson));
    TestFalse(TEXT("The canonical writer rejects replacement of pending execution provenance"),
        F.Store.UpsertWorldDirectorSchedule(Tampered, 10, F.Error));
    FOGWorldDirectorScheduleRequest Foreign;
    Foreign.ContentId = FOGContentId(TEXT("test:foreign_world_body_route"));
    Foreign.EarliestStartWorldTick = Foreign.LatestStartWorldTick = 10;
    Foreign.DecisionProvenanceJson = Tampered.DecisionProvenanceJson;
    FOGWorldDirectorScheduleRecord ForeignSchedule;
    if (!FOGWorldDirectorService(F.Store).ScheduleEligibleContent(Foreign, ForeignSchedule, F.Error) ||
        !F.Store.UpsertEntity(F.Entity, F.Definition->EntityKind, 10,
            FString::Printf(TEXT("{\"state\":\"ready\",\"active_schedule\":\"%s\"}"),
                *ForeignSchedule.ScheduleId.ToString()), F.Error)) return false;
    TestFalse(TEXT("A schedule for another subject cannot drive this body"),
        Runtime.Read(*F.Definition, F.Entity, 10, State, F.Error));
    bool Found = false; FOGWorldDirectorScheduleRecord Persisted;
    if (!F.Store.TryReadWorldDirectorSchedule(F.Schedule.ScheduleId, Found, Persisted, F.Error)) return false;
    TestTrue(TEXT("Original schedule still exists"), Found);
    TestEqual(TEXT("Rejected bindings never activate a schedule"), Persisted.Status, FName(TEXT("scheduled")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGWorldBodyConstitutionAuthorityTest,
    "OfflineGame.Foundation.WorldBody.CommittedConstitutionMovementAuthority",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGWorldBodyConstitutionAuthorityTest::RunTest(const FString&)
{
    FWorldBodyFixture F; if (!F.Open()) return false;
    F.Definition->RequiredMovementCapabilities.Add(TEXT("Test.WorldMovement"));
    FOGFoundationWorldSimulationRuntime Runtime(F.Store);
    FOGFoundationWorldBodyState Before, Active, Unavailable;
    if (!TestTrue(TEXT("Read existing body without inventing constitution"), Runtime.Read(*F.Definition,F.Entity,10,Before,F.Error))) return false;
    TestTrue(TEXT("Missing constitution denies movement but not body existence"), !Before.bAvailable && !Before.bAbsent);
    TestFalse(TEXT("Cannot activate without exact capability"),Runtime.ActivateDue(*F.Definition,Before,10,F.Error));

    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return false;
    Library->EnsureDiscovered();
    const FString Suffix=FGuid::NewGuid().ToString(EGuidFormats::Digits);
    auto* Package=CreatePackage(*(TEXT("/Game/NoWorldQualification/WorldMovement_")+Suffix));
    auto* Body=NewObject<UOGCharacterConstitutionDefinition>(Package,TEXT("Body"),RF_Public|RF_Standalone);
    Body->DefinitionId=FOGContentId(TEXT("test:movement.body.")+Suffix);
    Body->BodyPlanId=FOGContentId(TEXT("test:movement.plan.")+Suffix);
    Body->OriginalSourceReference=TEXT("isolated canonical World movement regression");
    FOGConstitutionPart Part; Part.PartId=FOGContentId(TEXT("test:movement.part"));
    Part.ProvidedCapabilities.Add(TEXT("Test.WorldMovement")); Body->Parts.Add(Part);
    FOGConstitutionClaim Disable; Disable.Priority.SourceRuleId=FOGContentId(TEXT("test:movement.disable"));
    Disable.Target=EOGConstitutionClaimTarget::Capability; Disable.Capability=TEXT("Test.WorldMovement"); Disable.bEnable=false;
    FOGConstitutionCondition Condition; Condition.Kind=EOGConstitutionConditionKind::EntityState;
    Condition.EntityField=TEXT("locomotion"); Condition.ExpectedValue=TEXT("disabled"); Disable.Conditions.Add(Condition);
    Body->Claims.Add(Disable);
    auto* Profile=NewObject<UOGSystemBindingDefinition>(Package,TEXT("Profile"),RF_Public|RF_Standalone);
    Profile->DefinitionId=FOGContentId(TEXT("test:movement.profile.")+Suffix);
    FOGSystemBindingEntry Binding; Binding.Slot=TEXT("body"); Binding.Definition.System=TEXT("constitution");
    Binding.Definition.Id=Body->DefinitionId; Binding.ReceiverClass=UOGCharacterConstitutionReceiver::StaticClass();
    Profile->Bindings.Add(Binding);
    auto* Bundle=NewObject<UOGDefinitionBundle>(Package,TEXT("Bundle"),RF_Public|RF_Standalone);
    Bundle->BundleId=FOGContentId(TEXT("test:movement.bundle.")+Suffix);
    FOGDefinitionAssetEntry B; B.System=TEXT("constitution"); B.Id=Body->DefinitionId; B.Asset=Body;
    FOGDefinitionAssetEntry P; P.System=TEXT("binding"); P.Id=Profile->DefinitionId; P.Asset=Profile;
    Bundle->Assets={B,P};
    if (!TestTrue(TEXT("Publish exact movement constitution"),Library->InstallBundle(Bundle,F.Error))) return false;
    bool bPublished=true;
    ON_SCOPE_EXIT { if (bPublished) { FString Cleanup; Library->RemoveBundle(Bundle->BundleId,Cleanup); } };
    auto EntityState=[&](const TCHAR* Locomotion)
    {
        FString State=F.State(); State.LeftChopInline(1);
        State+=FString::Printf(TEXT(",\"system_binding_id\":\"%s\",\"locomotion\":\"%s\"}"),
            *Profile->DefinitionId.ToString(),Locomotion);
        return State;
    };
    if (!F.Store.UpsertEntity(F.Entity,F.Definition->EntityKind,10,EntityState(TEXT("enabled")),F.Error) ||
        !Runtime.Read(*F.Definition,F.Entity,10,Before,F.Error)) return false;
    TestTrue(TEXT("Committed authored capability enables exact movement"),Before.bAvailable && Before.MovementDefinitionId==Body->DefinitionId);
    if (!TestTrue(TEXT("Activate with actual authority"),Runtime.ActivateDue(*F.Definition,Before,10,F.Error)) ||
        !Runtime.Read(*F.Definition,F.Entity,10,Active,F.Error)) return false;
    if (!F.Store.UpsertEntity(F.Entity,F.Definition->EntityKind,11,EntityState(TEXT("disabled")),F.Error) ||
        !Runtime.Read(*F.Definition,F.Entity,11,Unavailable,F.Error)) return false;
    TestTrue(TEXT("Canonical capability loss stops movement without hiding body"),!Unavailable.bAvailable && !Unavailable.bAbsent);
    bool Changed=false;
    TestFalse(TEXT("Old movement authority cannot fabricate arrival"),Runtime.Checkpoint(*F.Definition,Active,FVector(100,0,0),11,true,Changed,F.Error));
    TestFalse(TEXT("No rejected movement consequence"),Changed);
    TestEqual(TEXT("Canonical presence retained"),Unavailable.Presence.LocalPosition,FVector::ZeroVector);
    if (!TestTrue(TEXT("Withdraw source definition after scoped consumers release"),Library->RemoveBundle(Bundle->BundleId,F.Error))) return false;
    bPublished=false;
    if (!Runtime.Read(*F.Definition,F.Entity,12,Unavailable,F.Error)) return false;
    TestTrue(TEXT("Unavailable declared source denies movement without erasing body"),!Unavailable.bAvailable && !Unavailable.bAbsent);
    TestFalse(TEXT("Withdrawn source cannot checkpoint"),Runtime.Checkpoint(*F.Definition,Active,FVector(50,0,0),12,false,Changed,F.Error));
    return true;
}

#endif
