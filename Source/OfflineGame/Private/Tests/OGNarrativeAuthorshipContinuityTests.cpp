#include "Intelligence/OGNarrativeAuthorshipService.h"
#include "Intelligence/OGIntelligenceService.h"
#include "World/OGStrategicRuleExecution.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Persistence/OGSQLiteWorldStore.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
using FValues=TArray<TSharedPtr<FJsonValue>>;
FValues Ref(const FOGEntityId& Id) { return {MakeShared<FJsonValueString>(Id.ToString())}; }
FObject Object() { return MakeShared<FJsonObject>(); }
FObject Proposal(const FOGEntityId& Subject,const FOGEntityId& Evidence,const TCHAR* Key)
{
    auto Claim=Object(); Claim->SetStringField(TEXT("key"),Key); Claim->SetStringField(TEXT("rule_id"),TEXT("fixture"));
    Claim->SetStringField(TEXT("subject_id"),Subject.ToString()); Claim->SetStringField(TEXT("predicate"),TEXT("test.interpretation"));
    Claim->SetStringField(TEXT("value"),Key); Claim->SetStringField(TEXT("status"),TEXT("hypothesis"));
    Claim->SetArrayField(TEXT("evidence_event_ids"),Ref(Evidence));
    auto Authorship=Object(); Authorship->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-authorship.v1"));
    Authorship->SetArrayField(TEXT("claims"),FValues{MakeShared<FJsonValueObject>(Claim)});
    Authorship->SetArrayField(TEXT("documents"),FValues{}); Authorship->SetArrayField(TEXT("mysteries"),FValues{});
    auto Result=Object(); Result->SetObjectField(TEXT("authorship"),Authorship); return Result;
}
struct FFixture
{
    FString Directory=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("Automation/Authorship"),FGuid::NewGuid().ToString());
    FOGSQLiteWorldStore Store;
    ~FFixture() { Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true); }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGAuthorshipCrossThreadEvidenceTest,
    "OfflineGame.Intelligence.Authorship.ExactCrossThreadEvidence",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGAuthorshipCrossThreadEvidenceTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    IFileManager::Get().MakeDirectory(*F.Directory,true);
    if (!TestTrue(TEXT("open SQLite"),F.Store.Open(FPaths::Combine(F.Directory,TEXT("world.db")),Error))) return false;
    const auto Actor=FOGEntityId::NewId(),Subject=FOGEntityId::NewId();
    auto Cause=[&](int64 Tick)
    {
        FOGWorldEvent E; E.EventId=FOGEntityId::NewId(); E.EventType=TEXT("test.authorship.cause");
        E.PrimaryEntity=Actor; E.WorldTick=Tick; E.PayloadJson=TEXT("{}"); E.RelatedEntities={Subject};
        return E;
    };
    const auto A=Cause(1),B=Cause(2);
    if (!F.Store.UpsertEntity(Actor,TEXT("ruler"),0,TEXT("{}"),Error) ||
        !F.Store.UpsertEntity(Subject,TEXT("npc"),0,TEXT("{}"),Error) ||
        !F.Store.AppendWorldEvent(A,Error) || !F.Store.AppendWorldEvent(B,Error)) return false;
    FOGIntelligencePreparedJob P; P.Definition.Reset(NewObject<UOGIntelligenceDefinition>());
    P.PerspectiveId=Actor; P.SourceEventId=A.EventId; P.JobId=FOGEntityId::NewId(); P.ThreadId=FOGEntityId::NewId();
    auto& D=*P.Definition; D.Perspective=EOGIntelligencePerspective::WorldAuthor; D.AuthorshipScope=TEXT("fixture");
    FOGIntelligenceAuthorshipRule R; R.RuleId=TEXT("fixture"); R.ClaimPredicates={TEXT("test.interpretation")};
    R.SubjectKinds={TEXT("npc")}; R.bAllowHypotheses=true; R.AdmissionJson=TEXT("{\"constant\":true}");
    D.AuthorshipRules.Add(R);
    FOGStrategicRuleContext C; C.WorldTick=1; C.ActorId=Actor; C.Facts=Object();
    auto Snapshot=Object(),Person=Object(); Person->SetStringField(TEXT("id"),Subject.ToString()); Person->SetStringField(TEXT("kind"),TEXT("npc"));
    Snapshot->SetArrayField(TEXT("participants"),FValues{MakeShared<FJsonValueObject>(Person)});
    Snapshot->SetArrayField(TEXT("knowledge"),FValues{}); C.Facts->SetObjectField(TEXT("perspective"),Snapshot);
    C.Facts->SetStringField(TEXT("source_event_id"),A.EventId.ToString());
    FOGNarrativeAuthorshipService Service(F.Store);
    TMap<FString,FOGEntityId> NoNodes;
    if (!F.Store.BeginTransaction(Error)) return false;
    if (!TestTrue(TEXT("author first thread"),Service.Apply(P,Proposal(Subject,A.EventId,TEXT("earlier")),C,NoNodes,Error)))
    { F.Store.RollbackTransaction(Error); return false; }
    if (!F.Store.CommitTransaction(Error)) return false;
    P.ThreadId=FOGEntityId::NewId(); P.JobId=FOGEntityId::NewId(); P.SourceEventId=B.EventId; C.WorldTick=2;
    C.Facts->SetStringField(TEXT("source_event_id"),B.EventId.ToString());
    FObject Memory;
    if (!TestTrue(TEXT("project earlier immutable thread"),Service.Project(D,Actor,P.ThreadId,C,Memory,Error))) return false;
    const auto& Claims=Memory->GetArrayField(TEXT("claims"));
    if (!TestEqual(TEXT("one earlier claim"),Claims.Num(),1)) return false;
    FGuid G;
    if (!FGuid::Parse(Claims[0]->AsObject()->GetStringField(TEXT("receipt_id")),G)) return false;
    const FOGEntityId EarlierReceipt(G);
    Snapshot->SetObjectField(TEXT("authorship_memory"),Memory);
    // Not the second job's own cause, and no knowledge or previous job was supplied.
    if (!F.Store.BeginTransaction(Error)) return false;
    const bool Accepted=Service.Apply(P,Proposal(Subject,EarlierReceipt,TEXT("later")),C,NoNodes,Error);
    TestTrue(TEXT("author can cite earlier thread's actual receipt"),Accepted);
    if (!Accepted) { F.Store.RollbackTransaction(Error); return false; }
    if (!F.Store.CommitTransaction(Error)) return false;
    P.ThreadId=FOGEntityId::NewId(); P.JobId=FOGEntityId::NewId();
    D.Perspective=EOGIntelligencePerspective::Individual;
    if (!F.Store.BeginTransaction(Error)) return false;
    TestFalse(TEXT("individual cannot borrow author's concealed receipt"),Service.Apply(P,Proposal(Subject,EarlierReceipt,TEXT("private")),C,NoNodes,Error));
    if (!F.Store.RollbackTransaction(Error)) return false;
    D.Perspective=EOGIntelligencePerspective::WorldAuthor;
    Error.Reset();
    if (!F.Store.BeginTransaction(Error)) return false;
    TestFalse(TEXT("unknown evidence not accepted"),Service.Apply(P,Proposal(Subject,FOGEntityId::NewId(),TEXT("invented")),C,NoNodes,Error));
    if (!F.Store.RollbackTransaction(Error)) return false;
    return !HasAnyErrors();
}
#endif
