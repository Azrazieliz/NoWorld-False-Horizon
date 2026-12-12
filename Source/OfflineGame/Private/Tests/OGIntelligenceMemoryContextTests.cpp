#include "Intelligence/OGIntelligenceMemoryContext.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Persistence/OGSQLiteWorldStore.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGIntelligencePrivateSemanticMemoryTest,
    "OfflineGame.Intelligence.Memory.PrivateAccessibleEvidence",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGIntelligencePrivateSemanticMemoryTest::RunTest(const FString&)
{
    FString Error;
    const FString Dir=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("Automation/IntelligenceMemory"),FGuid::NewGuid().ToString());
    IFileManager::Get().MakeDirectory(*Dir,true);
    FOGSQLiteWorldStore Store;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Dir,false,true); };
    if (!TestTrue(TEXT("open fixture"),Store.Open(FPaths::Combine(Dir,TEXT("world.db")),Error))) return false;
    const auto Owner=FOGEntityId::NewId(),Other=FOGEntityId::NewId();
    if (!Store.UpsertEntity(Owner,TEXT("npc"),0,TEXT("{}"),Error) || !Store.UpsertEntity(Other,TEXT("npc"),0,TEXT("{}"),Error)) return false;
    FOGWorldEvent Cause; Cause.EventId=FOGEntityId::NewId(); Cause.EventType=TEXT("test.memory.observed"); Cause.PrimaryEntity=Owner;
    Cause.WorldTick=1; Cause.PayloadJson=TEXT("{}");
    if (!Store.AppendWorldEvent(Cause,Error)) return false;
    const auto Add=[&](const FOGEntityId& Who,const TCHAR* Access,int64 Tick,FOGSemanticMemoryRecord& Row)
    {
        Row.MemoryId=FOGEntityId::NewId(); Row.OwnerEntityId=Who; Row.SubjectEntityId=Other;
        Row.SourceEventId=Cause.EventId; Row.MemoryTypeId=FOGContentId(TEXT("test:memory")); Row.SalienceBps=5000;
        Row.StateJson=FString::Printf(TEXT("{\"access_state\":\"%s\",\"updated_tick\":\"%lld\",\"semantic_value\":{\"fixture\":true}}"),Access,static_cast<long long>(Tick));
        return Store.UpsertSemanticMemory(Row,Tick,Error);
    };
    FOGSemanticMemoryRecord Visible,Sealed,Foreign,Future,Destroyed,Revised;
    if (!Add(Owner,TEXT("accessible"),1,Visible) || !Add(Owner,TEXT("sealed"),1,Sealed) ||
        !Add(Other,TEXT("accessible"),1,Foreign) || !Add(Owner,TEXT("accessible"),9,Future) ||
        !Add(Owner,TEXT("destroyed"),1,Destroyed) || !Add(Owner,TEXT("revised"),1,Revised)) return false;
    TSharedPtr<FJsonObject> View;
    if (!TestTrue(TEXT("private projection"),FOGIntelligenceMemoryContext::Project(Store,Owner,2,10,65536,View,Error))) return false;
    const auto& Entries=View->GetArrayField(TEXT("entries"));
    if (!TestEqual(TEXT("only accessible own memory"),Entries.Num(),1)) return false;
    TestEqual(TEXT("exact memory"),Entries[0]->AsObject()->GetStringField(TEXT("memory_id")),Visible.MemoryId.ToString());
    TSharedPtr<FJsonObject> Entry;
    TestTrue(TEXT("foreign lookup does not disclose"),FOGIntelligenceMemoryContext::ReadEntry(Store,Owner,Foreign.MemoryId,2,Entry,Error));
    TestFalse(TEXT("foreign payload absent"),Entry.IsValid());
    TestTrue(TEXT("bounded output"),FOGIntelligenceMemoryContext::Project(Store,Owner,2,10,1,View,Error));
    TestFalse(TEXT("truncation explicit"),View->GetBoolField(TEXT("complete")));
    Visible.StateJson=TEXT("{\"access_state\":\"sealed\",\"updated_tick\":\"2\",\"semantic_value\":{\"fixture\":true}}");
    if (!Store.UpsertSemanticMemory(Visible,2,Error)) return false;
    TestTrue(TEXT("revalidation succeeds without disclosure"),FOGIntelligenceMemoryContext::ReadEntry(Store,Owner,Visible.MemoryId,2,Entry,Error));
    TestFalse(TEXT("sealed input cannot be selected at settlement"),Entry.IsValid());
    return !HasAnyErrors();
}
#endif
