#include "Runtime/OGWorldStrategicRuntime.h"
#include "Progression/OGCharacterAdvancementService.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "Gacha/OGRulerGachaAccessService.h"
#include "Misc/SecureHash.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "World/OGCivilizationLogisticsService.h"
#include "World/OGDispatchService.h"
#include "World/OGDomainCoreService.h"
#include "World/OGFactionWarService.h"
#include "World/OGProjectService.h"
#include "World/OGRealityGraphService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGWorldDirectorService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGIndividualAutonomyService.h"
#include "World/OGWorldExplorationService.h"
#include "Narrative/OGNarrativeService.h"
#include "Objects/OGObjectActionService.h"

namespace
{
bool Parse(const FString& Text,TSharedPtr<FJsonObject>& Object,FString& Error)
{
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) || !Object)
    { Error=TEXT("Strategic execution state is not a canonical object."); return false; }
    return true;
}
FString Json(const TSharedPtr<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Exact(const TSharedPtr<FJsonObject>& O,const TCHAR* K,int64& V)
{ FString S; return O && O->TryGetStringField(K,S) && LexTryParseString(V,*S) && S==LexToString(V); }
FOGEntityId Id(const TSharedPtr<FJsonObject>& O,const TCHAR* K)
{ FString S; FGuid G; return O && O->TryGetStringField(K,S) && FGuid::Parse(S,G)?FOGEntityId(G):FOGEntityId(); }
FOGEntityId Stable(const FString& Text)
{
    const FString Hash=FMD5::HashAnsiString(*Text); FGuid G; FGuid::ParseExact(Hash,EGuidFormats::Digits,G); return FOGEntityId(G);
}
bool Entity(IOGWorldStore& Store,const FOGEntityId& Id,FName Kind,TSharedPtr<FJsonObject>& O,FString& Error)
{
    bool Found=false; FName Actual; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Id,Found,Actual,State,Revision,Error)) return false;
    if (!Found || Actual!=Kind) { Error=TEXT("Strategic lifecycle discovery lost its canonical entity."); return false; }
    return Parse(State,O,Error);
}
int32 ScopeNumber(const TSharedPtr<FJsonObject>& O,const TCHAR* K)
{
    double Value=0; int64 ExactValue=0;
    if (Exact(O,K,ExactValue) && ExactValue>=0 && ExactValue<=10000) return static_cast<int32>(ExactValue);
    if (O && O->TryGetNumberField(K,Value) && Value>=0 && Value<=10000 && FMath::FloorToDouble(Value)==Value) return static_cast<int32>(Value);
    return 0;
}
bool Pending(const FOGWorldDirectorScheduleRecord& S) { return S.Status==TEXT("scheduled") || S.Status==TEXT("active"); }
bool SequencedKind(const FString& Kind)
{
    return Kind==TEXT("military_operation") || Kind==TEXT("logistics_shipment") || Kind==TEXT("provider_supply") ||
        Kind==TEXT("individual_autonomy") || Kind==TEXT("individual_transition") ||
        Kind==TEXT("knowledge_runtime") || Kind==TEXT("knowledge_belief") ||
        Kind==TEXT("knowledge_transmission") || Kind==TEXT("narrative_project") ||
        Kind==TEXT("exploration_operation") || Kind==TEXT("ecology_recovery") || Kind==TEXT("object_work");
}
bool LifecycleDeadline(IOGWorldStore& Store,const FString& Kind,const FOGEntityId& Subject,
    int64& Due,int64& Sequence,FString& Error)
{
    TSharedPtr<FJsonObject> State; Due=-1; Sequence=0;
    if (Kind==TEXT("narrative_project") || Kind==TEXT("object_work"))
    {
        bool Found=false; FOGProjectRecord Project; TSharedPtr<FJsonObject> Root;
        if (!Store.TryReadProject(Subject,Found,Project,Error) || !Found || !Parse(Project.PayloadJson,Root,Error)) return false;
        const TSharedPtr<FJsonObject>* Execution=nullptr;
        if (!Root->TryGetObjectField(Kind==TEXT("object_work")?TEXT("object_action_execution"):TEXT("narrative_execution"),Execution)) return false;
        State=*Execution;
        if (!Exact(State,TEXT("next_due_world_tick_exact"),Due) || !Exact(State,TEXT("attempt_ordinal_exact"),Sequence)) return false;
    }
    else
    {
        if (!Entity(Store,Subject,FName(*Kind),State,Error) || !Exact(State,TEXT("next_due_tick"),Due)) return false;
        if (State->HasField(TEXT("sequence")) && !Exact(State,TEXT("sequence"),Sequence)) return false;
    }
    return true;
}
}

FOGWorldStrategicRuntime::~FOGWorldStrategicRuntime()
{ if (bAttached) { Clock.OnStrategicBoundary=nullptr; Clock.OnStrategicConsequenceAssessment=nullptr; } }

bool FOGWorldStrategicRuntime::Attach(FString& Error)
{
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->EnsureDiscovered();
    Clock.RegisterResolver(ResolverKey(),[this](IOGWorldStore& S,const FOGWorldDirectorScheduleRecord& Schedule,int64 Tick,bool Offline,FString& Outcome,FString& E)
        { return Resolve(S,Schedule,Tick,Offline,Outcome,E); });
    Clock.OnStrategicBoundary=[this](int64 Tick,bool Offline,FString& E)
        { FOGStrategicDefinitionScope Scope(Store,Host,Offline); return Synchronize(Tick,Offline,E); };
    Clock.OnStrategicConsequenceAssessment=[this](const FOGWorldDirectorScheduleRecord& Schedule,int64 Tick,
        FOGCanonicalDueActionRegistration& A,TSharedPtr<FJsonObject>& Provenance,FString& E)
    {
        if (A.ResolverKey!=ResolverKey()) return true;
        FString Kind; Provenance->TryGetStringField(TEXT("action_kind"),Kind);
        TSharedPtr<FJsonObject> Actual;
        if (SequencedKind(Kind))
        {
            int64 CurrentDue=-1;
            int64 CurrentSequence=0,IssuedSequence=0;
            if (!LifecycleDeadline(Store,Kind,Id(Provenance,TEXT("subject_id")),CurrentDue,CurrentSequence,E)) return false;
            const bool HasSequence=Exact(Provenance,TEXT("operation_sequence"),IssuedSequence);
            if (CurrentDue!=Schedule.ScheduledStartWorldTick || (HasSequence && CurrentSequence!=IssuedSequence))
            {
                A.RequestedLossBps=A.MaximumLossBps=0; A.bProtectedCollapse=A.bCausallyLocked=false;
                Provenance->SetArrayField(TEXT("consequence_scopes"),{});
                return true;
            }
        }
        FOGStrategicDefinitionScope Scope(Store,Host,true);
        const auto Subject=Id(Provenance,TEXT("subject_id"));
        if (Kind==TEXT("military_operation"))
        { if (!FOGFactionWarService(Store).DescribeMilitaryConsequences(Subject,Tick,true,Actual,E)) return false; }
        else if (Kind==TEXT("logistics_shipment"))
        { if (!FOGCivilizationLogisticsService(Store).DescribeShipmentConsequences(Subject,Tick,true,Actual,E)) return false; }
        else if (Kind==TEXT("provider_supply"))
        { if (!FOGObjectActionService(Store).ObserveStandingSupply(Subject,Schedule,Tick,true,Actual,E)) return false; }
        else if (Kind==TEXT("dispatch"))
        { if (!FOGDispatchService(Store).DescribeMissionConsequences(Subject,Tick,Actual,E)) return false; }
        else if (Kind==TEXT("individual_autonomy"))
        { if (!FOGIndividualAutonomyService(Store).DescribeConsequences(Subject,Tick,true,Actual,E,Host)) return false; }
        else if (Kind==TEXT("exploration_operation"))
        { if (!FOGWorldExplorationService(Store).DescribeConsequences(Subject,Tick,true,Actual,E,Host)) return false; }
        else if (Kind==TEXT("individual_transition"))
        { if (!FOGCharacterWorldStateService(Store).DescribeIndividualTransition(Subject,Tick,Actual,E,Host)) return false; }
        else if (Kind==TEXT("living_world_receipt"))
        { if (!FOGCharacterWorldStateService(Store).DescribeCanonicalEvent(Subject,Tick,Actual,E,Host)) return false; }
        else if (Kind==TEXT("character_advancement_receipt"))
        { if (!FOGCharacterAdvancementService(Store,Host,KitBoundary).DescribeCanonicalEvent(Subject,Tick,Actual,E)) return false; }
        else if (Kind==TEXT("narrative_project"))
        { if (!FOGNarrativeService(Store).DescribeLifecycleConsequences(Subject,Tick,Actual,E)) return false; }
        else if (Kind==TEXT("object_work"))
        { if (!FOGObjectActionService(Store).DescribeWorkConsequences(Subject,Tick,Actual,E)) return false; }
        else if (Kind==TEXT("director_event"))
        {
            if (!FOGWorldDirectorService(Store).DescribeStrategicEventConsequences(Subject,Tick,Actual,E)) return false;
        }
        else return true;
        const auto& Rows=Actual->GetArrayField(TEXT("consequence_scopes"));
        Provenance->SetArrayField(TEXT("consequence_scopes"),Rows);
        Provenance->SetObjectField(TEXT("due_consequence_assessment"),Actual);
        A.RequestedLossBps=A.MaximumLossBps=0; A.bProtectedCollapse=A.bCausallyLocked=false;
        for (const auto& Row:Rows) if (const auto Object=Row->AsObject(); Object && Id(Object,TEXT("scope_id"))==A.ScopeId)
        {
            A.RequestedLossBps=ScopeNumber(Object,TEXT("requested_loss_bps"));
            A.MaximumLossBps=ScopeNumber(Object,TEXT("maximum_loss_bps"));
            Object->TryGetBoolField(TEXT("protected_collapse"),A.bProtectedCollapse);
            Object->TryGetBoolField(TEXT("causally_locked"),A.bCausallyLocked);
        }
        return true;
    };
    bAttached=true;
    if (!Store.BeginTransaction(Error)) return false;
    ResetRootRegistrations(); FOGStrategicDefinitionScope Scope(Store,Host);
    if (!RecoverRegistrations(Error) || !Synchronize(Clock.GetCanonicalWorldTick(),false,Error) ||
        !Clock.CommitTransactionWithDueActions(RootRegistrations,Error))
    { FString Ignored; Store.RollbackTransaction(Ignored); ResetRootRegistrations(); return false; }
    ResetRootRegistrations(); return true;
}

bool FOGWorldStrategicRuntime::Refresh(FString& Error)
{
    if (!bAttached || Store.IsWriteTransactionActive()) { Error=TEXT("World strategy refresh requires its canonical runtime boundary."); return false; }
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->EnsureDiscovered();
    if (!Store.BeginTransaction(Error)) return false;
    ResetRootRegistrations(); FOGStrategicDefinitionScope Scope(Store,Host);
    if (!Synchronize(Clock.GetCanonicalWorldTick(),Clock.bHasOpenCatchupInterval,Error) || !Clock.CommitTransactionWithDueActions(RootRegistrations,Error))
    { FString Ignored; Store.RollbackTransaction(Ignored); ResetRootRegistrations(); return false; }
    ResetRootRegistrations(); return true;
}

bool FOGWorldStrategicRuntime::ExecuteGameplayAction(
    const TFunction<bool(int64,const FOGWorldStrategicEffectExecutor&,FString&)>& Action,FString& Error)
{
    const int64 Tick=Clock.GetCanonicalWorldTick();
    if (!bAttached || !Action || Tick<0 || Store.IsWriteTransactionActive() || Clock.bDrainingDueActions || Clock.IsResolvingGameplayAction())
    { Error=TEXT("An active gameplay command must own its exact canonical root boundary."); return false; }
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->EnsureDiscovered();
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; auto PreviousPending=Clock.PendingGameplayDueActions;
    ON_SCOPE_EXIT
    {
        Clock.PendingGameplayDueActions=MoveTemp(PreviousPending);
        if (!Committed)
        {
            FString RollbackError;
            while (Store.IsWriteTransactionActive()) if (!Store.RollbackTransaction(RollbackError)) break;
        }
    };
    TGuardValue<bool> Active(Clock.bActiveGameplayTransaction,true);
    TGuardValue<bool> Resolving(Clock.bResolvingGameplayAction,true);
    TGuardValue<int64> Observation(Clock.GameplayObservationTick,Tick);
    TGuardValue<TOptional<int64>> Catchup(Clock.GameplayCatchupInterval,TOptional<int64>());
    Clock.PendingGameplayDueActions=Clock.DueActions;
    FOGStrategicDefinitionScope Definitions(Store,Host);
    const FOGWorldStrategicEffectExecutor Effects=
        [this](const auto& Batch,const auto& Context,const auto& Cause,bool& Succeeded,FString& Reason,FString& E)
        { return ApplyEffects(Batch,Context,Cause,Succeeded,Reason,E); };
    if (!Action(Tick,Effects,Error) || !Synchronize(Tick,false,Error)) return false;
    if (!Clock.CommitTransactionWithDueActions(TArray<FOGCanonicalDueActionRegistration>(),Error)) return false;
    Committed=true; return true;
}

bool FOGWorldStrategicRuntime::RegisterSchedule(const FOGWorldDirectorScheduleRecord& Schedule,FString& Error)
{
    if (!Pending(Schedule)) return true;
    TSharedPtr<FJsonObject> P;
    if (!Parse(Schedule.DecisionProvenanceJson,P,Error)) return false;
    FString Resolver;
    if (!P->TryGetStringField(TEXT("resolver_key"),Resolver) || FName(*Resolver)!=ResolverKey())
    { Error=TEXT("Strategic timer lost its installed resolver binding."); return false; }
    FOGCanonicalDueActionRegistration A; A.ScheduleId=Schedule.ScheduleId; A.ResolverKey=ResolverKey(); A.ScopeId=Id(P,TEXT("owner_id"));
    A.RequestedLossBps=ScopeNumber(P,TEXT("requested_loss_bps")); A.MaximumLossBps=ScopeNumber(P,TEXT("maximum_loss_bps"));
    P->TryGetBoolField(TEXT("causally_locked"),A.bCausallyLocked); P->TryGetBoolField(TEXT("protected_collapse"),A.bProtectedCollapse);
    if (!A.ScopeId.IsValid()) { Error=TEXT("Strategic timer requires its canonical consequence scope."); return false; }
    bool Found=false; FOGWorldEvent Issuance;
    if (!Store.TryReadWorldEvent(Stable(TEXT("world_strategic_timer:")+Schedule.ScheduleId.ToString()),Found,Issuance,Error)) return false;
    if (!Found || Issuance.EventType!=TEXT("world_strategic.timer_issued") || Issuance.PrimaryEntity!=Schedule.ScheduleId || Issuance.PayloadJson!=Schedule.DecisionProvenanceJson)
    { Error=TEXT("Strategic timer has no exact originating gameplay issuance receipt."); return false; }
    if (Clock.IsResolvingGameplayAction()) return Clock.StageGameplayDueAction(A,Error);
    // The set is only an index. The array remains the sole publication order;
    // a duplicate must still have passed all resolver and receipt checks above.
    bool bPreviouslyRegistered=false;
    RootRegistrationIds.Add(A.ScheduleId,&bPreviouslyRegistered);
    if (!bPreviouslyRegistered) RootRegistrations.Add(A);
    return true;
}

bool FOGWorldStrategicRuntime::RecoverRegistrations(FString& Error)
{
    TArray<FOGEntityId> Ids;
    if (!Store.ListDirectorRegistrationCandidates(Ids,Error)) return false;
    for (const auto& Id:Ids)
    {
        bool Found=false; FOGWorldDirectorScheduleRecord Schedule;
        if (!Store.TryReadWorldDirectorSchedule(Id,Found,Schedule,Error)) return false;
        if (!Found || !Pending(Schedule)) continue;
        TSharedPtr<FJsonObject> P; if (!Parse(Schedule.DecisionProvenanceJson,P,Error)) return false;
        FString Key; P->TryGetStringField(TEXT("resolver_key"),Key);
        if (FName(*Key)==ResolverKey() && !RegisterSchedule(Schedule,Error)) return false;
    }
    return true;
}

bool FOGWorldStrategicRuntime::Schedule(const FOGStrategicScheduleSpec& S,FOGWorldDirectorScheduleRecord& Out,FString& Error)
{
    Out={};
    if (!Store.IsWriteTransactionActive() || !S.SubjectId.IsValid() || !S.OwnerId.IsValid() || S.Kind.IsNone() ||
        S.Tick<0 || S.Earliest<S.Tick || S.Latest<S.Earliest)
    { Error=TEXT("Strategic deadline requires a real lifecycle, owner and canonical bounded window."); return false; }
    const FOGContentId Content=S.ContentId.IsValid()?S.ContentId:FOGContentId(TEXT("world_runtime:due/")+S.Kind.ToString()+TEXT("/")+S.SubjectId.ToString()+TEXT("/")+LexToString(S.Earliest));
    TArray<FOGWorldDirectorScheduleRecord> Existing;
    if (!Store.ListWorldDirectorSchedulesByContent(Content,Existing,Error)) return false;
    for (const auto& Candidate:Existing)
    {
        TSharedPtr<FJsonObject> P; if (!Parse(Candidate.DecisionProvenanceJson,P,Error)) return false;
        FString Kind; P->TryGetStringField(TEXT("action_kind"),Kind);
        if (Id(P,TEXT("subject_id"))==S.SubjectId && Id(P,TEXT("owner_id"))==S.OwnerId && Kind==S.Kind.ToString())
        { Out=Candidate; return RegisterSchedule(Out,Error); }
    }
    TSharedPtr<FJsonObject> P; if (!Parse(S.ProvenanceJson,P,Error)) return false;
    P->SetStringField(TEXT("resolver_key"),ResolverKey().ToString()); P->SetStringField(TEXT("owner_id"),S.OwnerId.ToString());
    P->SetStringField(TEXT("subject_id"),S.SubjectId.ToString()); P->SetStringField(TEXT("action_kind"),S.Kind.ToString());
    P->SetNumberField(TEXT("requested_loss_bps"),S.RequestedLossBps); P->SetNumberField(TEXT("maximum_loss_bps"),S.MaximumLossBps);
    P->SetBoolField(TEXT("protected_collapse"),S.bProtectedCollapse); P->SetBoolField(TEXT("causally_locked"),S.bCausallyLocked);
    if (!P->HasField(TEXT("audit_reason"))) P->SetStringField(TEXT("audit_reason"),TEXT("Advance the real strategic lifecycle at its authored canonical deadline."));
    if (!P->HasField(TEXT("world_state_inputs"))) P->SetObjectField(TEXT("world_state_inputs"),MakeShared<FJsonObject>());
    if (!P->HasField(TEXT("package_versions"))) P->SetObjectField(TEXT("package_versions"),MakeShared<FJsonObject>());
    FOGWorldDirectorScheduleRequest Request; Request.ContentId=Content; Request.TemplateId=S.TemplateId; Request.EligibleSinceWorldTick=S.Tick;
    Request.EarliestStartWorldTick=S.Earliest; Request.LatestStartWorldTick=S.Latest;
    Request.PreferredStartWorldTick=S.PreferredStart; Request.PreferredEndWorldTick=S.PreferredEnd;
    Request.ResolutionSeed=S.Seed; Request.DecisionProvenanceJson=Json(P);
    if (!FOGWorldDirectorService(Store).ScheduleEligibleContent(Request,Out,Error)) return false;
    FOGWorldEvent Receipt; Receipt.EventId=Stable(TEXT("world_strategic_timer:")+Out.ScheduleId.ToString()); Receipt.EventType=TEXT("world_strategic.timer_issued");
    Receipt.WorldTick=S.Tick; Receipt.PrimaryEntity=Out.ScheduleId; Receipt.RelatedEntities={S.SubjectId,S.OwnerId}; Receipt.PayloadJson=Out.DecisionProvenanceJson;
    return Store.AppendWorldEvent(Receipt,Error) && RegisterSchedule(Out,Error);
}

bool FOGWorldStrategicRuntime::Synchronize(int64 Tick,bool bOffline,FString& Error)
{
    if (Tick<0 || !Store.IsWriteTransactionActive()) return false;
    if (!IngestCanonicalReceipts(Tick,Error)) return false;
    TArray<FOGCharacterAdvancementOpportunity> Opportunities;
    if (!FOGCharacterAdvancementService(Store,Host,KitBoundary).ListReadyOpportunities(Tick,Opportunities,Error)) return false;
    for (const auto& Opportunity:Opportunities)
    {
        FOGStrategicScheduleSpec S; S.SubjectId=Opportunity.SourceEventId; S.OwnerId=Opportunity.OwnerId;
        S.Kind=TEXT("character_advancement_receipt"); S.Tick=Tick;
        S.Earliest=S.Latest=S.PreferredStart=S.PreferredEnd=Tick;
        S.ContentId=FOGContentId(TEXT("world_runtime:advancement_receipt/")+Opportunity.SourceEventId.ToString()+
            TEXT("/opportunity/")+LexToString(Opportunity.AttemptOrdinal));
        auto P=MakeShared<FJsonObject>(); P->SetStringField(TEXT("source_event_id"),Opportunity.SourceEventId.ToString());
        P->SetStringField(TEXT("opportunity_attempt_exact"),LexToString(Opportunity.AttemptOrdinal));
        P->SetStringField(TEXT("audit_reason"),TEXT("Reconsider the retained original advancement after its actual encounter restriction clears."));
        S.ProvenanceJson=Json(P); FOGWorldDirectorScheduleRecord Scheduled;
        if (!Schedule(S,Scheduled,Error)) return false;
    }
    bool HistoricalWork=false;
    auto Enqueue=[&](FName Kind,const FOGEntityId& Subject,FOGEntityId Owner,int64 Due,const TSharedPtr<FJsonObject>& State,
        bool* bOutstanding=nullptr)
    {
        if (bOutstanding) *bOutstanding=false;
        if (Due<0 || Due==MAX_int64) return true;
        if (!Owner.IsValid()) Owner=Subject;
        if (const auto ConsequenceScope=Id(State,TEXT("consequence_scope_id")); ConsequenceScope.IsValid()) Owner=ConsequenceScope;
        FOGStrategicScheduleSpec S; S.SubjectId=Subject; S.OwnerId=Owner; S.Kind=Kind; S.Tick=FMath::Min(Tick,Due);
        S.Earliest=S.PreferredStart=S.PreferredEnd=S.Latest=Due;
        S.RequestedLossBps=ScopeNumber(State,TEXT("requested_loss_bps")); S.MaximumLossBps=ScopeNumber(State,TEXT("maximum_loss_bps"));
        State->TryGetBoolField(TEXT("protected_collapse"),S.bProtectedCollapse);
        // A saved declaration alone is never evidence that a new threat preceded logout.
        S.bCausallyLocked=false;
        auto P=MakeShared<FJsonObject>(); P->SetObjectField(TEXT("world_state_inputs"),State); P->SetStringField(TEXT("audit_reason"),TEXT("Recover or advance the existing canonical strategic lifecycle."));
        if (SequencedKind(Kind.ToString()))
        {
            int64 Sequence=0;
            if (State->HasField(TEXT("sequence")) && !Exact(State,TEXT("sequence"),Sequence))
            { Error=TEXT("Canonical gameplay lifecycle lost its retained phase sequence."); return false; }
            P->SetStringField(TEXT("operation_sequence"),LexToString(Sequence));
            S.ContentId=FOGContentId(TEXT("world_runtime:due/")+Kind.ToString()+TEXT("/")+Subject.ToString()+TEXT("/")+LexToString(Sequence)+TEXT("/")+LexToString(Due));
        }
        const TSharedPtr<FJsonObject>* Sources=nullptr;
        if (State->TryGetObjectField(TEXT("provenance"),Sources)) P->SetObjectField(TEXT("source_provenance"),*Sources);
        const TArray<TSharedPtr<FJsonValue>>* Consequences=nullptr;
        if (State->TryGetArrayField(TEXT("consequence_scopes"),Consequences)) P->SetArrayField(TEXT("consequence_scopes"),*Consequences);
        S.ProvenanceJson=Json(P); FOGWorldDirectorScheduleRecord Scheduled;
        if (!Schedule(S,Scheduled,Error)) return false;
        if (bOutstanding) *bOutstanding=Pending(Scheduled);
        HistoricalWork |= Due<Tick && Pending(Scheduled); return true;
    };
    bool bIncremental=false;
    const auto DefinitionRevision=[]()->int64
    {
        const auto* Installed=UOGDefinitionLibrary::Get();
        return Installed?Installed->GetRevision():INDEX_NONE;
    };
    if (!Store.PrepareStrategicDiscovery(Tick,DefinitionRevision(),true,bIncremental,Error)) return false;
    auto Observe=[&](FName Kind,const FOGEntityId& Subject,const TSharedPtr<FJsonObject>& State,int64 Due,bool bOutstanding)
    {
        // Continue looking at unresolved overdue subjects on *every* boundary.
        // That includes a deferred offline action protecting HistoricalWork.
        int64 Wake=bOutstanding?Due:INDEX_NONE;
        bool bReproject=false;
        if (Kind==TEXT("military_operation"))
        {
            // Only project what the two military readers actually use.
            // Never project a commander list, authority, position, outcome,
            // payment or opponent: every one can change independently.
            FString Status;
            bool Unknown=!State->TryGetStringField(TEXT("status"),Status);
            TArray<FOGEntityId> Forces;
            FOGEntityId Site;
            if (Status==TEXT("active") || Status==TEXT("awaiting_phase") || Status==TEXT("awaiting_outcome"))
            {
                const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
                if (!State->TryGetArrayField(TEXT("army_ids"),Rows) || !Rows || Rows->IsEmpty()) Unknown=true;
                else for (const auto& Row:*Rows)
                {
                    FString Text; FGuid Guid;
                    if (!Row || Row->Type!=EJson::String || !Row->TryGetString(Text) ||
                        !FGuid::Parse(Text,Guid) || !Guid.IsValid()) { Unknown=true; break; }
                    Forces.Emplace(Guid);
                }
                if (Status!=TEXT("awaiting_phase") && Id(State,TEXT("phase_admission_receipt_id")).IsValid())
                    Site=Id(State,TEXT("location_id"));
            }
            else if (Status!=TEXT("awaiting_command") && Status!=TEXT("completed") &&
                Status!=TEXT("refused") && Status!=TEXT("interrupted")) Unknown=true;
            if ((bIncremental || Unknown || !Forces.IsEmpty()) &&
                !Store.ObserveMilitaryBindings(Subject,Forces,Site,Unknown,Error)) return false;
        }
        if (Kind==TEXT("military_operation") || Kind==TEXT("logistics_shipment"))
            bReproject=Due>=0;
        else if (Kind==TEXT("individual_autonomy") || Kind==TEXT("individual_transition") ||
            Kind==TEXT("exploration_operation") || Kind==TEXT("ecology_recovery"))
        {
            FString Status; State->TryGetStringField(TEXT("status"),Status);
            if (Kind==TEXT("individual_autonomy")) bReproject=Status!=TEXT("completed");
            else if (Kind==TEXT("individual_transition")) bReproject=Status==TEXT("pending") && State->HasField(TEXT("started_world_tick"));
            else if (Kind==TEXT("ecology_recovery"))
                bReproject=Status==TEXT("growing") || Status==TEXT("waiting_habitat") || Status==TEXT("occupied_cycle");
            else if (Status==TEXT("active") || Status==TEXT("waiting"))
            {
                bReproject=true;
                // Resident body hand-off, contact loss and a changed physical
                // landmark are not all entity writes to the operation itself.
                if (Id(State,TEXT("landmark_location_id")).IsValid() || State->HasField(TEXT("waiting_for_dispatch_body"))) Wake=0;
            }
        }
        // A historical boundary may precede the start of an observed timer.
        // Refresh again when the original service can first project it, even
        // if that service left the timer suspended without a due action.
        if (bReproject)
        {
            for (const TCHAR* Field:{TEXT("created_tick"),TEXT("updated_tick"),TEXT("started_world_tick"),TEXT("phase_start_tick"),
                TEXT("wait_start_tick"),TEXT("leg_start_tick"),TEXT("timer_start_tick"),TEXT("action_started_tick")})
            {
                int64 Start=0;
                if (Exact(State,Field,Start) && Start>Tick && (Wake<0 || Start<Wake)) Wake=Start;
            }
        }
        // A complete pass begins with no prior watches. An inactive historical
        // row needs no per-row SQL merely to remove an already absent hint.
        return (!bIncremental && Wake<0 && !bReproject) || Store.ObserveStrategicWake(Kind,Subject,Wake,bReproject,Error);
    };
    auto Scan=[&](FName Kind,const TCHAR* ObjectField,const TCHAR* DueField)
    {
        // A cold/reopened World validates every row. A warm writable World
        // reads the exact ordered union of invalidations, physical observers,
        // changed clock dependencies and time boundaries before advancing.
        const int32 PageSize=Clock.GetPolicy().MaxDueActionsPerPump;
        if (PageSize<=0) { Error=TEXT("Canonical lifecycle discovery requires a positive page budget."); return false; }
        FOGEntityId After;
        for (;;)
        {
            TArray<FOGEntityId> Ids; FOGEntityId Next;
            if (bIncremental)
            {
                if (!Store.ListStrategicChangesPage(Kind,After,PageSize,Ids,Next,Error)) return false;
            }
            else if (!Store.ListEntityIdsByKindPage(Kind,After,PageSize,Ids,Next,Error)) return false;
            for (const auto& Subject:Ids)
            {
            if (Kind==TEXT("military_operation") && !FOGFactionWarService(Store).RefreshMilitaryDeadline(Subject,Tick,Error)) return false;
            if (Kind==TEXT("logistics_shipment") && !FOGCivilizationLogisticsService(Store).RefreshShipmentDeadline(Subject,Tick,Error)) return false;
            if (Kind==TEXT("individual_autonomy") && !FOGIndividualAutonomyService(Store).RefreshDeadline(Subject,Tick,Error)) return false;
            if (Kind==TEXT("individual_transition") && !FOGCharacterWorldStateService(Store).RefreshIndividualDeadline(Subject,Tick,Error)) return false;
            if (Kind==TEXT("exploration_operation") && !FOGWorldExplorationService(Store).RefreshDeadline(Subject,Tick,Error)) return false;
            if (Kind==TEXT("ecology_recovery") && !FOGWorldExplorationService(Store).RefreshEcologyDeadline(Subject,Tick,Error)) return false;
            TSharedPtr<FJsonObject> EntityState; if (!Entity(Store,Subject,Kind,EntityState,Error)) return false;
            TSharedPtr<FJsonObject> State=EntityState;
            if (ObjectField)
            {
                const TSharedPtr<FJsonObject>* Nested=nullptr;
                if (!EntityState->TryGetObjectField(ObjectField,Nested))
                { if (!Observe(Kind,Subject,EntityState,-1,false)) return false; continue; }
                State=*Nested;
            }
            int64 Due=-1;
            if (Kind==TEXT("provider_supply"))
            {
                int64 Sequence=-1;
                if (!Exact(State,DueField,Due) || Due<INDEX_NONE || Due==MAX_int64 ||
                    !Exact(State,TEXT("sequence"),Sequence) || Sequence<0 || !Id(State,TEXT("owner_id")).IsValid())
                { Error=TEXT("Provider supply lost its exact owner, sequence or next decision."); return false; }
            }
            if (!Exact(State,DueField,Due))
            { if (!Observe(Kind,Subject,State,-1,false)) return false; continue; }
            FOGEntityId Owner=Id(EntityState,TEXT("owner_id"));
            if (Kind==TEXT("ruler_gacha_clock")) Owner=Id(EntityState,TEXT("ruler_id"));
            if (Kind==TEXT("production_facility"))
            { const TSharedPtr<FJsonObject>* Physical=nullptr; if (EntityState->TryGetObjectField(TEXT("physical_state"),Physical)) Owner=Id(*Physical,TEXT("controller_ruler_id")); }
            if (Kind==TEXT("dispatch"))
            {
                bool Found=false; FOGDispatchRecord Dispatch;
                if (!Store.TryReadDispatch(Subject,Found,Dispatch,Error)) return false;
                if (!Found) { if (!Observe(Kind,Subject,State,-1,false)) return false; continue; }
                Owner=Dispatch.OwnerEntityId;
            }
            bool bOutstanding=false;
            if (!Enqueue(Kind,Subject,Owner,Due,State,&bOutstanding) ||
                !Observe(Kind,Subject,State,Due,bOutstanding)) return false;
            }
            if (!Next.IsValid()) break;
            if (Next==After || Ids.IsEmpty())
            { Error=TEXT("Canonical lifecycle identity paging did not progress."); return false; }
            After=Next;
        }
        return true;
    };
    if (!Scan(TEXT("military_operation"),nullptr,TEXT("next_due_tick")) ||
        !Scan(TEXT("logistics_shipment"),nullptr,TEXT("next_due_tick")) ||
        !Scan(TEXT("provider_supply"),nullptr,TEXT("next_due_tick")) ||
        !Scan(TEXT("production_facility"),TEXT("operating_state"),TEXT("next_due_world_tick_exact")) ||
        !Scan(TEXT("dispatch"),TEXT("mission_execution"),TEXT("next_due_world_tick_exact")) ||
        !Scan(TEXT("individual_autonomy"),nullptr,TEXT("next_due_tick")) ||
        !Scan(TEXT("individual_transition"),nullptr,TEXT("next_due_tick")) ||
        !Scan(TEXT("knowledge_runtime"),nullptr,TEXT("next_due_tick")) ||
        !Scan(TEXT("knowledge_belief"),nullptr,TEXT("next_due_tick")) ||
        !Scan(TEXT("knowledge_transmission"),nullptr,TEXT("next_due_tick")) ||
        !Scan(TEXT("exploration_operation"),nullptr,TEXT("next_due_tick")) ||
        !Scan(TEXT("ecology_recovery"),nullptr,TEXT("next_due_tick")) ||
        !Scan(TEXT("ruler_gacha_clock"),nullptr,TEXT("next_due_tick"))) return false;
    // The typed tables keep separate payloads. The cold path preserves their
    // original identity scope (notably, a civilization need not be its own
    // entity kind); the incremental path re-joins the typed record below.
    const auto VisitTyped=[&](FName Kind,auto&& Visit)->bool
    {
        FOGEntityId After;
        for (;;)
        {
            TArray<FOGEntityId> Ids; FOGEntityId Next;
            if (bIncremental)
            {
                if (!Store.ListStrategicChangesPage(Kind,After,Clock.GetPolicy().MaxDueActionsPerPump,Ids,Next,Error)) return false;
            }
            else if (Kind==TEXT("civilization_state"))
            {
                if (!Store.ListCivilizationIds(Ids,Error)) return false;
            }
            else if (!Store.ListEntityIdsByKind(Kind,Ids,Error)) return false;
            for (const auto& Subject:Ids) if (!Visit(Subject)) return false;
            if (!Next.IsValid()) return true;
            if (Next==After || Ids.IsEmpty())
            { Error=TEXT("Typed lifecycle discovery did not advance."); return false; }
            After=Next;
        }
    };
    const auto ObserveTyped=[&](FName Kind,const FOGEntityId& Subject,int64 Wake)
    {
        return (!bIncremental && Wake<0) || Store.ObserveStrategicWake(Kind,Subject,Wake,false,Error);
    };
    if (!VisitTyped(TEXT("project"),[&](const FOGEntityId& ProjectId)
    {
        bool Found=false; FOGProjectRecord Project; TSharedPtr<FJsonObject> Root;
        bool bDynamic=false;
        if (!Store.TryReadProject(ProjectId,Found,Project,Error) || !Found || !Parse(Project.PayloadJson,Root,Error)) return false;
        if (Root->HasField(TEXT("object_action_execution")))
        {
            if (!FOGObjectActionService(Store).RefreshWorkDeadline(ProjectId,Tick,Error) ||
                !Store.TryReadProject(ProjectId,Found,Project,Error) || !Found || !Parse(Project.PayloadJson,Root,Error)) return false;
            bDynamic=Project.Status!=EOGProjectStatus::Completed && Project.Status!=EOGProjectStatus::Cancelled &&
                Project.Status!=EOGProjectStatus::Failed;
        }
        for (const FName Kind:{FName(TEXT("narrative_project")),FName(TEXT("object_work"))})
        {
            const TSharedPtr<FJsonObject>* Execution=nullptr; int64 Due=-1,Sequence=0;
            if (!Root->TryGetObjectField(Kind==TEXT("object_work")?TEXT("object_action_execution"):TEXT("narrative_execution"),Execution)) continue;
            if (!Exact(*Execution,TEXT("next_due_world_tick_exact"),Due) || !Exact(*Execution,TEXT("attempt_ordinal_exact"),Sequence)) return false;
            if (Due<0 || Due==MAX_int64) continue;
            // Prepared and active decisions can observe changing requirements
            // outside the Project. Only explicitly parked/terminal decisions
            // wait for the typed writer (or a content/chronology invalidation).
            bDynamic=true;
            TSharedPtr<FJsonObject> Assessment;
            if (Kind==TEXT("object_work"))
            { if (!FOGObjectActionService(Store).DescribeWorkConsequences(ProjectId,FMath::Min(Tick,Due),Assessment,Error)) return false; }
            else if (!FOGNarrativeService(Store).DescribeLifecycleConsequences(ProjectId,FMath::Min(Tick,Due),Assessment,Error)) return false;
            Assessment->SetStringField(TEXT("sequence"),LexToString(Sequence));
            if (!Enqueue(Kind,ProjectId,Project.OwnerEntityId,Due,Assessment)) return false;
        }
        // Classify only the same active, typed Project and retained array
        // used by ReadWorkReservation. Ambiguous source shapes remain
        // candidates for every item until the actual Project is repaired.
        TArray<FOGEntityId> Retained;
        bool Unclassified=false;
        if (Project.Status==EOGProjectStatus::Active && Root->HasField(TEXT("object_action_execution")))
        {
            const TSharedPtr<FJsonObject>* Work=nullptr;
            const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
            if (!Root->TryGetObjectField(TEXT("object_action_execution"),Work) || !Work || !Work->IsValid() ||
                !(*Work)->TryGetArrayField(TEXT("retained_item_ids"),Items) || !Items) Unclassified=true;
            else for (const auto& Value:*Items)
            {
                FString Text; FGuid Guid;
                if (!Value || Value->Type!=EJson::String || !Value->TryGetString(Text) ||
                    !FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphensLower,Guid) ||
                    !Guid.IsValid() || FOGEntityId(Guid).ToString()!=Text)
                { Unclassified=true; break; }
                Retained.Emplace(Guid);
            }
        }
        if ((bIncremental || Unclassified || !Retained.IsEmpty()) &&
            !Store.ObserveProjectRetentions(ProjectId,Retained,Unclassified,Error)) return false;
        return ObserveTyped(TEXT("project"),ProjectId,bDynamic?0:INDEX_NONE);
    })) return false;
    // Both the military Scan and the typed Project pass must finish before
    // either reservation reader can treat a cold projection as complete.
    if (!bIncremental && !Store.CompleteProjectRetentionPass(Error)) return false;
    if (!VisitTyped(TEXT("civilization_state"),[&](const FOGEntityId& Civilization)
    {
        bool Found=false; FOGCivilizationStateRecord Record; TSharedPtr<FJsonObject> State;
        if (!Store.TryReadCivilizationState(Civilization,Found,Record,Error) || !Found || !Parse(Record.StateJson,State,Error)) return false;
        const TSharedPtr<FJsonObject>* Development=nullptr; int64 Due=-1; bool bOutstanding=false;
        if (State->TryGetObjectField(TEXT("development"),Development) && Exact(*Development,TEXT("next_due_world_tick_exact"),Due))
            if (!Enqueue(TEXT("civilization"),Civilization,Civilization,Due,*Development,&bOutstanding)) return false;
        return ObserveTyped(TEXT("civilization_state"),Civilization,bOutstanding?Due:INDEX_NONE);
    })) return false;
    if (!VisitTyped(TEXT("territory_claim"),[&](const FOGEntityId& ClaimId)
    {
        bool Found=false,bOutstanding=false; FOGTerritoryClaimRecord Claim;
        if (!Store.TryReadTerritoryClaim(ClaimId,Found,Claim,Error)) return false;
        if (Found && Claim.bHasReclaimDeadline && Claim.ControlState==TEXT("displaced"))
        {
            auto State=MakeShared<FJsonObject>(); State->SetStringField(TEXT("claim_id"),ClaimId.ToString());
            if (!Enqueue(TEXT("reclamation"),ClaimId,Claim.RulerId,Claim.ReclaimDeadlineWorldTick,State,&bOutstanding)) return false;
        }
        return ObserveTyped(TEXT("territory_claim"),ClaimId,bOutstanding?Claim.ReclaimDeadlineWorldTick:INDEX_NONE);
    })) return false;
    if (!VisitTyped(TEXT("domain_core_runtime"),[&](const FOGEntityId& RuntimeId)
    {
        TSharedPtr<FJsonObject> State; if (!Entity(Store,RuntimeId,TEXT("domain_core_runtime"),State,Error)) return false;
        const auto CoreId=Id(State,TEXT("core_id"));
        if (!CoreId.IsValid()) return ObserveTyped(TEXT("domain_core_runtime"),RuntimeId,INDEX_NONE);
        TOptional<int64> Due; bool bOutstanding=false; FOGDomainDeadlineObservation Read;
        if (!FOGDomainCoreService(Store).NextAdvanceDeadline(CoreId,Tick,Due,Error,&Read)) return false;
        if (Due.IsSet() && !Enqueue(TEXT("domain_advance"),CoreId,Read.ControllerId,Due.GetValue(),State,&bOutstanding)) return false;
        int64 Wake=Read.RevisitWorldTick;
        if (bOutstanding && (Wake<0 || Due.GetValue()<Wake)) Wake=Due.GetValue();
        // A nonstandard legacy alias may not be the edited runtime row.
        // Preserve the full re-join on every boundary in that case.
        if (RuntimeId!=Read.RuntimeId) Wake=0;
        return Store.ObserveStrategicWake(TEXT("domain_core_runtime"),RuntimeId,Wake,Due.IsSet(),Error,CoreId,Read.TerritoryId);
    })) return false;
    // The historical barrier intentionally postpones order admission, not
    // enrollment. On the first pass there was no trigger at the time those
    // orders were written. Keep the keys for the next eligible boundary
    // without inspecting an intent or issuing anything out of chronology.
    const auto RetainUnvisitedOrders=[&]()
    {
        return bIncremental || VisitTyped(TEXT("war_order"),[&](const FOGEntityId& OrderId)
        { return ObserveTyped(TEXT("war_order"),OrderId,0); });
    };
    if (HistoricalWork) return RetainUnvisitedOrders();
    const auto Calendar=FOGStrategicRuleExecution::CalendarResolver(Clock.GetPolicy().MakeCalendarElapsedResolver());
    TArray<FOGEntityId> Affected;
    if (!FOGTerritoryControlService(Store).RefreshReclamationWindows(Tick,Calendar,Affected,Error) ||
        !FOGSovereigntyService::RefreshAll(Store,Tick,Error,Host) ||
        !FOGRulerGachaAccessService::RefreshAll(Store,Tick,Calendar,Error)) return false;
    if (auto* Library=UOGDefinitionLibrary::Get())
    {
        TArray<UDataAsset*> Geography; Library->List(UOGTerritorialGeographyDefinition::SystemId(),UOGTerritorialGeographyDefinition::StaticClass(),Geography);
        for (auto* Asset:Geography)
        {
            const auto* Definition=CastChecked<UOGTerritorialGeographyDefinition>(Asset);
            bool Ready=true;
            for (const auto& Location:Definition->Locations)
            {
                bool Found=false; FOGRealityNodeRecord Reality;
                if (!Store.TryReadRealityNode(Location.RealityId,Found,Reality,Error)) return false;
                if (!Found) { Ready=false; break; }
                FOGTimeDomainRecord Time;
                if (!Store.TryReadTimeDomain(Location.TimeDomainId,Found,Time,Error)) return false;
                if (!Found) { Ready=false; break; }
            }
            if (Ready && !FOGRealityGraphService(Store).AdmitTerritorialGeography(Definition->DefinitionId,Tick,Error)) return false;
        }
        if (!VisitTyped(TEXT("war_order"),[&](const FOGEntityId& OrderId)
        {
            bool Found=false; FOGWarOrderRecord Order;
            if (!Store.TryReadWarOrder(OrderId,Found,Order,Error)) return false;
            if (!Found || Order.OutcomeState!=TEXT("pending"))
                return ObserveTyped(TEXT("war_order"),OrderId,INDEX_NONE);
            // Observe before beginning an operation: an order write made by the
            // existing service must remain dirty for the next boundary.
            if (!ObserveTyped(TEXT("war_order"),OrderId,Order.IssuedWorldTick>Tick?Order.IssuedWorldTick:0)) return false;
            if (Order.IssuedWorldTick>Tick || !Library->Resolve(TEXT("world.military_operation"),Order.IntentId)) return true;
            FOGEntityId Operation; int64 Due=-1;
            return FOGFactionWarService(Store).StartPendingMilitaryOrder(OrderId,Tick,Operation,Due,Error);
        })) return false;
    }
    else if (!RetainUnvisitedOrders()) return false;
    if (!Store.PrepareStrategicDiscovery(Tick,DefinitionRevision(),false,bIncremental,Error) ||
        !Scan(TEXT("military_operation"),nullptr,TEXT("next_due_tick")) ||
        !Scan(TEXT("logistics_shipment"),nullptr,TEXT("next_due_tick"))) return false;
    if (!Scan(TEXT("ruler_gacha_clock"),nullptr,TEXT("next_due_tick"))) return false;
    return FOGWorldDirectorService(Store).DiscoverStrategicEvents(Tick,Host,
        [this](const FOGStrategicScheduleSpec& S,FOGWorldDirectorScheduleRecord& Out,FString& E){return Schedule(S,Out,E);},Error,bOffline);
}

bool FOGWorldStrategicRuntime::Resolve(IOGWorldStore& Incoming,const FOGWorldDirectorScheduleRecord& Schedule,
    int64 ObservedTick,bool bOffline,FString& Outcome,FString& Error)
{
    if (&Incoming!=&Store || !Clock.IsResolvingGameplayAction() || !Store.IsWriteTransactionActive())
    { Error=TEXT("World strategy settlement requires its exact canonical clock transaction."); return false; }
    FOGStrategicDefinitionScope Scope(Store,Host,bOffline);
    TSharedPtr<FJsonObject> P; if (!Parse(Schedule.DecisionProvenanceJson,P,Error)) return false;
    FString Kind; P->TryGetStringField(TEXT("action_kind"),Kind); const auto Subject=Id(P,TEXT("subject_id"));
    const int64 Tick=Clock.GetGameplayObservationTick();
    if (!RegisterSchedule(Schedule,Error)) return false;
    if (SequencedKind(Kind))
    {
        int64 CurrentDue=-1;
        int64 CurrentSequence=0,IssuedSequence=0;
        if (!LifecycleDeadline(Store,Kind,Subject,CurrentDue,CurrentSequence,Error)) return false;
        const bool HasSequence=Exact(P,TEXT("operation_sequence"),IssuedSequence);
        if (CurrentDue!=Schedule.ScheduledStartWorldTick || (HasSequence && CurrentSequence!=IssuedSequence))
        {
            auto Result=MakeShared<FJsonObject>(); Result->SetStringField(TEXT("status"),TEXT("superseded"));
            Result->SetStringField(TEXT("subject_id"),Subject.ToString());
            Result->SetStringField(TEXT("retained_due_tick"),LexToString(Schedule.ScheduledStartWorldTick));
            Result->SetStringField(TEXT("current_due_tick"),LexToString(CurrentDue));
            Result->SetBoolField(TEXT("effects_applied"),false);
            Outcome=Json(Result); return true;
        }
    }
    int64 Next=-1; bool Ok=false;
    const FOGWorldStrategicEffectExecutor Effects=
        [this](const auto& Batch,const auto& Context,const auto& Cause,bool& Succeeded,FString& Reason,FString& E)
        { return ApplyEffects(Batch,Context,Cause,Succeeded,Reason,E); };
    if (Kind==TEXT("military_operation")) Ok=FOGFactionWarService(Store).AdvanceMilitaryOperation(Subject,Tick,bOffline,Next,Outcome,Error);
    else if (Kind==TEXT("logistics_shipment")) Ok=FOGCivilizationLogisticsService(Store).AdvanceShipment(Subject,Tick,bOffline,Next,Outcome,Error);
    else if (Kind==TEXT("provider_supply"))
    {
        TSharedPtr<FJsonObject> Result;
        Ok=FOGObjectActionService(Store).ObserveStandingSupply(Subject,Schedule,Tick,false,Result,Error);
        if (Ok) Outcome=Json(Result);
    }
    else if (Kind==TEXT("civilization")) Ok=FOGCivilizationLogisticsService(Store).AdvanceCivilization(Subject,Tick,Next,Error,&Clock);
    else if (Kind==TEXT("production_facility")) Ok=FOGProjectService(Store).AdvanceOperationalFacility(Subject,Tick,Next,Error);
    else if (Kind==TEXT("dispatch")) Ok=FOGDispatchService(Store).AdvanceMission(Subject,Tick,Next,Error);
    else if (Kind==TEXT("individual_autonomy"))
        Ok=FOGIndividualAutonomyService(Store).Advance(Subject,Tick,bOffline,Effects,Next,Outcome,Error,Host);
    else if (Kind==TEXT("exploration_operation"))
        Ok=FOGWorldExplorationService(Store).Advance(Subject,Tick,bOffline,Effects,Next,Outcome,Error,Host);
    else if (Kind==TEXT("ecology_recovery"))
        Ok=FOGWorldExplorationService(Store).AdvanceEcologyRecovery(Subject,Tick,Next,Outcome,Error,Host);
    else if (Kind==TEXT("individual_transition"))
    {
        bool Applied=false; Ok=FOGCharacterWorldStateService(Store).AdvanceIndividual(Subject,Tick,Effects,Error,Host,&Applied);
        auto Result=MakeShared<FJsonObject>(); Result->SetBoolField(TEXT("effects_applied"),Applied); Outcome=Json(Result);
    }
    else if (Kind==TEXT("living_world_receipt")) Ok=ObserveCanonicalReceipt(Subject,Tick,Outcome,Error);
    else if (Kind==TEXT("character_advancement_receipt")) Ok=ObserveCharacterAdvancement(Subject,Tick,Outcome,Error);
    else if (Kind==TEXT("narrative_project"))
        Ok=FOGNarrativeService(Store).AdvanceLifecycle(Subject,Tick,bOffline,Effects,&Clock,Next,Outcome,Error);
    else if (Kind==TEXT("object_work"))
        Ok=FOGObjectActionService(Store).AdvanceWork(Subject,Tick,bOffline,Effects,&Clock,Next,Outcome,Error);
    else if (Kind==TEXT("knowledge_runtime")) Ok=FOGCharacterWorldStateService(Store).AdvanceKnowledgeProfile(Subject,Tick,Next,Error,Host);
    else if (Kind==TEXT("knowledge_belief")) Ok=FOGCharacterWorldStateService(Store).AdvanceKnowledgeBelief(Subject,Tick,Next,Error);
    else if (Kind==TEXT("knowledge_transmission")) Ok=FOGCharacterWorldStateService(Store).AdvanceKnowledgeTransmission(Subject,Tick,Next,Outcome,Error);
    else if (Kind==TEXT("domain_advance")) Ok=FOGDomainCoreService(Store).AdvanceCore(Subject,Tick,Error,Host);
    else if (Kind==TEXT("reclamation"))
    {
        TArray<FOGEntityId> Affected; Ok=FOGTerritoryControlService(Store).RefreshReclamationWindows(Tick,
            FOGStrategicRuleExecution::CalendarResolver(Clock.GetPolicy().MakeCalendarElapsedResolver()),Affected,Error);
    }
    else if (Kind==TEXT("ruler_gacha_clock")) Ok=FOGRulerGachaAccessService::RefreshAll(Store,Tick,
        FOGStrategicRuleExecution::CalendarResolver(Clock.GetPolicy().MakeCalendarElapsedResolver()),Error);
    else if (Kind==TEXT("director_reconsider")) Ok=true;
    else if (Kind==TEXT("director_event"))
        Ok=FOGWorldDirectorService(Store).AdvanceStrategicEvent(Subject,Tick,bOffline,
            [this](const auto& S,auto& Out,FString& E){return this->Schedule(S,Out,E);},
            [this](const auto& Effects,const auto& Context,const auto& Cause,bool& Succeeded,FString& Reason,FString& E)
                {return ApplyEffects(Effects,Context,Cause,Succeeded,Reason,E);},Outcome,Error);
    else { Error=TEXT("No existing strategic executor owns this due kind."); return false; }
    if (!Ok) return false;
    if (Outcome.IsEmpty())
    { auto Result=MakeShared<FJsonObject>(); Result->SetStringField(TEXT("subject_id"),Subject.ToString()); Result->SetStringField(TEXT("action_kind"),Kind); Result->SetStringField(TEXT("next_due_tick"),LexToString(Next)); Outcome=Json(Result); }
    return true;
}
