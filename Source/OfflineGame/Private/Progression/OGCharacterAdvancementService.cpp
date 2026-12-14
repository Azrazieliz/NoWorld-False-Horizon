#include "OGCharacterAdvancementInternal.h"
#include "OGAdvancementAnatomy.h"
#include "Combat/OGQualifiedVitality.h"
#include "Progression/OGFactorService.h"
#include "Progression/OGHigherOrderProgressionService.h"
#include "Progression/OGPersonalWorldSynthesis.h"
#include "Progression/OGCharacterSkillSynthesisService.h"
#include "Characters/OGCharacterEffectiveKit.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Characters/OGCharacterConstitution.h"
#include "World/OGStrategicOutcomeScope.h"

using namespace OGAdvancement;

namespace
{
bool SkillInput(IOGWorldStore& Store,const TArray<FOGEntitySkillRecord>& Skills,const FOGContentId& Id,
    int64 Tick,FString& Error)
{
    const auto* Skill=Skills.FindByPredicate([&](const auto& S){return S.SkillId==Id;});
    if (!Skill || Skill->CurrentState==TEXT("lost") || Skill->CurrentState==TEXT("sealed"))
    { Error=TEXT("Skill synthesis requires the actual retained, available input technique."); return false; }
    bool Current=false;
    if (!FOGCharacterProgressionService::ReadSkillStateAt(Store,*Skill,Skill->CurrentState,Tick,Current,Error)) return false;
    if (!Current) { Error=TEXT("Skill synthesis input is unavailable at the current chronology."); return false; }
    return true;
}
bool FactorCurrent(const FOGFactorInstanceRecord& Input,int64 Tick,FString& Error)
{
    TSharedPtr<FJsonObject> State; int64 Observed=Input.AcquiredWorldTick;
    if (!DevelopmentObject(Input.StateJson,State,Error) ||
        !Integer(State,TEXT("development_observed_world_tick_exact"),Observed,Input.AcquiredWorldTick)) return false;
    if (Input.AcquiredWorldTick<0 || Observed<Input.AcquiredWorldTick || Observed>Tick)
    { Error=TEXT("The constituent cannot be incorporated before its latest development."); return false; }
    return true;
}
bool SelectFactor(const TArray<FOGFactorInstanceRecord>& Factors,const FOGContentId& FactorId,
    const FOGContentId& Substance,const FOGEntityId& Selected,bool& Found,FOGFactorInstanceRecord& Out,FString& Error)
{
    Found=false;
    for (const auto& Factor:Factors)
    {
        if (Factor.FactorId!=FactorId || (Selected.IsValid() && Factor.FactorInstanceId!=Selected)) continue;
        TSharedPtr<FJsonObject> State;
        if (!DevelopmentObject(Factor.StateJson,State,Error)) return false;
        FString Existing; State->TryGetStringField(TEXT("substance_id"),Existing);
        if (Substance.IsValid() && FOGContentId(Existing)!=Substance) continue;
        if (Found) { Error=TEXT("This Factor operation needs an exact input selection because several actual constituents match."); return false; }
        Found=true; Out=Factor;
    }
    if (Selected.IsValid() && !Found)
    { Error=TEXT("The selected Factor does not belong to this individual or its authored substance."); return false; }
    return true;
}
bool SourceEntityAtPath(const TSharedPtr<FJsonObject>& Payload,const FString& Path,FOGEntityId& Out)
{
    TArray<FString> Parts; Path.ParseIntoArray(Parts,TEXT("."),false);
    auto Object=Payload; Out={};
    if (Parts.IsEmpty()) return false;
    for (int32 I=0;I<Parts.Num()-1;++I)
    {
        const TSharedPtr<FJsonObject>* Child=nullptr;
        if (!Object || !Object->TryGetObjectField(Parts[I],Child) || !Child || !*Child) return false;
        Object=*Child;
    }
    return Object && Id(Object,*Parts.Last(),Out) && Out.IsValid();
}
bool MarkerAlreadyApplied(IOGWorldStore& Store,const UOGCharacterAdvancementDefinition& Rule,
    const FOGEntityId& Subject,const FOGEntityId& Root,bool& Applied,FOGEntityId& Marker,FString& Error)
{
    Marker=StableId(TEXT("character_advancement_application"),Rule.DefinitionId.ToString()+TEXT(":")+
        Subject.ToString()+(Rule.bRepeatable?TEXT(":")+Root.ToString():FString()));
    TSharedPtr<FJsonObject> State;
    return Load(Store,Marker,TEXT("character_advancement_application"),Applied,State,Error);
}
bool ReadReplay(IOGWorldStore& Store,const FOGCharacterAdvancementRequest& Request,bool& Replayed,FString& Error)
{
    Replayed=false; bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Request.RequestId,Found,Event,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> State; const TSharedPtr<FJsonObject>* Recorded=nullptr;
    if (Event.EventId!=Request.RequestId || Event.EventType!=TEXT("character.advancement_applied") || Event.PrimaryEntity!=Request.SubjectId ||
        !Read(Event.PayloadJson,State,Error) || !State->TryGetObjectField(TEXT("request"),Recorded) ||
        Write(*Recorded)!=Write(SerializeRequest(Request)))
    { Error=TEXT("This development request ID already belongs to a different canonical action."); return false; }
    if (!OGAdvancementAnatomy::VerifyReceipt(Store,Event,State,Error) ||
        !OGQualifiedVitality::Review(Store,Event,State,Error)) return false;
    Replayed=true; return true;
}
}

bool FOGCharacterAdvancementService::Execute(const FOGCharacterAdvancementRequest& Request,int64 Tick,
    const FOGWorldStrategicEffectExecutor& Effects,bool& Applied,FString& Error)
{
    return ExecuteScoped(Request,Tick,Effects,Applied,Error,nullptr);
}

bool FOGCharacterAdvancementService::ExecuteScoped(const FOGCharacterAdvancementRequest& Request,int64 Tick,
    const FOGWorldStrategicEffectExecutor& Effects,bool& Applied,FString& Error,FOGEntityId* DeferredBattle)
{
    Applied=false; Error.Reset();
    if (DeferredBattle) *DeferredBattle={};
    if (!Request.ActorId.IsValid() || !Request.SubjectId.IsValid() || !Request.RequestId.IsValid() || Tick<0)
    { Error=TEXT("Development requires actual actor, individual, action identity and canonical chronology."); return false; }
    bool Replayed=false;
    if (!ReadReplay(Store,Request,Replayed,Error)) return false;
    if (Replayed) { Applied=true; return true; }
    auto* Rule=Definition(Request.DefinitionId,Error); if (!Rule) return false;
    TSharedPtr<FJsonObject> DefinitionProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,DefinitionProvenance,Error)) return false;
    FTransaction Transaction(Store,Error); if (!Transaction) return false;
    FOGWorldEvent Source; TSharedPtr<FJsonObject> SourcePayload;
    FOGEntityId Root;
    if (!ReadSource(Store,Request,Tick,Source,SourcePayload,Error) || !RootCause(Store,Source,Tick,Root,Error)) return false;
    FOGEntityId Marker; bool AlreadyApplied=false;
    if (!MarkerAlreadyApplied(Store,*Rule,Request.SubjectId,Root,AlreadyApplied,Marker,Error)) return false;
    if (AlreadyApplied) return Transaction.Commit();
    FOGCharacterAdvancementQualification Qualification;
    if (!QualifyResolved(*Rule,Request,Tick,Qualification,Error)) return false;
    if (!Qualification.bQualified) return Transaction.Commit();
    // Only the actual encounter owner may admit an earned-kit mutation at its
    // settled boundary. Mixed physical/stat/World consequences keep their own authority.
    FOGCharacterKitBoundaryReadiness Boundary;
    if (!ReadAdvancementBoundary(Store,*Rule,Request.SubjectId,Tick,KitBoundary,Boundary,Error)) return false;
    if (!Boundary.bAvailable) { Error=Boundary.Reason; return false; }
    const bool Reserved=Boundary.BattleId.IsValid();
    const bool Live=Reserved && SupportsLiveDevelopment(*Rule);
    const auto Defer=[&]()
    {
        if (!Transaction.Rollback()) return false;
        if (!DeferredBattle)
        { Error=TEXT("This change needs a different body, action or Rank boundary before it can take effect."); return false; }
        Error.Reset(); *DeferredBattle=Boundary.BattleId;
        return true;
    };
    FOGCommittedCharacterConstitution PhysicalBefore;
    FOGFoundationCharacterContext Body; Body.EntityId=Request.SubjectId;
    auto BeforeProof=MakeShared<FJsonObject>();
    const bool ExplicitBody=Rule->Operations.ContainsByPredicate([](const auto& Op){
        return Op.Kind==EOGCharacterAdvancementOperation::Constitution ||
            (Op.Kind==EOGCharacterAdvancementOperation::Recovery && Op.InjurySeverityBps>=0);});
    bool ProjectBody=Live;
    if (!Live && !OGAdvancementAnatomy::HasProjection(Store,Request.SubjectId,ProjectBody,Error)) return false;
    // A skill, Class or Factor can also enable an anatomical claim. Project
    // the same installed source, not a hard-coded list of physical techniques.
    bool Inspected=false;
    if (Live || (ProjectBody && Reserved && Boundary.InspectDevelopment))
    {
        if (!Boundary.InspectDevelopment(*Rule,*BeforeProof,Inspected,Error)) return false;
        if (Live && !Inspected) return Defer();
    }
    if (ProjectBody)
    {
        if (!FOGCharacterConstitutionQuery::ResolveInActionTransaction(Store,Body,Host,PhysicalBefore,Error,Tick)) return false;
        bool Supported=false;
        if (!OGAdvancementAnatomy::Describe(Store,Request.SubjectId,Tick,PhysicalBefore,*BeforeProof,Supported,Error))
            return false;
    }
    if (!Spend(Store,Request.ActorId,Rule->Costs,Tick,Error)) return false;
    TSharedPtr<FJsonObject> Evidence;
    if (!Read(Qualification.EvidenceJson,Evidence,Error)) return false;
    auto Qualified=SerializeRequest(Request); Qualified->SetObjectField(TEXT("qualification"),Evidence);
    Qualified->SetObjectField(TEXT("definition_provenance"),DefinitionProvenance);
    Qualified->SetStringField(TEXT("root_cause_event_id"),Root.ToString());
    if (!OGQualifiedVitality::Capture(Store,*Rule,Request,*Qualified,Error)) return false;
    const auto QualificationId=StableId(TEXT("character_advancement_qualification"),Request.RequestId.ToString());
    if (!Emit(Store,QualificationId,TEXT("character.advancement_qualified"),Request.SubjectId,Tick,Qualified,
        {Request.ActorId,Request.SourceEventId,Root},Error)) return false;
    auto Result=SerializeRequest(Request); Result->SetObjectField(TEXT("request"),SerializeRequest(Request));
    Result->SetStringField(TEXT("root_cause_event_id"),Root.ToString());
    Result->SetStringField(TEXT("qualification_receipt_id"),QualificationId.ToString());
    Result->SetObjectField(TEXT("definition_provenance"),DefinitionProvenance);
    if (Qualified->HasField(TEXT("health_terms"))) Result->SetStringField(TEXT("recovery_schema"),OGQualifiedVitality::Schema);
    TArray<TSharedPtr<FJsonValue>> Outcomes;
    FOGCharacterProgressionService Progression(Store,Host);
    for (int32 Index=0;Index<Rule->Operations.Num();++Index)
    {
        const auto& Op=Rule->Operations[Index]; auto Outcome=MakeShared<FJsonObject>();
        Outcome->SetStringField(TEXT("id"),Op.Id.ToString()); Outcome->SetStringField(TEXT("state"),Op.ResultState.ToString());
        const auto OperationReceipt=StableId(TEXT("character_advancement_operation"),Request.RequestId.ToString()+TEXT(":")+LexToString(Index));
        Outcome->SetStringField(TEXT("operation_id"),OperationReceipt.ToString());
        if (Op.Kind==EOGCharacterAdvancementOperation::Skill)
        {
            TArray<FOGEntitySkillRecord> Skills;
            if (!Store.ListEntitySkills(Request.SubjectId,Skills,Error)) return false;
            const auto* Previous=Skills.FindByPredicate([&](const auto& S){return S.SkillId==Op.Id;});
            if ((Op.bRequireExisting && !Previous) || (!Op.RequiredState.IsNone() && (!Previous || Previous->CurrentState!=Op.RequiredState)))
            { Error=TEXT("The skill operation's actual source state does not match its authored transition."); return false; }
            for (const auto& Input:Op.InputSkills) if (!SkillInput(Store,Skills,Input,Tick,Error)) return false;
            FOGEntitySkillRecord Next=Previous?*Previous:FOGEntitySkillRecord();
            Next.OwnerEntityId=Request.SubjectId; Next.SkillId=Op.Id;
            if (!Previous) Next.LearnedWorldTick=Tick;
            Next.CurrentState=Op.ResultState;
            TSharedPtr<FJsonObject> State;
            if (!MergeState(Previous?Previous->DevelopmentStateJson:FString(),Op.StatePatchJson,State,Error)) return false;
            auto PracticeValues=Child(State,TEXT("practice"));
            for (const auto& Grant:Op.PracticeGrants)
            {
                FOGLargeNumber Before,After;
                if (!Practice(State,Grant.Key,Before,Error) || !FOGLargeNumber::TryAccumulate(Before,Grant.Value,After))
                { if (Error.IsEmpty()) Error=TEXT("The actual practice increment cannot be retained exactly."); return false; }
                PracticeValues->SetStringField(Grant.Key.ToString(),After.ToExactString());
            }
            if (Op.NativeDefinition.Id.IsValid())
            {
                auto Integration=MakeShared<FJsonObject>(); Integration->SetStringField(TEXT("role"),Op.NativeRole.ToString());
                Integration->SetStringField(TEXT("definition_system"),Op.NativeDefinition.System.ToString());
                Integration->SetStringField(TEXT("definition_id"),Op.NativeDefinition.Id.ToString());
                Integration->SetNumberField(TEXT("minimum_version"),Op.NativeDefinition.MinimumVersion);
                Integration->SetStringField(TEXT("required_skill_state"),Op.ResultState.ToString());
                Integration->SetBoolField(TEXT("selected"),Op.bSelectForKit);
                Integration->SetBoolField(TEXT("owner_selection_allowed"),Op.bAllowOwnerSelection);
                Integration->SetStringField(TEXT("source_definition_id"),Rule->DefinitionId.ToString());
                Integration->SetStringField(TEXT("source_receipt_id"),Request.RequestId.ToString());
                TArray<TSharedPtr<FJsonValue>> Resources;
                for (const auto& Resource:Op.NativeResources)
                {
                    auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("system"),Resource.System.ToString());
                    Row->SetStringField(TEXT("id"),Resource.Id.ToString()); Row->SetNumberField(TEXT("minimum_version"),Resource.MinimumVersion);
                    Resources.Add(MakeShared<FJsonValueObject>(Row));
                }
                Integration->SetArrayField(TEXT("resources"),Resources);
                if (Op.ReplacesSkillId.IsValid()) Integration->SetStringField(TEXT("replaces_skill_id"),Op.ReplacesSkillId.ToString());
                State->SetObjectField(TEXT("native_integration"),Integration); Outcome->SetObjectField(TEXT("native_integration"),Integration);
                State->RemoveField(TEXT("native_selection"));
                State->SetBoolField(TEXT("native_integration_suspended"),false);
            }
            else if (Previous && Previous->CurrentState!=Op.ResultState)
                State->SetBoolField(TEXT("native_integration_suspended"),true);
            RecordProvenance(State,Rule->DefinitionId,Request.SourceEventId,Request.RequestId,Tick);
            Next.DevelopmentStateJson=Write(State);
            FOGSkillProvenanceRecord Proof; Proof.OwnerEntityId=Request.SubjectId; Proof.SkillId=Op.Id;
            Proof.SourceKind=TEXT("canonical_development"); Proof.SourceContentOrEntityId=QualificationId.ToString(); Proof.SourceWorldTick=Tick;
            TArray<FOGSkillProvenanceRecord> Provenance; Provenance.Add(Proof);
            for (const auto& Input:Op.InputSkills)
            {
                auto InputProof=Proof; InputProof.SourceKind=TEXT("skill_synthesis");
                InputProof.SourceContentOrEntityId=Input.ToString()+TEXT("@")+QualificationId.ToString(); Provenance.Add(InputProof);
            }
            if (!Progression.LearnSkill(Next,Provenance,Error)) return false;
            Outcome->SetStringField(TEXT("kind"),TEXT("skill")); Outcome->SetStringField(TEXT("skill_id"),Op.Id.ToString());
            Outcome->SetObjectField(TEXT("practice"),PracticeValues);
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::SkillInvention)
        {
            FOGContentId SkillId; TSharedPtr<FJsonObject> Proof;
            if (!FOGCharacterSkillSynthesisService::Apply(Store,Host,Request,Op,QualificationId,OperationReceipt,Tick,SkillId,Proof,Error)) return false;
            Outcome->SetStringField(TEXT("kind"),TEXT("skill_invention")); Outcome->SetStringField(TEXT("skill_id"),SkillId.ToString());
            Outcome->SetObjectField(TEXT("invention"),Proof);
            auto Receipt=SerializeRequest(Request); Receipt->SetStringField(TEXT("source_event_id"),QualificationId.ToString());
            Receipt->SetStringField(TEXT("root_cause_event_id"),Root.ToString());
            TArray<TSharedPtr<FJsonValue>> Operations; Operations.Add(MakeShared<FJsonValueObject>(Outcome)); Receipt->SetArrayField(TEXT("operations"),Operations);
            if (!Emit(Store,OperationReceipt,TEXT("character.advancement_applied"),Request.SubjectId,Tick,Receipt,
                {Request.ActorId,Request.SourceEventId,QualificationId,Root},Error)) return false;
            if (Op.bSelectForKit)
            {
                bool HasCopy=false; FOGCharacterManifestationRecord Copy;
                if (!Store.TryReadCharacterManifestation(Request.SubjectId,HasCopy,Copy,Error)) return false;
                FOGCharacterEffectiveKitProjection Kit;
                if (HasCopy && !FOGCharacterEffectiveKit::Resolve(Store,Request.SubjectId,Copy.IdentityId,Copy.ActiveVersionId,Tick,Host,Kit,Error)) return false;
            }
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::Factor)
        {
            bool SourcesSatisfied=false; FString SourceReason; TArray<FResolvedFactorSource> Donors;
            if (!ResolveFactorSources(Store,Host,Request,Source,SourcePayload,Op,SourcesSatisfied,Donors,SourceReason,Error)) return false;
            if (!SourcesSatisfied) { Error=SourceReason; return false; }
            TArray<FOGFactorInstanceRecord> Factors;
            if (!Store.ListFactorInstancesByOwner(Request.SubjectId,Factors,Error)) return false;
            FOGFactorInstanceRecord Next; bool Found=false;
            const auto Selected=Op.InputSelection.IsNone()?FOGEntityId():Request.Selections.FindRef(Op.InputSelection);
            if (!Op.InputSelection.IsNone() && !Selected.IsValid())
            { Error=TEXT("This Factor operation requires its exact authored input selection."); return false; }
            if (!SelectFactor(Factors,Op.Id,Op.SubstanceId,Selected,Found,Next,Error)) return false;
            if (Found && !FactorCurrent(Next,Tick,Error)) return false;
            if (Op.bRequireExisting && !Found) { Error=TEXT("Factor development requires the actual existing constituent."); return false; }
            if (!Found)
            {
                if (Op.ResultPurityBps<0 || Op.ResultMaturityBps<0 || Op.ResultCompletenessBps<0)
                { Error=TEXT("New Factor substance requires its authored original purity, maturity and completeness."); return false; }
                Next.FactorInstanceId=StableId(TEXT("qualified_factor"),OperationReceipt.ToString());
                Next.OwnerEntityId=Request.SubjectId; Next.FactorId=Op.Id; Next.AcquiredWorldTick=Tick;
                Next.SourceEntityId=Donors.IsEmpty()?Source.PrimaryEntity:Donors[0].Factor.OwnerEntityId;
            }
            TSharedPtr<FJsonObject> State;
            if (!MergeState(Next.StateJson,Op.StatePatchJson,State,Error)) return false;
            State->SetStringField(TEXT("substance_id"),Op.SubstanceId.ToString());
            State->SetStringField(TEXT("development_receipt_id"),OperationReceipt.ToString());
            PutInteger(State,TEXT("development_observed_world_tick_exact"),Tick);
            RecordProvenance(State,Rule->DefinitionId,Request.SourceEventId,Request.RequestId,Tick);
            if (Op.ResultPurityBps>=0) Next.PurityBps=Op.ResultPurityBps;
            if (Op.ResultMaturityBps>=0) Next.MaturityBps=Op.ResultMaturityBps;
            if (Op.ResultCompletenessBps>=0) Next.CompletenessBps=Op.ResultCompletenessBps;
            if (Op.ResultExpressionBps>=0) Next.ExpressionWeightBps=Op.ResultExpressionBps;
            TArray<FOGFactorLineageRecord> Parents; TSet<FOGEntityId> UniqueParents;
            TArray<TSharedPtr<FJsonValue>> Contributions; const TArray<TSharedPtr<FJsonValue>>* PreviousContributions=nullptr;
            if (State->TryGetArrayField(TEXT("factor_lineage_contributions"),PreviousContributions)) Contributions=*PreviousContributions;
            const auto AddParent=[&](const FOGFactorInstanceRecord& Parent,FName Relation,const TSharedPtr<FJsonObject>& Snapshot)
            {
                if (Parent.FactorInstanceId==Next.FactorInstanceId || UniqueParents.Contains(Parent.FactorInstanceId))
                { Error=TEXT("Factor incorporation cannot count itself or one donor constituent twice."); return false; }
                UniqueParents.Add(Parent.FactorInstanceId);
                FOGFactorLineageRecord Edge; Edge.ChildFactorInstanceId=Next.FactorInstanceId;
                Edge.ParentFactorInstanceId=Parent.FactorInstanceId; Edge.RelationKind=Relation; Edge.Ordinal=Parents.Num(); Parents.Add(Edge);
                auto Contribution=MakeShared<FJsonObject>(); Contribution->SetStringField(TEXT("parent_factor_instance_id"),Parent.FactorInstanceId.ToString());
                Contribution->SetStringField(TEXT("parent_owner_id"),Parent.OwnerEntityId.ToString()); Contribution->SetStringField(TEXT("parent_factor_id"),Parent.FactorId.ToString());
                Contribution->SetStringField(TEXT("relation_kind"),Relation.ToString()); Contribution->SetBoolField(TEXT("ancestral"),!Found);
                PutInteger(Contribution,TEXT("integration_world_tick"),Tick);
                Contribution->SetStringField(TEXT("source_event_id"),Request.SourceEventId.ToString());
                Contribution->SetStringField(TEXT("qualification_receipt_id"),QualificationId.ToString());
                Contribution->SetStringField(TEXT("receipt_id"),OperationReceipt.ToString()); Contribution->SetObjectField(TEXT("source_snapshot"),Snapshot);
                Contributions.Add(MakeShared<FJsonValueObject>(Contribution)); return true;
            };
            for (const auto& ParentId:Op.ParentFactors)
            {
                bool ParentFound=false; FOGFactorInstanceRecord Parent;
                if (!SelectFactor(Factors,ParentId,{},Request.Selections.FindRef(FName(*ParentId.ToString())),ParentFound,Parent,Error)) return false;
                if (ParentFound && !FactorCurrent(Parent,Tick,Error)) return false;
                if (!ParentFound) { Error=TEXT("Factor fusion is missing an actual parent substance."); return false; }
                auto Snapshot=MakeShared<FJsonObject>(); Snapshot->SetStringField(TEXT("parent_factor_instance_id"),Parent.FactorInstanceId.ToString());
                Snapshot->SetNumberField(TEXT("purity_bps"),Parent.PurityBps); Snapshot->SetNumberField(TEXT("maturity_bps"),Parent.MaturityBps);
                Snapshot->SetNumberField(TEXT("completeness_bps"),Parent.CompletenessBps); PutInteger(Snapshot,TEXT("acquired_world_tick"),Parent.AcquiredWorldTick);
                if (!AddParent(Parent,Op.LineageRelation,Snapshot)) return false;
            }
            for (const auto& Donor:Donors)
                if (!AddParent(Donor.Factor,Donor.RelationKind,Donor.Evidence)) return false;
            State->SetArrayField(TEXT("factor_lineage_contributions"),Contributions);
            Next.StateJson=Write(State);
            if (!FOGFactorService(Store).ApplyQualifiedDevelopment(Next,Parents,QualificationId,OperationReceipt,Tick,Error)) return false;
            TArray<TSharedPtr<FJsonValue>> Dispositions;
            for (const auto& Donor:Donors)
            {
                if (!Donor.DispositionReceipt.IsValid()) continue;
                if (!FOGFactorService(Store).CommitQualifiedContribution(Request,Donor,QualificationId,
                    OperationReceipt,Next.FactorInstanceId,Tick,Error)) return false;
                Dispositions.Add(MakeShared<FJsonValueString>(Donor.DispositionReceipt.ToString()));
            }
            if (!Dispositions.IsEmpty()) Outcome->SetArrayField(TEXT("donor_dispositions"),MoveTemp(Dispositions));
            Outcome->SetStringField(TEXT("kind"),TEXT("factor")); Outcome->SetStringField(TEXT("instance_id"),Next.FactorInstanceId.ToString());
            Outcome->SetStringField(TEXT("substance_id"),Op.SubstanceId.ToString());
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::Class)
        {
            bool Found=false; FOGEntityClassRecord Next;
            if (!Store.TryReadEntityClass(Request.SubjectId,Op.Id,Found,Next,Error)) return false;
            if (Found && (Next.RecognizedWorldTick<0 || Next.UpdatedWorldTick<Next.RecognizedWorldTick || Next.UpdatedWorldTick>Tick))
            { Error=TEXT("This class cannot develop before its actual mastery observation."); return false; }
            if ((Op.bRequireExisting && !Found) || (!Op.RequiredState.IsNone() && (!Found || Next.AttainedTier!=Op.RequiredState)))
            { Error=TEXT("Class development does not match its actual attained mastery."); return false; }
            TSharedPtr<FJsonObject> State;
            if (!MergeState(Next.StateJson,Op.StatePatchJson,State,Error)) return false;
            RecordProvenance(State,Rule->DefinitionId,Request.SourceEventId,Request.RequestId,Tick);
            Next.OwnerEntityId=Request.SubjectId; Next.ClassId=Op.Id;
            if (!Found) Next.RecognizedWorldTick=Tick;
            Next.UpdatedWorldTick=Tick; Next.AttainedTier=Op.ResultState;
            if (!Op.ExpressionState.IsNone()) Next.CurrentExpressionState=Op.ExpressionState;
            Next.StateJson=Write(State);
            if (!FOGClassRecognitionService(Store).RecognizeClass(Next,Error)) return false;
            Outcome->SetStringField(TEXT("kind"),TEXT("class")); Outcome->SetStringField(TEXT("expression"),Next.CurrentExpressionState.ToString());
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::GrandAppointment)
        {
            TSharedPtr<FJsonObject> Mandate;
            if (!DevelopmentObject(Op.StatePatchJson,Mandate,Error)) return false;
            RecordProvenance(Mandate,Rule->DefinitionId,Request.SourceEventId,Request.RequestId,Tick);
            Mandate->SetStringField(TEXT("qualification_receipt_id"),QualificationId.ToString());
            FOGClassRecognitionService Classes(Store);
            if (!Op.GrandPreviousBearerPath.IsEmpty())
            {
                FOGEntityId Incumbent,ExpectedMandate,Vacancy,Appointment;
                if (!SourceEntityAtPath(SourcePayload,Op.GrandPreviousBearerPath,Incumbent) ||
                    !SourceEntityAtPath(SourcePayload,Op.GrandPreviousMandateReceiptPath,ExpectedMandate) ||
                    Incumbent==Request.SubjectId || !Mentions(Source,Incumbent))
                { Error=TEXT("The actual succession cause does not identify its competing incumbent and exact retained mandate."); return false; }
                bool Outside=false;
                if (!FOGCombatVitalityService(Store).IsOutsideCommittedEncounter(Incumbent,Outside,Error)) return false;
                if (!Outside)
                { Error=TEXT("The predecessor's committed combat projection must settle before independent Grand succession."); return false; }
                if (!Classes.SettleQualifiedSuccession(Op.Id,Request.SubjectId,Incumbent,ExpectedMandate,Source.EventId,
                    QualificationId,Op.GrandSuccessionReason,Tick,Write(Mandate),Vacancy,Appointment,Error)) return false;
                Outcome->SetStringField(TEXT("kind"),TEXT("grand_succession"));
                Outcome->SetStringField(TEXT("previous_bearer_id"),Incumbent.ToString());
                Outcome->SetStringField(TEXT("previous_mandate_receipt_id"),ExpectedMandate.ToString());
                Outcome->SetStringField(TEXT("vacancy_receipt_id"),Vacancy.ToString());
                Outcome->SetStringField(TEXT("appointment_receipt_id"),Appointment.ToString());
            }
            else
            {
                if (!Classes.AppointGrandSeat(Op.Id,Request.SubjectId,Tick,Write(Mandate),Error)) return false;
                Outcome->SetStringField(TEXT("kind"),TEXT("grand_appointment"));
            }
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::GrandVacancy)
        {
            bool Found=false; FOGGrandClassSeatRecord Seat;
            if (!Store.TryReadGrandClassSeat(Op.Id,Found,Seat,Error)) return false;
            if (!Found || Seat.BearerEntityId!=Request.SubjectId)
            { Error=TEXT("Grand vacancy must name the actual current bearer, not another candidate."); return false; }
            if (!FOGClassRecognitionService(Store).VacateGrandSeat(Op.Id,Tick,Op.ResultState,Error)) return false;
            Outcome->SetStringField(TEXT("kind"),TEXT("grand_vacancy"));
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::RankDevelopment || Op.Kind==EOGCharacterAdvancementOperation::RankBreakthrough ||
            Op.Kind==EOGCharacterAdvancementOperation::EffectiveRank || Op.Kind==EOGCharacterAdvancementOperation::RestoreEffectiveRank)
        {
            bool Found=false; FOGEntityRankStateRecord Next;
            if (!Store.TryReadEntityRankState(Request.SubjectId,Found,Next,Error)) return false;
            if (Found && !FOGRankService::ValidateObservationTick(Next,Tick,Error)) return false;
            if (!Found && Op.Kind!=EOGCharacterAdvancementOperation::RankDevelopment)
            { Error=TEXT("A breakthrough or effective-rank change requires actual attained Rank."); return false; }
            if (Op.SecondaryId.IsValid() && (!Found || Next.AttainedRankId!=Op.SecondaryId))
            { Error=TEXT("This Rank transition has a different actual source Rank."); return false; }
            if (Op.Kind==EOGCharacterAdvancementOperation::RestoreEffectiveRank)
            { Next.EffectiveRankId={}; Next.EffectiveLevel=0; }
            else
            {
                auto* Library=UOGDefinitionLibrary::Get();
                auto* Ranks=Library?Cast<UOGEncounterRankDefinition>(Library->Resolve(Op.RankRules.System,Op.RankRules.Id)):nullptr;
                if (!Ranks || !Ranks->ValidateDefinition(Error)) { if (Error.IsEmpty()) Error=TEXT("The shared authored Rank ordering is unavailable."); return false; }
                const int32 ResultRank=Ranks->Rules.OrderedRanks.IndexOfByKey(Op.Id);
                const int32 PreviousRank=Ranks->Rules.OrderedRanks.IndexOfByKey(Next.AttainedRankId);
                if (ResultRank==INDEX_NONE || (Found && PreviousRank==INDEX_NONE))
                { Error=TEXT("Rank progression cannot infer unknown identities from their names."); return false; }
                if (Op.Kind==EOGCharacterAdvancementOperation::RankDevelopment && Found &&
                    (ResultRank!=PreviousRank || Op.ResultLevel<Next.AttainedLevel))
                { Error=TEXT("Same-Rank development cannot replace a breakthrough or erase attained development."); return false; }
                if (Op.Kind==EOGCharacterAdvancementOperation::RankBreakthrough &&
                    ((!Op.bExceptionalRankTransition && (Next.AttainedLevel!=100 || ResultRank!=PreviousRank+1)) || ResultRank<=PreviousRank))
                { Error=TEXT("An ordinary Rank breakthrough requires Level 100 and the next authored qualitative Rank."); return false; }
                if (Op.Kind==EOGCharacterAdvancementOperation::EffectiveRank)
                { Next.EffectiveRankId=Op.Id; Next.EffectiveLevel=Op.ResultLevel; }
                else
                {
                    Next.AttainedRankId=Op.Id; Next.AttainedLevel=Op.ResultLevel;
                    const int32 Peak=Ranks->Rules.OrderedRanks.IndexOfByKey(Next.PeakRankId);
                    if (!Found || Peak<ResultRank || (Peak==ResultRank && Next.PeakLevel<Op.ResultLevel))
                    { Next.PeakRankId=Op.Id; Next.PeakLevel=Op.ResultLevel; }
                }
            }
            TSharedPtr<FJsonObject> State;
            if (!MergeState(Next.StateJson,Op.StatePatchJson,State,Error)) return false;
            RecordProvenance(State,Rule->DefinitionId,Request.SourceEventId,Request.RequestId,Tick);
            Next.EntityId=Request.SubjectId; Next.UpdatedWorldTick=Tick; Next.StateJson=Write(State);
            if (!FOGRankService(Store).SetRankState(Next,Error)) return false;
            bool HasCopy=false; FOGCharacterManifestationRecord Copy;
            if (!Store.TryReadCharacterManifestation(Request.SubjectId,HasCopy,Copy,Error)) return false;
            if (HasCopy && Copy.Level!=Next.AttainedLevel)
            {
                Copy.Level=Next.AttainedLevel;
                if (!Store.UpsertCharacterManifestation(Copy,Tick,Error)) return false;
            }
            Outcome->SetStringField(TEXT("kind"),Op.Kind==EOGCharacterAdvancementOperation::RankBreakthrough?TEXT("rank_breakthrough"):TEXT("rank"));
            Outcome->SetStringField(TEXT("attained_rank"),Next.AttainedRankId.ToString()); Outcome->SetNumberField(TEXT("attained_level"),Next.AttainedLevel);
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::Route)
        {
            TArray<FOGManifestationRouteNodeRecord> Nodes;
            if (!Store.ListManifestationRouteNodes(Request.SubjectId,Nodes,Error)) return false;
            const auto* Prior=Nodes.FindByPredicate([&](const auto& N){return N.RouteId==Op.Id && N.NodeId==Op.SecondaryId;});
            if (Prior && !FOGCharacterProgressionService::ValidateCurrentRouteAt(*Prior,Tick,Error)) return false;
            if (!Op.RequiredState.IsNone() && (!Prior || Prior->State!=Op.RequiredState))
            { Error=TEXT("This route transition requires its actual source node state."); return false; }
            auto Next=Prior?*Prior:FOGManifestationRouteNodeRecord(); TSharedPtr<FJsonObject> State;
            if (!MergeState(Next.StateJson,Op.StatePatchJson,State,Error)) return false;
            RecordProvenance(State,Rule->DefinitionId,Request.SourceEventId,Request.RequestId,Tick);
            Next.ManifestationId=Request.SubjectId; Next.RouteId=Op.Id; Next.NodeId=Op.SecondaryId; Next.State=Op.ResultState;
            if (!Next.bHasEnteredWorldTick) { Next.bHasEnteredWorldTick=true; Next.EnteredWorldTick=Tick; }
            if (Op.ResultState==TEXT("completed") && !Next.bHasCompletedWorldTick) { Next.bHasCompletedWorldTick=true; Next.CompletedWorldTick=Tick; }
            Next.StateJson=Write(State);
            if (!Progression.SetRouteNode(Next,Tick,Error)) return false;
            Outcome->SetStringField(TEXT("kind"),TEXT("route")); Outcome->SetStringField(TEXT("node_id"),Op.SecondaryId.ToString());
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::Form)
        {
            TArray<FOGManifestationFormRecord> Forms;
            if (!Store.ListManifestationForms(Request.SubjectId,Forms,Error)) return false;
            const auto* Prior=Forms.FindByPredicate([&](const auto& F){return F.FormId==Op.Id;});
            if (Prior && !FOGCharacterProgressionService::ValidateCurrentFormAt(*Prior,Tick,Error)) return false;
            if (!Op.RequiredState.IsNone() && (!Prior || Prior->State!=Op.RequiredState))
            { Error=TEXT("This form development requires its actual source form state."); return false; }
            auto Next=Prior?*Prior:FOGManifestationFormRecord(); TSharedPtr<FJsonObject> State;
            if (!MergeState(Next.StateJson,Op.StatePatchJson,State,Error)) return false;
            RecordProvenance(State,Rule->DefinitionId,Request.SourceEventId,Request.RequestId,Tick);
            Next.ManifestationId=Request.SubjectId; Next.FormId=Op.Id; Next.State=Op.ResultState;
            if (!Prior) Next.UnlockedWorldTick=Tick;
            Next.StateJson=Write(State);
            if (!Progression.UnlockOrUpdateForm(Next,Tick,Error)) return false;
            Outcome->SetStringField(TEXT("kind"),TEXT("form"));
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::Reinforcement)
        {
            bool Found=false; FOGManifestationReinforcementRecord Next;
            if (!Store.TryReadManifestationReinforcement(Request.SubjectId,Found,Next,Error)) return false;
            if (!Op.RequiredState.IsNone() && (!Found || Next.ReinforcementState!=Op.RequiredState))
            { Error=TEXT("Reinforcement requires the actual previous character-specific endpoint."); return false; }
            TSharedPtr<FJsonObject> State;
            if (!MergeState(Next.StateJson,Op.StatePatchJson,State,Error)) return false;
            RecordProvenance(State,Rule->DefinitionId,Request.SourceEventId,Request.RequestId,Tick);
            Next.ManifestationId=Request.SubjectId; Next.ReinforcementState=Op.ResultState;
            Next.bMaxReinforced=Op.bCompleteReinforcement; Next.UpdatedWorldTick=Tick; Next.StateJson=Write(State);
            if (!Progression.SetReinforcement(Next,Error)) return false;
            Outcome->SetStringField(TEXT("kind"),TEXT("reinforcement")); Outcome->SetBoolField(TEXT("complete"),Next.bMaxReinforced);
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::Transcendence)
        {
            FOGEntityTranscendenceStateRecord Next; Next.EntityId=Request.SubjectId; Next.GradeId=Op.Id;
            Next.BreakthroughWorldTick=Tick; Next.QualificationSnapshotJson=Qualification.EvidenceJson;
            auto Proof=MakeShared<FJsonObject>(); Proof->SetStringField(TEXT("qualification_receipt_id"),QualificationId.ToString());
            Proof->SetStringField(TEXT("definition_id"),Rule->DefinitionId.ToString()); Proof->SetStringField(TEXT("source_event_id"),Request.SourceEventId.ToString());
            Proof->SetObjectField(TEXT("definition_provenance"),DefinitionProvenance); Next.ProofProvenanceJson=Write(Proof);
            Next.StateJson=Op.StatePatchJson;
            if (!FOGHigherOrderProgressionService(Store,Host).CommitValidatedTranscendence(Next,Error)) return false;
            Outcome->SetStringField(TEXT("kind"),TEXT("transcendence")); Outcome->SetStringField(TEXT("grade_id"),Op.Id.ToString());
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::PersonalWorld || Op.Kind==EOGCharacterAdvancementOperation::WorldFantasm)
        {
            TSharedPtr<FJsonObject> Composition;
            if (Op.Kind==EOGCharacterAdvancementOperation::PersonalWorld)
            {
                if (!FOGPersonalWorldSynthesisService::Apply(Store,Host,Request,Op.NativeDefinition.Id,
                    QualificationId,OperationReceipt,Tick,Composition,Error)) return false;
                Outcome->SetStringField(TEXT("kind"),TEXT("personal_world"));
            }
            else
            {
                if (!FOGPersonalWorldSynthesisService::ApplyFantasm(Store,Host,Request,Op.Id,Op.NativeDefinition.Id,Op.StatePatchJson,
                    QualificationId,OperationReceipt,Tick,Composition,Error)) return false;
                Outcome->SetStringField(TEXT("kind"),TEXT("world_fantasm"));
                Outcome->SetStringField(TEXT("expression_profile_id"),Op.NativeDefinition.Id.ToString());
            }
            Outcome->SetObjectField(TEXT("composition"),Composition);
            // Both native battle opening and subsequent constitution operations
            // consume the exact committed expression within this transaction.
            auto Receipt=SerializeRequest(Request); Receipt->SetStringField(TEXT("source_event_id"),QualificationId.ToString());
            Receipt->SetStringField(TEXT("root_cause_event_id"),Root.ToString());
            TArray<TSharedPtr<FJsonValue>> PersonalOperations; PersonalOperations.Add(MakeShared<FJsonValueObject>(Outcome));
            Receipt->SetArrayField(TEXT("operations"),PersonalOperations);
            if (!Emit(Store,OperationReceipt,TEXT("character.advancement_applied"),Request.SubjectId,Tick,Receipt,
                {Request.ActorId,QualificationId,Root},Error)) return false;
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::Constitution)
        {
            FOGFoundationCharacterContext Context; Context.EntityId=Request.SubjectId;
            FOGCommittedCharacterConstitution Before;
            if (!FOGCharacterConstitutionQuery::ResolveInActionTransaction(Store,Context,Host,Before,Error,Tick)) return false;
            if (!Before.bHasConstitution || Before.DefinitionId!=Op.NativeDefinition.Id)
            { Error=TEXT("The mutation must operate on this individual's actual installed constitution."); return false; }
            auto* Library=UOGDefinitionLibrary::Get();
            auto* Constitution=Library?Cast<UOGCharacterConstitutionDefinition>(Library->Resolve(TEXT("constitution"),Before.DefinitionId)):nullptr;
            if (!Constitution || !Constitution->ValidateDefinition(Error)) return false;
            const TSet<FName> ProtectedFields={TEXT("identity_id"),TEXT("character_identity_id"),TEXT("version_id"),TEXT("character_version_id"),
                TEXT("active_version_id"),TEXT("owner_id"),TEXT("owning_ruler_id"),TEXT("manifestation_id"),TEXT("system_binding_id"),
                TEXT("combat_reward_life_id"),TEXT("native_combat_vitality"),TEXT("injury_state"),TEXT("injury_severity_bps"),
                TEXT("physical_development"),TEXT("foundation_changes"),TEXT("foundation_presentation"),TEXT("system_bindings")};
            for (const auto& Change:Op.ConstitutionStateChanges)
            {
                bool Declared=false;
                for (const auto& Claim:Constitution->Claims)
                    for (const auto& Condition:Claim.Conditions)
                        Declared|=Condition.Kind==EOGConstitutionConditionKind::EntityState && Condition.EntityField==Change.Key &&
                            Condition.ExpectedValue.Equals(Change.Value,ESearchCase::CaseSensitive);
                if (Change.Key.IsNone() || ProtectedFields.Contains(Change.Key) || !Declared)
                { Error=TEXT("A physical mutation may only write exact state values declared by its existing constitution claims."); return false; }
            }
            bool Found=false; FName Kind; FString Json; int64 Revision=0;
            if (!Store.TryReadEntity(Request.SubjectId,Found,Kind,Json,Revision,Error) || !Found) return false;
            TSharedPtr<FJsonObject> Entity;
            if (!DevelopmentObject(Json,Entity,Error)) return false;
            auto Changes=MakeShared<FJsonObject>();
            for (const auto& Change:Op.ConstitutionStateChanges)
            { Entity->SetStringField(Change.Key.ToString(),Change.Value); Changes->SetStringField(Change.Key.ToString(),Change.Value); }
            auto Physical=Child(Entity,TEXT("physical_development"));
            RecordProvenance(Physical,Rule->DefinitionId,Request.SourceEventId,Request.RequestId,Tick);
            PutInteger(Physical,TEXT("observed_world_tick_exact"),Tick);
            if (!Store.UpsertEntity(Request.SubjectId,Kind,Tick,Write(Entity),Error)) return false;
            FOGCommittedCharacterConstitution After;
            if (!FOGCharacterConstitutionQuery::ResolveInActionTransaction(Store,Context,Host,After,Error,Tick) || !After.bHasConstitution) return false;
            auto Project=[](const FOGCharacterConstitutionProjection& P)
            {
                auto O=MakeShared<FJsonObject>(); O->SetStringField(TEXT("body_plan_id"),P.BodyPlanId.ToString());
                TArray<TSharedPtr<FJsonValue>> Parts,Capabilities;
                for (const auto& Part:P.PresentParts) Parts.Add(MakeShared<FJsonValueString>(Part.ToString()));
                for (FName Capability:P.Capabilities) Capabilities.Add(MakeShared<FJsonValueString>(Capability.ToString()));
                O->SetArrayField(TEXT("parts"),Parts); O->SetArrayField(TEXT("capabilities"),Capabilities); return O;
            };
            Outcome->SetStringField(TEXT("kind"),TEXT("constitution")); Outcome->SetObjectField(TEXT("changes"),Changes);
            Outcome->SetObjectField(TEXT("before"),Project(Before.Projection)); Outcome->SetObjectField(TEXT("after"),Project(After.Projection));
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::Recovery)
        {
            if ((!Op.HealthRestoration.IsZero() || Op.HealthRestorationBps>0) &&
                !FOGCombatVitalityService(Store).CommitQualifiedRecovery(Request.SubjectId,Op.HealthRestoration,
                    Op.HealthRestorationBps,Op.bPermitResurrection,QualificationId,OperationReceipt,Tick,Error,*Outcome,
                    Live?Boundary.BattleId:FOGEntityId(),Live?Boundary.CombatReceiptId:FOGEntityId())) return false;
            if (Op.InjurySeverityBps>=0)
            {
                FOGFoundationCharacterContext Context; Context.EntityId=Request.SubjectId;
                auto BeforeInjury=MakeShared<FJsonObject>(),AfterInjury=MakeShared<FJsonObject>();
                if (!OGAdvancementAnatomy::ReadInjury(Store,Request.SubjectId,Tick,*BeforeInjury,Error)) return false;
                if (!FOGFoundationCharacterRuntime(Store,Host).SetInjury(Context,Op.InjuryState,Op.InjurySeverityBps,
                    QualificationId,Tick,Error)) return false;
                if (!OGAdvancementAnatomy::ReadInjury(Store,Request.SubjectId,Tick,*AfterInjury,Error)) return false;
                Outcome->SetObjectField(TEXT("injury_before"),BeforeInjury);
                Outcome->SetObjectField(TEXT("injury_after"),AfterInjury);
            }
            Outcome->SetStringField(TEXT("kind"),TEXT("recovery"));
            Outcome->SetStringField(TEXT("health_restoration_exact"),Op.HealthRestoration.ToExactString());
            Outcome->SetNumberField(TEXT("health_restoration_bps"),Op.HealthRestorationBps);
            Outcome->SetStringField(TEXT("injury_state"),Op.InjuryState.ToString()); Outcome->SetNumberField(TEXT("injury_severity_bps"),Op.InjurySeverityBps);
        }
        else { Error=TEXT("This authored developmental operation has no canonical production consumer."); return false; }
        Outcomes.Add(MakeShared<FJsonValueObject>(Outcome));
    }
    bool LinkedPhysical=false;
    FOGCommittedCharacterConstitution PhysicalAfter;
    if (ProjectBody && !FOGCharacterConstitutionQuery::ResolveInActionTransaction(Store,Body,Host,PhysicalAfter,Error,Tick))
        return false;
    const bool Reconstitute=ProjectBody && (OGAdvancementAnatomy::Changed(PhysicalBefore,PhysicalAfter) ||
        (ExplicitBody && PhysicalBefore.bHasConstitution));
    if (Live || Reconstitute)
    {
        FOGCharacterKitBoundaryReadiness Final;
        auto Proof=MakeShared<FJsonObject>(),AfterProof=MakeShared<FJsonObject>();
        if (Reserved)
        {
            if (!ReadAdvancementBoundary(Store,*Rule,Request.SubjectId,Tick,KitBoundary,Final,Error)) return false;
            if (!Final.bAvailable || Final.BattleId!=Boundary.BattleId || Final.CombatReceiptId!=Boundary.CombatReceiptId)
            { Error=TEXT("The encounter changed while settling permanent development."); return false; }
            if (!Inspected || !Final.InspectDevelopment) return Defer();
            bool Compatible=false;
            if (!Final.InspectDevelopment(*Rule,*AfterProof,Compatible,Error)) return false;
            if (!Compatible) return Defer();
            for (const TCHAR* Field:{TEXT("identity_id"),TEXT("version_id"),TEXT("life_id"),TEXT("maximum_hp_exact")})
                if (BeforeProof->GetStringField(Field)!=AfterProof->GetStringField(Field)) return Defer();
            const bool AuthoredRecovery=Rule->Operations.ContainsByPredicate([](const auto& Op){return
                Op.Kind==EOGCharacterAdvancementOperation::Recovery && (!Op.HealthRestoration.IsZero() || Op.HealthRestorationBps>0);});
            FOGLargeNumber HpBefore,HpAfter;
            if (!FOGLargeNumber::TryParseExactString(BeforeProof->GetStringField(TEXT("hp_exact")),HpBefore) ||
                !FOGLargeNumber::TryParseExactString(AfterProof->GetStringField(TEXT("hp_exact")),HpAfter)) return false;
            if (!AuthoredRecovery && (HpBefore!=HpAfter ||
                BeforeProof->GetStringField(TEXT("vitality_receipt"))!=AfterProof->GetStringField(TEXT("vitality_receipt")))) return Defer();
            if (AuthoredRecovery && (HpBefore.GetSign()<=0 || FOGLargeNumber::Compare(HpAfter,HpBefore)<0)) return Defer();
            Proof->SetStringField(TEXT("battle_id"),Boundary.BattleId.ToString());
            Proof->SetStringField(TEXT("combat_receipt_id"),Boundary.CombatReceiptId.ToString());
        }
        bool Supported=false;
        if (!OGAdvancementAnatomy::Describe(Store,Request.SubjectId,Tick,PhysicalAfter,*AfterProof,Supported,Error))
            return false;
        if (!Supported)
        {
            if (Reserved) return Defer();
            Error=TEXT("Move or remove the equipped item before its physical support changes.");
            return false;
        }
        if (Reconstitute)
        {
            auto Native=MakeShared<FJsonObject>();
            auto* Receiver=Final.ResolveDevelopmentReceiver?Final.ResolveDevelopmentReceiver():nullptr;
            if (!UOGCharacterConstitutionReceiver::PrepareDevelopment(Store,Request.SubjectId,Request.RequestId,
                Boundary.BattleId,Receiver,PhysicalBefore,PhysicalAfter,*Native,Error))
            {
                if (Reserved) return Defer();
                if (Error.IsEmpty()) Error=TEXT("The physical source changed during preparation.");
                return false;
            }
            AfterProof->SetObjectField(TEXT("prepared_native_parts"),Native);
            if (!OGAdvancementAnatomy::Link(Store,Request.SubjectId,Request.RequestId,Tick,*Proof,Error)) return false;
            Result->SetStringField(TEXT("physical_transition_id"),Request.RequestId.ToString());
            LinkedPhysical=true;
        }
        Proof->SetObjectField(TEXT("before"),BeforeProof); Proof->SetObjectField(TEXT("after"),AfterProof);
        Result->SetObjectField(Reserved?TEXT("live_development"):TEXT("physical_development"),Proof);
    }
    Result->SetArrayField(TEXT("operations"),Outcomes);
    // The existing consequence executor requires the real producer receipt.
    // It is still inside this action frame and disappears with every mutation
    // if a subsequent authored effect fails.
    if (!Emit(Store,Request.RequestId,TEXT("character.advancement_applied"),Request.SubjectId,Tick,Result,
        {Request.ActorId,Request.SourceEventId,Root,QualificationId},Error)) return false;
    if (Qualified->HasField(TEXT("health_terms")))
    {
        FOGWorldEvent Actual; TSharedPtr<FJsonObject> Retained; bool Present=false;
        if (!Store.TryReadWorldEvent(Request.RequestId,Present,Actual,Error) || !Present ||
            Actual.EventId!=Request.RequestId || Actual.PrimaryEntity!=Request.SubjectId || Actual.WorldTick!=Tick ||
            !Read(Actual.PayloadJson,Retained,Error) || !Retained->HasField(TEXT("recovery_schema")) ||
            !OGQualifiedVitality::Review(Store,Actual,Retained,Error))
        { if (Error.IsEmpty()) Error=TEXT("The development outcome lost its actual recovery witness."); return false; }
    }
    // The effect batch sees post-development capabilities in the same canonical
    // transaction; failed costs, effects or receipts roll every mutation back.
    if (!Rule->Effects.IsEmpty())
    {
        if (!Effects) { Error=TEXT("Development has no canonical executor for its authored mechanical consequences."); return false; }
        auto C=Context(Request,Tick,Result,Host); bool Succeeded=false; FString Reason;
        C.Bindings.Add(TEXT("qualification"),QualificationId);
        if (!Effects(Rule->Effects,C,Request.RequestId,Succeeded,Reason,Error)) return false;
        if (!Succeeded) { Error=Reason.IsEmpty()?TEXT("The actual developmental consequence could not execute."):Reason; return false; }
    }
    if (LinkedPhysical)
    {
        // Check the persisted relation in this same savepoint, after all
        // authored consequences. It must not depend on the caller's JSON.
        bool Found=false; FName Kind; FString State; int64 Revision=0; FOGEntityId Current;
        if (!Store.TryReadEntity(Request.SubjectId,Found,Kind,State,Revision,Error) || !Found ||
            !OGAdvancementAnatomy::VerifyRetained(Store,Request.SubjectId,State,Tick,Current,Error) ||
            Current!=Request.RequestId)
        { if (Error.IsEmpty()) Error=TEXT("The physical transition lost its exact source before settlement."); return false; }
        if (!Rule->Effects.IsEmpty())
        {
            FOGCommittedCharacterConstitution Checked;
            if (!FOGCharacterConstitutionQuery::ResolveInActionTransaction(Store,Body,Host,Checked,Error,Tick))
                return false;
            FJsonObject Snapshot; bool Supported=false;
            if (!OGAdvancementAnatomy::Describe(Store,Request.SubjectId,Tick,Checked,Snapshot,Supported,Error))
                return false;
            if (OGAdvancementAnatomy::Changed(PhysicalAfter,Checked) || !Supported)
            { Error=TEXT("An added consequence needs its own compatible prepared body."); return false; }
        }
    }
    auto Mark=MakeShared<FJsonObject>(); Mark->SetStringField(TEXT("receipt_id"),Request.RequestId.ToString());
    Mark->SetStringField(TEXT("root_cause_event_id"),Root.ToString()); Mark->SetStringField(TEXT("definition_id"),Rule->DefinitionId.ToString());
    if (!Save(Store,Marker,TEXT("character_advancement_application"),Tick,Mark,Error) || !Transaction.Commit()) return false;
    Applied=true; return true;
}
