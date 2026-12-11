#include "Characters/OGCharacterConstitution.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "Progression/OGCharacterProgressionService.h"
#include "World/OGTraversalFramework.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/Package.h"
#include "Misc/ScopeExit.h"

namespace
{
struct FConstitutionFixture
{
    FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()/TEXT("Automation/Constitution")/FGuid::NewGuid().ToString(EGuidFormats::Digits));
    FOGSQLiteWorldStore Store;
    FOGEntityId Entity=FOGEntityId::NewId(), Witness=FOGEntityId::NewId();
    FOGFoundationCharacterContext Context;
    FString Error;
    bool Open()
    {
        Context.EntityId=Entity;
        return Store.Open(Root/TEXT("world.db"),Error) &&
            Store.UpsertEntity(Entity,TEXT("ruler"),0,TEXT("{\"history\":\"original\"}"),Error) &&
            Store.UpsertEntity(Witness,TEXT("npc"),0,TEXT("{}"),Error);
    }
    ~FConstitutionFixture() { Store.Close(); IFileManager::Get().DeleteDirectory(*Root,false,true); }
};
FOGContentId Id(const TCHAR* Value) { return FOGContentId(Value); }
FOGConstitutionCondition Source(EOGConstitutionConditionKind Kind,const TCHAR* Value)
{ FOGConstitutionCondition C; C.Kind=Kind; C.Id=Id(Value); return C; }
FOGConstitutionClaim Claim(const TCHAR* Rule,FName Capability,bool Enable=true)
{
    FOGConstitutionClaim C; C.Priority.SourceRuleId=Id(Rule);
    C.Capability=Capability; C.bEnable=Enable; return C;
}
TStrongObjectPtr<UOGCharacterConstitutionDefinition> Definition()
{
    TStrongObjectPtr<UOGCharacterConstitutionDefinition> D(NewObject<UOGCharacterConstitutionDefinition>());
    D->DefinitionId=Id(TEXT("test:constitution")); D->BodyPlanId=Id(TEXT("test:body"));
    D->OriginalSourceReference=TEXT("isolated canonical causal projection regression");
    FOGConstitutionPart Body; Body.PartId=Id(TEXT("test:body.core"));
    FOGConstitutionPart Appendage; Appendage.PartId=Id(TEXT("test:body.appendage"));
    Appendage.ParentPartId=Body.PartId; Appendage.bInitiallyPresent=false;
    FOGConstitutionPart End; End.PartId=Id(TEXT("test:body.end"));
    End.ParentPartId=Appendage.PartId; End.ProvidedCapabilities.Add(FOGTraversalCapabilityIds::Climb);
    D->Parts={End,Body,Appendage}; // Deliberately not parent-first.
    auto Grow=Claim(TEXT("test:factor.grow"),NAME_None);
    Grow.Target=EOGConstitutionClaimTarget::Part; Grow.PartId=Appendage.PartId;
    Grow.Conditions.Add(Source(EOGConstitutionConditionKind::Factor,TEXT("test:factor")));
    D->Claims.Add(Grow);
    auto Injure=Claim(TEXT("test:injury"),NAME_None,false);
    Injure.Target=EOGConstitutionClaimTarget::Part; Injure.PartId=Appendage.PartId; Injure.Priority.Authority=1;
    FOGConstitutionCondition Injury; Injury.Kind=EOGConstitutionConditionKind::InjurySeverity;
    Injury.MinimumInjuryBps=5000; Injure.Conditions.Add(Injury); D->Claims.Add(Injure);
    auto Compound=Claim(TEXT("test:compound"),FOGTraversalCapabilityIds::Flight);
    Compound.RequiredParts={Body.PartId,End.PartId};
    Compound.Conditions.Add(Source(EOGConstitutionConditionKind::Skill,TEXT("test:skill")));
    D->Claims.Add(Compound);
    auto Tool=Claim(TEXT("test:equipment"),FOGTraversalCapabilityIds::Swim);
    Tool.Conditions.Add(Source(EOGConstitutionConditionKind::Equipment,TEXT("test:tool")));
    D->Claims.Add(Tool);
    return D;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCanonicalConstitutionClassChronologyTest,
    "OfflineGame.Foundation.Character.Constitution.RecognizedClassAndExpressionChronology",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGCanonicalConstitutionClassChronologyTest::RunTest(const FString&)
{
    auto D=Definition();
    auto Mastery=Claim(TEXT("test:class.mastery"),TEXT("Test.ClassMastery"));
    Mastery.Conditions.Add(Source(EOGConstitutionConditionKind::Class,TEXT("test:class.body")));
    D->Claims.Add(Mastery);
    auto Expression=Claim(TEXT("test:class.expression"),TEXT("Test.ClassExpression"));
    auto Required=Mastery.Conditions[0];
    Required.State=TEXT("expressible");
    Expression.Conditions.Add(Required);
    D->Claims.Add(Expression);
    FOGFoundationCharacterPhysicalProjection Body;
    Body.Context.EntityId=FOGEntityId::NewId(); Body.EntityStateJson=TEXT("{}");
    FOGEntityClassRecord Class;
    Class.OwnerEntityId=Body.Context.EntityId; Class.ClassId=Required.Id;
    Class.RecognizedWorldTick=2; Class.UpdatedWorldTick=4;
    Body.Classes.Add(Class);
    FOGCharacterConstitutionProjection Result; FString Error;
    if (!D->Evaluate(Body,Result,Error,nullptr,TOptional<int64>(1))) return false;
    TestFalse(TEXT("Future recognition does not grant anything"),Result.Capabilities.Contains(TEXT("Test.ClassMastery")));
    TestFalse(TEXT("Existing mastery does not prove a future current expression"),
        D->Evaluate(Body,Result,Error,nullptr,TOptional<int64>(3)));
    if (!D->Evaluate(Body,Result,Error,nullptr,TOptional<int64>(4))) return false;
    TestTrue(TEXT("At the exact expression tick both authored capabilities qualify"),
        Result.Capabilities.Contains(TEXT("Test.ClassMastery")) && Result.Capabilities.Contains(TEXT("Test.ClassExpression")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCanonicalConstitutionCausalTest,
    "OfflineGame.Foundation.Character.Constitution.CanonicalCausalAnatomyAndCapabilities",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGCanonicalConstitutionCausalTest::RunTest(const FString&)
{
    FConstitutionFixture F;
    if (!TestTrue(TEXT("Open canonical fixture"),F.Open())) return false;
    auto D=Definition();
    FOGFoundationCharacterRuntime Runtime(F.Store);
    FOGFoundationCharacterPhysicalProjection Physical;
    FOGCharacterConstitutionProjection P;
    auto Project=[&](){return Runtime.ProjectPhysicalState(F.Context,Physical,F.Error) && D->Evaluate(Physical,P,F.Error);};
    if (!TestTrue(TEXT("Resolve actual base body"),Project())) return false;
    TestEqual(TEXT("Initially absent appendage and dependent end are not projected"),P.PresentParts.Num(),1);
    TestFalse(TEXT("No invented climb function"),P.Capabilities.Contains(FOGTraversalCapabilityIds::Climb));
    FOGFactorInstanceRecord Factor; Factor.FactorId=Id(TEXT("test:factor"));
    Factor.ExpressionWeightBps=0;
    if (!TestTrue(TEXT("Acquire actual Factor with no expression emphasis"),Runtime.AcquireFactor(F.Context,Factor,{},1,F.Error))) return false;
    if (!TestTrue(TEXT("Recompute from owned Factor"),Project())) return false;
    TestTrue(TEXT("Ownership alone is sufficient when authored; zero emphasis is not a disabled Factor"),
        P.Capabilities.Contains(FOGTraversalCapabilityIds::Climb));
    TestFalse(TEXT("Compound capability requires the actual skill"),P.Capabilities.Contains(FOGTraversalCapabilityIds::Flight));
    FOGEntitySkillRecord Skill; Skill.SkillId=Id(TEXT("test:skill"));
    if (!TestTrue(TEXT("Learn actual skill"),Runtime.LearnSkill(F.Context,Skill,{},2,F.Error))) return false;
    if (!TestTrue(TEXT("Recompute compound function"),Project())) return false;
    TestTrue(TEXT("Actual skill and anatomy grant compound function"),P.Capabilities.Contains(FOGTraversalCapabilityIds::Flight));
    FOGEntityId Item;
    if (!Runtime.AcquireItem(F.Context,Id(TEXT("test:tool")),{}, {},3,Item,F.Error)) return false;
    const FOGEquipmentSlotValidator Compatible=[](const FOGEntityId&,const FOGContentId&,const FOGItemInstanceRecord&,FString& E){E.Reset();return true;};
    if (!Runtime.Equip(F.Context,Id(TEXT("test:slot")),Item,Compatible,F.Error)) return false;
    if (!TestTrue(TEXT("Recompute actual equipment function"),Project())) return false;
    TestTrue(TEXT("Equipped functional item supplies authored ability"),P.Capabilities.Contains(FOGTraversalCapabilityIds::Swim));
    if (!Runtime.SetInjury(F.Context,TEXT("wounded"),8000,F.Witness,4,F.Error) ||
        !Runtime.DamageEquipment(F.Context,Item,10000,F.Witness,5,F.Error)) return false;
    if (!TestTrue(TEXT("Recompute injury and lost equipment"),Project())) return false;
    TestEqual(TEXT("Higher-authority part loss also suppresses its child"),P.PresentParts.Num(),1);
    FOGCharacterConstitutionProjection Historical;
    TestFalse(TEXT("Latest injury cannot resolve the body's earlier physical affordance"),
        D->Evaluate(Physical,Historical,F.Error,nullptr,TOptional<int64>(3)));
    TestTrue(TEXT("Same-tick injury is authoritative"),
        D->Evaluate(Physical,Historical,F.Error,nullptr,TOptional<int64>(4)));
    TestFalse(TEXT("Dependent anatomy no longer supports climb"),P.Capabilities.Contains(FOGTraversalCapabilityIds::Climb));
    TestFalse(TEXT("Compound skill cannot bypass absent physical prerequisites"),P.Capabilities.Contains(FOGTraversalCapabilityIds::Flight));
    TestFalse(TEXT("Broken item cannot supply function"),P.Capabilities.Contains(FOGTraversalCapabilityIds::Swim));
    TestTrue(TEXT("Causal trace retains winning injury rule"),P.PartCauses.FindRef(Id(TEXT("test:body.appendage")))==Id(TEXT("test:injury")));
    if (!Runtime.RestoreInjury(F.Context,F.Witness,6,F.Error) ||
        !Runtime.RestoreEquipment(F.Context,Item,10000,F.Witness,7,F.Error) ||
        !Runtime.Equip(F.Context,Id(TEXT("test:slot")),Item,Compatible,F.Error)) return false;
    if (!TestTrue(TEXT("Recompute repaired state"),Project())) return false;
    TestTrue(TEXT("Restoration recovers actual capabilities"),P.Capabilities.Contains(FOGTraversalCapabilityIds::Flight) &&
        P.Capabilities.Contains(FOGTraversalCapabilityIds::Swim));
    if (!D->Evaluate(Physical,P,F.Error,nullptr,TOptional<int64>(6))) return false;
    TestFalse(TEXT("Future restoration cannot qualify an earlier physical function"),
        P.Capabilities.Contains(FOGTraversalCapabilityIds::Swim));
    if (!D->Evaluate(Physical,P,F.Error,nullptr,TOptional<int64>(7))) return false;
    TestTrue(TEXT("Exact restoration tick admits this already bound tool"),
        P.Capabilities.Contains(FOGTraversalCapabilityIds::Swim));
    FOGFoundationCharacterContext Other; Other.EntityId=F.Witness;
    if (!TestTrue(TEXT("Use the same definition for another actual NPC"),
        Runtime.ProjectPhysicalState(Other,Physical,F.Error) && D->Evaluate(Physical,P,F.Error))) return false;
    TestEqual(TEXT("No copied state from first individual"),P.PresentParts.Num(),1);
    TestFalse(TEXT("NPC without owned Factor does not inherit it"),P.Capabilities.Contains(FOGTraversalCapabilityIds::Climb));
    // Reordering authored records cannot change the evaluated body.
    const auto Before=P;
    D->Parts.Swap(0,2); D->Claims.Swap(0,1);
    if (!TestTrue(TEXT("Reordered definition evaluates"),D->Evaluate(Physical,P,F.Error))) return false;
    TestTrue(TEXT("Stable projected body and capabilities"),Before.PresentParts==P.PresentParts && Before.Capabilities==P.Capabilities);
    D->Parts[1].ParentPartId=Id(TEXT("test:body.end"));
    TestFalse(TEXT("Cyclic anatomy rejected"),D->ValidateDefinition(F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCanonicalConstitutionReadStampTest,
    "OfflineGame.Foundation.Character.Constitution.CommittedReadStampAndRestore",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGCanonicalConstitutionReadStampTest::RunTest(const FString&)
{
    FConstitutionFixture F;
    if (!F.Open()) return false;
    FOGCanonicalReadStamp Before,During,After;
    if (!TestTrue(TEXT("Read initial committed stamp"),F.Store.TryGetCanonicalReadStamp(Before))) return false;
    if (!F.Store.BeginTransaction(F.Error)) return false;
    TestFalse(TEXT("No committed read stamp inside write transaction"),F.Store.TryGetCanonicalReadStamp(During));
    TestTrue(TEXT("Action transaction has a separate read stamp"),F.Store.TryGetActiveTransactionReadStamp(During));
    TestEqual(TEXT("Root transaction depth"),During.TransactionDepth,1);
    FOGCanonicalReadStamp Nested;
    if (!F.Store.BeginTransaction(F.Error)) return false;
    TestTrue(TEXT("Nested transaction cannot reuse root projection stamp"),
        F.Store.TryGetActiveTransactionReadStamp(Nested) && During!=Nested);
    if (!F.Store.RollbackTransaction(F.Error)) return false;
    TestTrue(TEXT("Savepoint rollback cannot revive a previous action stamp"),
        F.Store.TryGetActiveTransactionReadStamp(Nested) && During!=Nested);

    if (!F.Store.UpsertEntity(F.Entity,TEXT("ruler"),1,TEXT("{\"uncommitted\":true}"),F.Error) ||
        !F.Store.RollbackTransaction(F.Error)) return false;
    TestTrue(TEXT("Conservatively invalidate after local rollback"),
        F.Store.TryGetCanonicalReadStamp(After) && Before!=After);
    Before=After;
    if (!F.Store.BackupTo(F.Root/TEXT("backup.db"),F.Error)) return false;
    if (!F.Store.RestoreFrom(F.Root/TEXT("backup.db"),F.Error)) return false;
    TestTrue(TEXT("Backup restoration invalidates even if local mutation counter is unchanged"),
        F.Store.TryGetCanonicalReadStamp(After) && Before!=After);
    Before=After; F.Store.Close();
    if (!F.Store.Open(F.Root/TEXT("world.db"),F.Error)) return false;
    TestTrue(TEXT("Reopening same store cannot reuse previous cached token"),
        F.Store.TryGetCanonicalReadStamp(After) && Before!=After);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCanonicalConstitutionTraversalFallbackTest,
    "OfflineGame.Foundation.Character.Constitution.RequiredNativeAuthorityDoesNotFallBack",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGCanonicalConstitutionTraversalFallbackTest::RunTest(const FString&)
{
    auto* Native=NewObject<UOGTraversalCapabilityComponent>();
    TestTrue(TEXT("Legacy actor retains existing authored baseline"),Native->HasCapability(FOGTraversalCapabilityIds::Climb));
    Native->RequireCanonicalConstitution();
    TestFalse(TEXT("Missing required canonical composition cannot grant defaults"),Native->HasCapability(FOGTraversalCapabilityIds::Climb));
    Native->GrantCapability(FOGTraversalCapabilityIds::Flight);
    TestFalse(TEXT("Legacy direct mutation cannot bypass required composition"),Native->HasCapability(FOGTraversalCapabilityIds::Flight));
    Native->SetTraversalMode(EOGTraversalMode::Flying);
    TestEqual(TEXT("Unauthorized physical mode cannot be projected"),Native->GetTraversalMode(),EOGTraversalMode::Ground);
    Native->UseLegacyCapabilitySource();
    TestTrue(TEXT("Explicit legacy selection restores previous authored baseline"),Native->HasCapability(FOGTraversalCapabilityIds::Climb));
    TestFalse(TEXT("Rejected grant did not mutate fallback source"),Native->HasCapability(FOGTraversalCapabilityIds::Flight));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCommittedConstitutionWithoutActorTest,
    "OfflineGame.Foundation.Character.Constitution.CommittedQueryWithoutActor",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGCommittedConstitutionWithoutActorTest::RunTest(const FString&)
{
    FConstitutionFixture F; if (!F.Open()) return false;
    auto* Library=UOGDefinitionLibrary::Get();
    if (!TestNotNull(TEXT("Published definition library"),Library)) return false;
    Library->EnsureDiscovered();
    FOGCommittedCharacterConstitution Result;
    TestTrue(TEXT("No invented constitution for an individual with no authored profile"),
        FOGCharacterConstitutionQuery::ResolveCommitted(F.Store,F.Context,nullptr,Result,F.Error));
    TestFalse(TEXT("Absence is not a fabricated body"),Result.bHasConstitution);
    const FString Suffix=FGuid::NewGuid().ToString(EGuidFormats::Digits);
    auto* Package=CreatePackage(*(TEXT("/Game/NoWorldQualification/Constitution_")+Suffix));
    auto* Body=NewObject<UOGCharacterConstitutionDefinition>(Package,TEXT("Body"),RF_Public|RF_Standalone);
    Body->DefinitionId=FOGContentId(TEXT("test:constitution.body.")+Suffix);
    Body->BodyPlanId=FOGContentId(TEXT("test:constitution.plan.")+Suffix);
    Body->OriginalSourceReference=TEXT("isolated headless constitution regression");
    FOGConstitutionPart Part; Part.PartId=Id(TEXT("test:headless.part"));
    Part.ProvidedCapabilities.Add(TEXT("Test.HeadlessFunction")); Body->Parts.Add(Part);
    auto Disable=Claim(TEXT("test:headless.injury"),TEXT("Test.HeadlessFunction"),false);
    FOGConstitutionCondition Injury; Injury.Kind=EOGConstitutionConditionKind::InjurySeverity;
    Injury.MinimumInjuryBps=5000; Disable.Conditions.Add(Injury); Body->Claims.Add(Disable);
    auto TechniqueBodyClaim=Claim(TEXT("test:headless.technique"),TEXT("Test.ObservedTechniqueFunction"),true);
    FOGConstitutionCondition NeedTechnique; NeedTechnique.Kind=EOGConstitutionConditionKind::Skill;
    NeedTechnique.Id=Id(TEXT("test:headless.technique")); NeedTechnique.State=TEXT("learned");
    TechniqueBodyClaim.Conditions.Add(NeedTechnique); Body->Claims.Add(TechniqueBodyClaim);
    auto* Profile=NewObject<UOGSystemBindingDefinition>(Package,TEXT("Profile"),RF_Public|RF_Standalone);
    Profile->DefinitionId=FOGContentId(TEXT("test:constitution.profile.")+Suffix);
    FOGSystemBindingEntry Binding; Binding.Slot=TEXT("body"); Binding.Definition.System=TEXT("constitution");
    Binding.Definition.Id=Body->DefinitionId; Binding.ReceiverClass=UOGCharacterConstitutionReceiver::StaticClass();
    Profile->Bindings.Add(Binding);
    auto* Bundle=NewObject<UOGDefinitionBundle>(Package,TEXT("Bundle"),RF_Public|RF_Standalone);
    Bundle->BundleId=FOGContentId(TEXT("test:constitution.bundle.")+Suffix);
    FOGDefinitionAssetEntry B; B.System=TEXT("constitution"); B.Id=Body->DefinitionId; B.Asset=Body;
    FOGDefinitionAssetEntry P; P.System=TEXT("binding"); P.Id=Profile->DefinitionId; P.Asset=Profile;
    Bundle->Assets={B,P};
    if (!TestTrue(TEXT("Publish shared body and binding"),Library->InstallBundle(Bundle,F.Error))) return false;
    bool bPublished=true;
    ON_SCOPE_EXIT { if (bPublished) { FString Cleanup; Library->RemoveBundle(Bundle->BundleId,Cleanup); } };
    FString State=FString::Printf(TEXT("{\"system_binding_id\":\"%s\"}"),*Profile->DefinitionId.ToString());
    if (!F.Store.UpsertEntity(F.Entity,TEXT("ruler"),1,State,F.Error)) return false;
    if (!TestTrue(TEXT("Actual canonical body resolves with no Actor"),FOGCharacterConstitutionQuery::ResolveCommitted(
        F.Store,F.Context,nullptr,Result,F.Error))) return false;
    TestTrue(TEXT("Exact definition and committed capability retained"),Result.bHasConstitution &&
        Result.DefinitionId==Body->DefinitionId && Result.Projection.Capabilities.Contains(TEXT("Test.HeadlessFunction")));
    TestEqual(TEXT("Both exact published consumers are owned"),Result.Consumers.Num(),2);
    Result=FOGCommittedCharacterConstitution();
    FOGEntitySkillRecord Technique; Technique.OwnerEntityId=F.Entity;
    Technique.SkillId=NeedTechnique.Id; Technique.LearnedWorldTick=1;
    FOGSkillProvenanceRecord Lesson; Lesson.OwnerEntityId=F.Entity; Lesson.SkillId=Technique.SkillId;
    Lesson.SourceKind=TEXT("authored_lesson"); Lesson.SourceContentOrEntityId=TEXT("test:lesson.headless_body");
    Lesson.SourceWorldTick=1;
    FOGCharacterProgressionService Progression(F.Store);
    if (!Progression.LearnSkill(Technique,{Lesson},F.Error)) return false;
    Technique.CurrentState=TEXT("sealed"); Lesson.SourceContentOrEntityId=TEXT("test:lesson.headless_seal");
    Lesson.SourceWorldTick=2;
    if (!Progression.LearnSkill(Technique,{Lesson},F.Error)) return false;
    Technique.CurrentState=TEXT("learned"); Lesson.SourceContentOrEntityId=TEXT("test:lesson.headless_restore");
    Lesson.SourceWorldTick=3;
    if (!Progression.LearnSkill(Technique,{Lesson},F.Error)) return false;
    TestFalse(TEXT("Current restored technique cannot fulfil a physical condition at its earlier sealed tick"),
        FOGCharacterConstitutionQuery::ResolveCommitted(F.Store,F.Context,nullptr,Result,F.Error,2));
    if (!TestTrue(TEXT("Exact current technique observation restores the physical capability"),
        FOGCharacterConstitutionQuery::ResolveCommitted(F.Store,F.Context,nullptr,Result,F.Error,3))) return false;
    TestTrue(TEXT("Authored physical technique condition uses the exact restored state"),
        Result.Projection.Capabilities.Contains(TEXT("Test.ObservedTechniqueFunction")));
    Result=FOGCommittedCharacterConstitution();
    if (!F.Store.BeginTransaction(F.Error)) return false;
    const FString InjuredState=FString::Printf(TEXT("{\"system_binding_id\":\"%s\",\"injury_severity_bps\":8000}"),
        *Profile->DefinitionId.ToString());
    if (!F.Store.UpsertEntity(F.Entity,TEXT("ruler"),2,InjuredState,F.Error)) return false;
    TestFalse(TEXT("Ordinary callers cannot read action-local physical changes"),
        FOGCharacterConstitutionQuery::ResolveCommitted(F.Store,F.Context,nullptr,Result,F.Error));
    if (!TestTrue(TEXT("Trusted action can resolve its actual transaction-local injury"),
        FOGCharacterConstitutionQuery::ResolveInActionTransaction(F.Store,F.Context,nullptr,Result,F.Error))) return false;
    TestFalse(TEXT("The same action cannot use its now-disabled capability"),
        Result.Projection.Capabilities.Contains(TEXT("Test.HeadlessFunction")));
    Result=FOGCommittedCharacterConstitution();
    if (!F.Store.RollbackTransaction(F.Error)) return false;
    TestFalse(TEXT("Action-only query is not available after the transaction ends"),
        FOGCharacterConstitutionQuery::ResolveInActionTransaction(F.Store,F.Context,nullptr,Result,F.Error));
    if (!TestTrue(TEXT("Rollback restores the committed physical capability"),
        FOGCharacterConstitutionQuery::ResolveCommitted(F.Store,F.Context,nullptr,Result,F.Error))) return false;
    TestTrue(TEXT("Rejected action does not publish an injury"),
        Result.Projection.Capabilities.Contains(TEXT("Test.HeadlessFunction")));
    Result=FOGCommittedCharacterConstitution();
    FOGFoundationCharacterRuntime Runtime(F.Store);
    if (!Runtime.SetInjury(F.Context,TEXT("wounded"),8000,F.Witness,4,F.Error)) return false;
    if (!TestTrue(TEXT("Recompute committed physical state without Actor"),FOGCharacterConstitutionQuery::ResolveCommitted(
        F.Store,F.Context,nullptr,Result,F.Error))) return false;
    TestFalse(TEXT("Injury affects shared capability regardless of actor streaming"),
        Result.Projection.Capabilities.Contains(TEXT("Test.HeadlessFunction")));
    Result=FOGCommittedCharacterConstitution();
    if (!TestTrue(TEXT("Withdraw shared test definitions"),Library->RemoveBundle(Bundle->BundleId,F.Error))) return false;
    bPublished=false;
    TestFalse(TEXT("Declared but withdrawn body must not silently become absent"),
        FOGCharacterConstitutionQuery::ResolveCommitted(F.Store,F.Context,nullptr,Result,F.Error));
    TestTrue(TEXT("Failed query publishes no projection or consumers"),!Result.bHasConstitution && Result.Consumers.IsEmpty());
    return true;
}
#endif
