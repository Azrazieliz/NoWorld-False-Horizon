#include "Intelligence/OGIntelligenceOutcomeFeedback.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Persistence/OGSQLiteWorldStore.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
FString Json(const TSharedPtr<FJsonObject>& O)
{
    FString Text; FJsonSerializer::Serialize(O.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text;
}
FOGEntityId Stable(const FString& Text)
{
    FGuid G; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,G); return FOGEntityId(G);
}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGIntelligenceOutcomeFeedbackTest,
    "OfflineGame.Intelligence.Feedback.CanonicalEffectLineage",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGIntelligenceOutcomeFeedbackTest::RunTest(const FString&)
{
    FString Error;
    const FString Dir=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("Automation/IntelligenceOutcome"),FGuid::NewGuid().ToString());
    IFileManager::Get().MakeDirectory(*Dir,true);
    FOGSQLiteWorldStore Store;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Dir,false,true); };
    if (!TestTrue(TEXT("open fixture"),Store.Open(FPaths::Combine(Dir,TEXT("world.db")),Error))) return false;
    const auto Owner=FOGEntityId::NewId(),Foreign=FOGEntityId::NewId(),Job=FOGEntityId::NewId(),
        Thread=FOGEntityId::NewId(),Created=FOGEntityId::NewId();
    if (!Store.UpsertEntity(Owner,TEXT("npc"),0,TEXT("{}"),Error) ||
        !Store.UpsertEntity(Foreign,TEXT("npc"),0,TEXT("{}"),Error) ||
        !Store.UpsertEntity(Job,TEXT("intelligence_job"),0,TEXT("{}"),Error) ||
        !Store.UpsertEntity(Thread,TEXT("intelligence_thread"),0,TEXT("{}"),Error) ||
        !Store.UpsertEntity(Created,TEXT("world_construction_work"),0,TEXT("{}"),Error)) return false;
    const auto AddNode=[&](const FOGEntityId& Node,int32 Count)
    {
        auto O=MakeShared<FJsonObject>();
        O->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-plan-node.v1"));
        O->SetStringField(TEXT("job_id"),Job.ToString()); O->SetStringField(TEXT("thread_id"),Thread.ToString());
        O->SetStringField(TEXT("actor_id"),Owner.ToString()); O->SetStringField(TEXT("operator_id"),TEXT("test:construct"));
        O->SetBoolField(TEXT("effects_applied"),true);
        if (Count>=0)
        {
            O->SetStringField(TEXT("effect_count_exact"),LexToString(Count));
            TArray<TSharedPtr<FJsonValue>> Kinds;
            for (int32 I=0;I<Count;++I) Kinds.Add(MakeShared<FJsonValueString>(TEXT("world_construction")));
            O->SetArrayField(TEXT("effect_kinds"),Kinds);
        }
        FOGWorldEvent E; E.EventId=Node; E.EventType=TEXT("world.strategic_resolved");
        E.PrimaryEntity=Owner; E.RelatedEntities={Job,Thread}; E.WorldTick=2; E.PayloadJson=Json(O);
        return Store.AppendWorldEvent(E,Error);
    };
    const auto Node=FOGEntityId::NewId(),Legacy=FOGEntityId::NewId(),Missing=FOGEntityId::NewId();
    if (!AddNode(Node,1) || !AddNode(Legacy,-1) || !AddNode(Missing,1)) return false;
    const auto Effect=Stable(Node.ToString()+TEXT(":effect:0")),Request=Stable(Effect.ToString()+TEXT(":request"));
    auto O=MakeShared<FJsonObject>(); O->SetStringField(TEXT("cause_event_id"),Node.ToString());
    O->SetStringField(TEXT("effect_index_exact"),TEXT("0")); O->SetStringField(TEXT("effect_kind"),TEXT("world_construction"));
    O->SetStringField(TEXT("request_id"),Request.ToString()); O->SetStringField(TEXT("execution_state"),TEXT("planning"));
    O->SetStringField(TEXT("authored_payload"),TEXT("{\"concealed\":true}"));
    O->SetArrayField(TEXT("created_entity_ids"),{MakeShared<FJsonValueString>(Created.ToString())});
    FOGWorldEvent Receipt; Receipt.EventId=Effect; Receipt.EventType=TEXT("world.strategic_effect_resolved");
    Receipt.PrimaryEntity=Owner; Receipt.RelatedEntities={Node,Owner,Created}; Receipt.WorldTick=2; Receipt.PayloadJson=Json(O);
    if (!Store.AppendWorldEvent(Receipt,Error)) return false;
    auto CauseBody=MakeShared<FJsonObject>(); CauseBody->SetStringField(TEXT("request_id"),Request.ToString());
    FOGWorldEvent Cause; Cause.EventId=FOGEntityId::NewId(); Cause.EventType=TEXT("world.construction_completed");
    Cause.PrimaryEntity=Owner; Cause.RelatedEntities={Created}; Cause.WorldTick=3; Cause.PayloadJson=Json(CauseBody);
    if (!Store.AppendWorldEvent(Cause,Error)) return false;
    TSharedPtr<FJsonObject> View; int32 Budget=8;
    const auto Project=[&](const FOGEntityId& Which,const FOGEntityId& Who,bool bAuthor,int64 Tick,const FOGWorldEvent* Current)
    {
        Error.Reset();
        return FOGIntelligenceOutcomeFeedback::ProjectNode(Store,Which,Job,Thread,Who,Tick,bAuthor,Budget,Current,View,Error);
    };
    if (!TestTrue(TEXT("read committed effect"),Project(Node,Owner,false,3,&Cause))) return false;
    const auto& Effects=View->GetArrayField(TEXT("effects"));
    if (!TestEqual(TEXT("one actual effect"),Effects.Num(),1)) return false;
    const auto Row=Effects[0]->AsObject();
    TestTrue(TEXT("accepted from actual receipt"),Row->GetBoolField(TEXT("operation_accepted")));
    TestEqual(TEXT("initial stage remains planning"),Row->GetStringField(TEXT("execution_state_at_receipt")),FString(TEXT("planning")));
    TestFalse(TEXT("individual gets no hidden authored payload"),Row->HasField(TEXT("authored_payload")));
    TestFalse(TEXT("individual gets no undisclosed created identities"),Row->HasField(TEXT("created_entity_ids")));
    TestTrue(TEXT("explicit linked later event"),Row->HasField(TEXT("explicit_current_cause_link")));
    FOGWorldEvent Forged=Cause; Forged.PrimaryEntity=Foreign; Budget=8;
    TestFalse(TEXT("fabricated source receipt rejected"),Project(Node,Owner,true,3,&Forged));
    Cause.EventId=FOGEntityId::NewId(); Cause.PrimaryEntity=Foreign;
    if (!Store.AppendWorldEvent(Cause,Error)) return false;
    Budget=8;
    if (!Project(Node,Owner,false,3,&Cause)) return false;
    TestFalse(TEXT("foreign cause is not individual evidence"),View->GetArrayField(TEXT("effects"))[0]->AsObject()->HasField(TEXT("explicit_current_cause_link")));
    Budget=8;
    if (!Project(Node,Owner,true,3,&Cause)) return false;
    TestEqual(TEXT("author sees exact created identity"),
        View->GetArrayField(TEXT("effects"))[0]->AsObject()->GetArrayField(TEXT("created_entity_ids"))[0]->AsString(),Created.ToString());
    Budget=0;
    if (!Project(Node,Owner,false,3,nullptr)) return false;
    TestFalse(TEXT("budget is explicit"),View->GetBoolField(TEXT("effect_coverage_complete")));
    Budget=8;
    if (!Project(Legacy,Owner,false,3,nullptr)) return false;
    TestFalse(TEXT("legacy acceptance is not complete effect proof"),View->GetBoolField(TEXT("effect_coverage_complete")));
    TestFalse(TEXT("missing actual effect cannot settle"),Project(Missing,Owner,false,3,nullptr));
    TestFalse(TEXT("foreign node owner rejected"),Project(Node,Foreign,false,3,nullptr));
    TestFalse(TEXT("future receipt rejected"),Project(Node,Owner,false,1,nullptr));
    return !HasAnyErrors();
}
#endif
