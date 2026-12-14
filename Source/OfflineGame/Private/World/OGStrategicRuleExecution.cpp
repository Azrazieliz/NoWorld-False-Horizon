#include "World/OGStrategicRuleExecution.h"
#include "Intelligence/OGNarrativeAuthorshipService.h"
#include "Characters/OGCharacterConstitution.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGRankService.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGFixedDayCalendarDefinition.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGProjectService.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGDomainPowerExecution.h"
#include "World/OGCharacterRuleFacts.h"

namespace
{
IOGWorldStore* ScopedStrategicStore=nullptr;
FOGOptionalPackageHost* ScopedStrategicHost=nullptr;
bool bScopedStrategicOffline=false;
bool ParseRule(const FString& Json,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error)) return false;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Out) || !Out)
    { Error=TEXT("Strategic predicate must be an authored JSON object."); return false; }
    return true;
}
TSharedPtr<FJsonValue> AtPath(TSharedPtr<FJsonObject> Object,const FString& Path)
{
    TArray<FString> Parts; Path.ParseIntoArray(Parts,TEXT("."),false);
    TSharedPtr<FJsonValue> Result;
    for (int32 I=0;I<Parts.Num();++I)
    {
        if (!Object || Parts[I].IsEmpty()) return nullptr;
        const auto* Found=Object->Values.Find(Parts[I]);
        if (!Found || !Found->IsValid()) return nullptr;
        Result=*Found;
        if (I+1<Parts.Num())
        {
            if (Result->Type!=EJson::Object) return nullptr;
            Object=Result->AsObject();
        }
    }
    return Result;
}
bool Number(const TSharedPtr<FJsonValue>& Value,FOGLargeNumber& Out)
{
    if (!Value) return false;
    if (Value->Type==EJson::String)
    {
        const FString Text=Value->AsString(); int64 Integer=0;
        if (LexTryParseString(Integer,*Text) && LexToString(Integer)==Text)
            return FOGLargeNumber::TryFromInt64Exact(Integer,Out);
        return FOGLargeNumber::TryParseExactString(Text,Out);
    }
    if (Value->Type==EJson::Number)
    {
        const double N=Value->AsNumber();
        if (!FMath::IsFinite(N) || N < -9007199254740991.0 || N > 9007199254740991.0 || FMath::FloorToDouble(N)!=N) return false;
        return FOGLargeNumber::TryFromInt64Exact(static_cast<int64>(N),Out);
    }
    return false;
}
bool Compare(const TSharedPtr<FJsonValue>& Actual,const TSharedPtr<FJsonValue>& Expected,
    const FString& Op,bool& Result,FString& Error)
{
    Result=false;
    if (Op==TEXT("exists")) { Result=Actual.IsValid() && Actual->Type!=EJson::Null; return true; }
    if (!Expected) { Error=TEXT("Strategic comparison has no authored value."); return false; }
    if (!Actual) return true;
    if (Op==TEXT("contains"))
    {
        if (Actual->Type!=EJson::Array) { Error=TEXT("Strategic contains requires an array fact."); return false; }
        for (const auto& Item:Actual->AsArray())
        { bool Match=false; if (!Compare(Item,Expected,TEXT("eq"),Match,Error)) return false; if (Match) { Result=true; break; } }
        return true;
    }
    FOGLargeNumber A,B;
    const bool Numeric=Number(Actual,A) && Number(Expected,B);
    int32 Order=0; bool Equal=false;
    if (Numeric) { Order=FOGLargeNumber::Compare(A,B); Equal=Order==0; }
    else if (Actual->Type==EJson::String && Expected->Type==EJson::String) Equal=Actual->AsString()==Expected->AsString();
    else if (Actual->Type==EJson::Boolean && Expected->Type==EJson::Boolean) Equal=Actual->AsBool()==Expected->AsBool();
    else if (Actual->Type==EJson::Null && Expected->Type==EJson::Null) Equal=true;
    if (Op==TEXT("eq")) { Result=Equal; return true; }
    if (Op==TEXT("ne")) { Result=!Equal; return true; }
    if (!Numeric) { Error=TEXT("Ordered strategic comparisons require exact numeric values, never lexical Rank order."); return false; }
    if (Op==TEXT("gt")) Result=Order>0;
    else if (Op==TEXT("gte")) Result=Order>=0;
    else if (Op==TEXT("lt")) Result=Order<0;
    else if (Op==TEXT("lte")) Result=Order<=0;
    else { Error=TEXT("Unknown strategic comparison operator."); return false; }
    return true;
}
bool ValidateNode(const TSharedPtr<FJsonObject>& P,FString& Error)
{
    if (!P) { Error=TEXT("Strategic predicate is absent."); return false; }
    int32 Forms=0;
    for (const TCHAR* Key:{TEXT("constant"),TEXT("all"),TEXT("any"),TEXT("not"),TEXT("source")}) if (P->HasField(Key)) ++Forms;
    if (Forms!=1) { Error=TEXT("A strategic predicate must select exactly one predicate form."); return false; }
    if (P->HasField(TEXT("constant")))
    { bool B=false; if (P->TryGetBoolField(TEXT("constant"),B)) return true; Error=TEXT("Predicate constant must be boolean."); return false; }
    for (const TCHAR* Key:{TEXT("all"),TEXT("any")}) if (P->HasField(Key))
    {
        const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
        if (!P->TryGetArrayField(Key,Items)) { Error=TEXT("Compound predicate requires an array."); return false; }
        for (const auto& V:*Items) if (!V || V->Type!=EJson::Object || !ValidateNode(V->AsObject(),Error))
        { if (Error.IsEmpty()) Error=TEXT("Compound predicate member must be an object."); return false; }
        return true;
    }
    if (P->HasField(TEXT("not")))
    {
        const TSharedPtr<FJsonObject>* Child=nullptr;
        if (!P->TryGetObjectField(TEXT("not"),Child)) { Error=TEXT("Negated predicate must be an object."); return false; }
        return ValidateNode(*Child,Error);
    }
    FString Source,Op;
    if (!P->TryGetStringField(TEXT("source"),Source)) { Error=TEXT("Predicate source must be named."); return false; }
    const TSet<FString> Sources={TEXT("fact"),TEXT("resource"),TEXT("control"),TEXT("entity"),TEXT("capability"),TEXT("rank"),TEXT("presence"),TEXT("tick"),TEXT("core"),TEXT("concept"),TEXT("project"),TEXT("knowledge"),TEXT("receipt"),TEXT("facility"),TEXT("individual"),TEXT("relationship"),TEXT("memory"),TEXT("language"),TEXT("constitution"),TEXT("skill"),TEXT("class"),TEXT("factor"),TEXT("form"),TEXT("proficiency"),TEXT("equipment"),TEXT("vitality"),TEXT("narrative")};
    if (!Sources.Contains(Source)) { Error=TEXT("Strategic predicate uses an unsupported canonical source."); return false; }
    if (Source==TEXT("narrative"))
    {
        FString Scope,Predicate;
        if (!P->TryGetStringField(TEXT("scope"),Scope) || Scope.IsEmpty() ||
            !P->TryGetStringField(TEXT("id"),Predicate) || Predicate.IsEmpty())
        { Error=TEXT("A canonical narrative predicate needs its exact authored scope and predicate identity."); return false; }
    }
    if (Source==TEXT("control") || Source==TEXT("presence") || Source==TEXT("facility")) return true;
    if (!P->TryGetStringField(TEXT("op"),Op) || (Op!=TEXT("eq") && Op!=TEXT("ne") && Op!=TEXT("gt") && Op!=TEXT("gte") && Op!=TEXT("lt") && Op!=TEXT("lte") && Op!=TEXT("exists") && Op!=TEXT("contains")))
    { Error=TEXT("Strategic predicate requires an explicit supported comparison."); return false; }
    if (Op!=TEXT("exists") && !P->HasField(TEXT("value"))) { Error=TEXT("Strategic comparison requires an authored value."); return false; }
    return true;
}
TSharedPtr<FJsonValue> Exact(int64 N) { return MakeShared<FJsonValueString>(LexToString(N)); }
}

FOGEntityId FOGStrategicRuleExecution::ResolveEntity(const FString& Binding,const FOGStrategicRuleContext& C)
{
    if (Binding==TEXT("actor")) return C.ActorId;
    if (Binding==TEXT("subject") || Binding.IsEmpty()) return C.SubjectId;
    if (Binding==TEXT("target")) return C.TargetId;
    if (Binding==TEXT("location")) return C.LocationId;
    if (Binding==TEXT("territory")) return C.TerritoryId;
    if (const auto* Id=C.Bindings.Find(FName(*Binding))) return *Id;
    FGuid G; return FGuid::Parse(Binding,G)?FOGEntityId(G):FOGEntityId();
}
FOGStrategicDefinitionScope::FOGStrategicDefinitionScope(IOGWorldStore& Store,FOGOptionalPackageHost* Host,TOptional<bool> bOffline)
    :PreviousStore(ScopedStrategicStore),PreviousHost(ScopedStrategicHost),bPreviousOffline(bScopedStrategicOffline)
{
    bScopedStrategicOffline=bOffline.IsSet()?bOffline.GetValue():(PreviousStore==&Store && bPreviousOffline);
    ScopedStrategicStore=&Store; ScopedStrategicHost=Host;
}
FOGStrategicDefinitionScope::~FOGStrategicDefinitionScope()
{ ScopedStrategicStore=PreviousStore; ScopedStrategicHost=PreviousHost; bScopedStrategicOffline=bPreviousOffline; }
bool FOGStrategicRuleExecution::IsOfflineResolution(const IOGWorldStore& Store)
{ return ScopedStrategicStore==&Store && bScopedStrategicOffline; }
bool FOGStrategicRuleExecution::ValidatePredicate(const FString& Json,FString& Error)
{ Error.Reset(); TSharedPtr<FJsonObject> P; return ParseRule(Json,P,Error) && ValidateNode(P,Error); }
bool FOGStrategicRuleExecution::Evaluate(IOGWorldStore& Store,const FString& Json,
    const FOGStrategicRuleContext& C,bool& Result,FString& Error)
{ Result=false; TSharedPtr<FJsonObject> P; return ParseRule(Json,P,Error) && Evaluate(Store,P,C,Result,Error); }

bool FOGStrategicRuleExecution::Evaluate(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& P,
    const FOGStrategicRuleContext& C,bool& Result,FString& Error)
{
    Result=false; Error.Reset();
    if (C.WorldTick<0 || !ValidateNode(P,Error)) return false;
    if (P->TryGetBoolField(TEXT("constant"),Result)) return true;
    for (const TCHAR* Key:{TEXT("all"),TEXT("any")})
    {
        const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
        if (!P->TryGetArrayField(Key,Items)) continue;
        const bool All=FString(Key)==TEXT("all"); Result=All;
        for (const auto& V:*Items)
        {
            bool Child=false;
            if (!Evaluate(Store,V->AsObject(),C,Child,Error)) return false;
            if (All && !Child) { Result=false; return true; }
            if (!All && Child) { Result=true; return true; }
        }
        return true;
    }
    const TSharedPtr<FJsonObject>* Negated=nullptr;
    if (P->TryGetObjectField(TEXT("not"),Negated))
    { bool Child=false; if (!Evaluate(Store,*Negated,C,Child,Error)) return false; Result=!Child; return true; }
    FString Source,Binding,Path,Id,Op,Field;
    P->TryGetStringField(TEXT("source"),Source); P->TryGetStringField(TEXT("entity"),Binding);
    P->TryGetStringField(TEXT("path"),Path); P->TryGetStringField(TEXT("id"),Id);
    P->TryGetStringField(TEXT("op"),Op); P->TryGetStringField(TEXT("field"),Field);
    const FOGEntityId Entity=ResolveEntity(Binding,C);
    TSharedPtr<FJsonValue> Actual;
    if (Source==TEXT("fact")) Actual=AtPath(C.Facts,Path);
    else if (Source==TEXT("tick")) Actual=Exact(C.WorldTick);
    else if (!Entity.IsValid()) { Error=TEXT("Strategic predicate has an unresolved canonical entity binding."); return false; }
    else if (Source==TEXT("control"))
    {
        FString TerritoryBinding; P->TryGetStringField(TEXT("territory"),TerritoryBinding);
        FOGTerritoryEffectiveControlResult Control;
        if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(ResolveEntity(TerritoryBinding.IsEmpty()?TEXT("territory"):TerritoryBinding,C),C.WorldTick,Control,Error)) return false;
        Result=Control.EffectiveRulerIds.Contains(Entity);
        bool Secured=false; if (P->TryGetBoolField(TEXT("uncontested"),Secured) && Secured) Result &= !Control.bContested;
        if (C.Evidence) C.Evidence->SetBoolField(TEXT("control:")+Entity.ToString()+TEXT(":")+Control.TerritoryId.ToString(),Result);
        return true;
    }
    else if (Source==TEXT("presence"))
    {
        FString LocationBinding; P->TryGetStringField(TEXT("location"),LocationBinding);
        bool Found=false; FOGWorldPresenceRecord Presence;
        if (!Store.TryReadWorldPresence(Entity,Found,Presence,Error)) return false;
        Result=Found && Presence.UpdatedWorldTick<=C.WorldTick && Presence.LocationId==ResolveEntity(LocationBinding.IsEmpty()?TEXT("location"):LocationBinding,C);
        if (C.Evidence) C.Evidence->SetBoolField(TEXT("presence:")+Entity.ToString()+TEXT(":")+LocationBinding,Result);
        return true;
    }
    else if (Source==TEXT("facility"))
    {
        FString LocationBinding; P->TryGetStringField(TEXT("location"),LocationBinding);
        FOGEntityId Receipt;
        if (!FOGProjectService::ReadOperationalFacilityAt(Store,Entity,
            ResolveEntity(LocationBinding.IsEmpty()?TEXT("location"):LocationBinding,C),C.WorldTick,Result,Receipt,Error)) return false;
        if (C.Evidence)
        {
            C.Evidence->SetBoolField(TEXT("facility:")+Entity.ToString(),Result);
            if (Receipt.IsValid()) C.Evidence->SetStringField(TEXT("facility_receipt:")+Entity.ToString(),Receipt.ToString());
        }
        return true;
    }
    else if (Source==TEXT("resource"))
    {
        bool Found=false; int64 Amount=0;
        if (!FOGContentId(Id).IsValid() || !Store.TryReadResourceBalance(Entity,FOGContentId(Id),Found,Amount,Error,C.WorldTick)) return false;
        Actual=Exact(Found?Amount:0);
    }
    else if (Source==TEXT("entity"))
    {
        bool Found=false; FName Kind; FString Json; int64 Revision=0;
        if (!Store.TryReadEntity(Entity,Found,Kind,Json,Revision,Error)) return false;
        if (Found)
        {
            if (Path==TEXT("$kind")) Actual=MakeShared<FJsonValueString>(Kind.ToString());
            else if (Path==TEXT("$revision")) Actual=Exact(Revision);
            else { TSharedPtr<FJsonObject> Object; if (!ParseRule(Json,Object,Error)) return false; Actual=AtPath(Object,Path); }
        }
    }
    else if (Source==TEXT("narrative"))
    {
        FString Scope; P->TryGetStringField(TEXT("scope"),Scope); FOGEntityId Receipt;
        if (!FOGNarrativeAuthorshipService::ReadTruth(Store,FName(*Scope),Entity,FName(*Id),C.WorldTick,Actual,Receipt,Error)) return false;
        if (C.Evidence && Receipt.IsValid()) C.Evidence->SetStringField(TEXT("narrative_receipt:")+Entity.ToString()+TEXT(":")+Id,Receipt.ToString());
    }
    else if (Source==TEXT("rank"))
    {
        bool Found=false; FOGResolvedRankProjection Rank;
        if (!FOGRankService(Store).ResolveEffectiveRankAt(Entity,C.WorldTick,Found,Rank,Error)) return false;
        if (Found) { if (Field==TEXT("level")) Actual=Exact(Rank.Level); else Actual=MakeShared<FJsonValueString>(Rank.RankId.ToString()); }
    }
    else if (Source==TEXT("capability"))
    {
        bool ArmyFound=false; FOGArmyRecord Army;
        if (!Store.TryReadArmy(Entity,ArmyFound,Army,Error)) return false;
        if (ArmyFound)
        {
            TArray<FOGArmyCapabilityRecord> Caps;
            if (!Store.ListArmyCapabilities(Entity,Caps,Error)) return false;
            for (const auto& Cap:Caps) if (Cap.CapabilityId==FOGContentId(Id)) { Actual=MakeShared<FJsonValueString>(Cap.Magnitude.ToExactString()); break; }
        }
        else
        {
            FOGFoundationCharacterContext Character; Character.EntityId=Entity;
            FOGCommittedCharacterConstitution Constitution;
            auto* Host=C.PackageHost?C.PackageHost:(ScopedStrategicStore==&Store?ScopedStrategicHost:nullptr);
            const bool Ok=Store.IsWriteTransactionActive()
                ? FOGCharacterConstitutionQuery::ResolveInActionTransaction(Store,Character,Host,Constitution,Error,C.WorldTick)
                : FOGCharacterConstitutionQuery::ResolveCommitted(Store,Character,Host,Constitution,Error,C.WorldTick);
            if (!Ok) return false;
            bool Available=Constitution.bHasConstitution && Constitution.Projection.Capabilities.Contains(FName(*Id));
            if (!Available && !FOGDomainPowerExecution::IsResolvingProjection(Store))
            {
                FOGDomainCombatProjection Domain;
                if (!FOGDomainPowerExecution::ReadForEntity(Store,Entity,C.WorldTick,Domain,Error,Host)) return false;
                Available=Domain.Capabilities.Contains(FName(*Id));
                if (Available && C.Evidence)
                {
                    TSharedPtr<FJsonObject> Source; if (!ParseRule(Domain.EvidenceJson,Source,Error)) return false;
                    C.Evidence->SetObjectField(TEXT("domain_capability:")+Entity.ToString()+TEXT(":")+Id,Source);
                }
            }
            Actual=Exact(Available?1:0);
        }
        if (!Actual) Actual=Exact(0);
    }
    else if (Source==TEXT("constitution"))
    {
        FOGFoundationCharacterContext Character; Character.EntityId=Entity;
        FOGCommittedCharacterConstitution Constitution;
        auto* Host=C.PackageHost?C.PackageHost:(ScopedStrategicStore==&Store?ScopedStrategicHost:nullptr);
        const bool Ok=Store.IsWriteTransactionActive()
            ?FOGCharacterConstitutionQuery::ResolveInActionTransaction(Store,Character,Host,Constitution,Error,C.WorldTick)
            :FOGCharacterConstitutionQuery::ResolveCommitted(Store,Character,Host,Constitution,Error,C.WorldTick);
        if (!Ok) return false;
        if (Constitution.bHasConstitution)
        {
            if (Field==TEXT("body_plan")) Actual=MakeShared<FJsonValueString>(Constitution.Projection.BodyPlanId.ToString());
            else if (Field==TEXT("part_present")) Actual=Exact(Constitution.Projection.PresentParts.Contains(FOGContentId(Id))?1:0);
            else if (Field==TEXT("capability")) Actual=Exact(Constitution.Projection.Capabilities.Contains(FName(*Id))?1:0);
            else if (Field==TEXT("parts") || Field==TEXT("capabilities"))
            {
                TArray<TSharedPtr<FJsonValue>> Values;
                if (Field==TEXT("parts")) for (const auto& Part:Constitution.Projection.PresentParts) Values.Add(MakeShared<FJsonValueString>(Part.ToString()));
                else for (FName Capability:Constitution.Projection.Capabilities) Values.Add(MakeShared<FJsonValueString>(Capability.ToString()));
                Actual=MakeShared<FJsonValueArray>(Values);
            }
            else { Error=TEXT("Unknown actual constitution predicate field."); return false; }
            if (C.Evidence) C.Evidence->SetStringField(TEXT("constitution_source:")+Entity.ToString(),Constitution.DefinitionId.ToString());
        }
    }
    else if (Source==TEXT("skill") || Source==TEXT("class") || Source==TEXT("factor") || Source==TEXT("form") ||
        Source==TEXT("proficiency") || Source==TEXT("equipment") || Source==TEXT("vitality"))
    {
        FString InstanceBinding; P->TryGetStringField(TEXT("instance"),InstanceBinding);
        const FOGEntityId Instance=InstanceBinding.IsEmpty()?FOGEntityId():ResolveEntity(InstanceBinding,C);
        if (!InstanceBinding.IsEmpty() && !Instance.IsValid())
        { Error=TEXT("A character predicate has an unresolved exact instance binding."); return false; }
        if (!FOGCharacterRuleFacts::Read(Store,Source,Entity,Id,Field,Path,Instance,C.WorldTick,Actual,Error)) return false;
    }
    else if (Source==TEXT("core"))
    {
        bool Found=false; FOGDomainCoreRecord Core;
        if (!Store.TryReadDomainCore(Entity,Found,Core,Error)) return false;
        if (Found && Core.CreatedWorldTick<=C.WorldTick)
        {
            if (Field==TEXT("durability")) Actual=MakeShared<FJsonValueString>(Core.CurrentDurability.ToExactString());
            else if (Field==TEXT("max_durability")) Actual=MakeShared<FJsonValueString>(Core.MaxDurability.ToExactString());
            else if (Field==TEXT("controller")) Actual=MakeShared<FJsonValueString>(Core.ControllerRulerId.ToString());
            else if (Field==TEXT("lifecycle")) Actual=Exact(static_cast<int64>(Core.Lifecycle));
            else { Error=TEXT("Unknown Core predicate field."); return false; }
        }
    }
    else if (Source==TEXT("concept"))
    {
        TArray<FOGDomainCoreConceptRecord> Concepts;
        if (!Store.ListDomainCoreConcepts(Entity,Concepts,Error)) return false;
        for (const auto& Concept:Concepts) if (Concept.ConceptId==FOGContentId(Id))
        {
            if (Path.IsEmpty()) Actual=Exact(Concept.Grade);
            else { TSharedPtr<FJsonObject> Object; if (!ParseRule(Concept.StateJson,Object,Error)) return false; Actual=AtPath(Object,Path); }
            break;
        }
    }
    else if (Source==TEXT("project"))
    {
        bool Found=false; FOGProjectRecord Project;
        if (!Store.TryReadProject(Entity,Found,Project,Error)) return false;
        if (Found && Project.StartWorldTick<=C.WorldTick)
        {
            if (Field==TEXT("status")) Actual=Exact(static_cast<int64>(Project.Status));
            else if (Field==TEXT("progress")) Actual=Exact(Project.ProgressBps);
            else { TSharedPtr<FJsonObject> Object; if (!ParseRule(Project.PayloadJson,Object,Error)) return false; Actual=AtPath(Object,Path); }
        }
    }
    else if (Source==TEXT("knowledge"))
    {
        FString Subject; P->TryGetStringField(TEXT("subject"),Subject);
        bool Found=false; FOGKnowledgeFactRecord Fact;
        if (!Store.TryReadKnowledgeFact(Entity,FName(*Id),ResolveEntity(Subject.IsEmpty()?TEXT("target"):Subject,C),Found,Fact,Error)) return false;
        bool Visible=false;
        if (Found && !FOGSharedWorldStateService(Store).VerifyKnowledgeEvidence(Fact,C.WorldTick,Visible,Error)) return false;
        if (Visible)
        {
            if (Field==TEXT("confidence")) Actual=Exact(Fact.ConfidenceBps);
            else if (Field==TEXT("belief")) Actual=MakeShared<FJsonValueString>(Fact.BeliefState.ToString());
            else { TSharedPtr<FJsonObject> Object; if (!ParseRule(Fact.ValueJson,Object,Error)) return false; Actual=AtPath(Object,Path); }
        }
    }
    else if (Source==TEXT("individual"))
    {
        TSharedPtr<FJsonObject> Facts;
        if (!FOGCharacterWorldStateService(Store).BuildIndividualFacts(Entity,C.WorldTick,Facts,Error)) return false;
        Actual=AtPath(Facts,Path);
    }
    else if (Source==TEXT("relationship"))
    {
        FString Other; if (!P->TryGetStringField(TEXT("subject"),Other)) P->TryGetStringField(TEXT("other"),Other);
        bool Symmetric=false,Found=false;
        P->TryGetBoolField(TEXT("symmetric"),Symmetric);
        FString State;
        if (!FOGCharacterWorldStateService(Store).ReadRelationship(Entity,ResolveEntity(Other.IsEmpty()?TEXT("target"):Other,C),
            FOGContentId(Id),Symmetric,C.WorldTick,Found,State,Error)) return false;
        if (Found) { TSharedPtr<FJsonObject> Relationship; if (!ParseRule(State,Relationship,Error)) return false; Actual=AtPath(Relationship,Path); }
    }
    else if (Source==TEXT("language"))
    {
        TArray<FOGEntityLanguageRecord> Languages; if (!Store.ListEntityLanguages(Entity,Languages,Error)) return false;
        for (const auto& Language:Languages)
        {
            if (Language.LanguageId!=FOGContentId(Id) || !Language.bHasObservedWorldTick || Language.ObservedWorldTick>C.WorldTick) continue;
            if (Field==TEXT("spoken")) Actual=Exact(Language.SpokenProficiencyBps);
            else if (Field==TEXT("written")) Actual=Exact(Language.WrittenProficiencyBps);
            else Actual=MakeShared<FJsonValueString>(Language.LanguageId.ToString());
            break;
        }
    }
    else if (Source==TEXT("memory"))
    {
        FString Subject; P->TryGetStringField(TEXT("subject"),Subject);
        const auto MemorySubject=ResolveEntity(Subject,C);
        const auto* Expected=P->Values.Find(TEXT("value"));
        int64 Count=0; bool Matched=false;
        const auto Inspect=[&](const FOGSemanticMemoryRecord& Memory,const TSharedPtr<FJsonObject>& State,bool& Continue)
        {
            if ((!Id.IsEmpty() && Memory.MemoryTypeId!=FOGContentId(Id)) ||
                (!Subject.IsEmpty() && (!MemorySubject.IsValid() || Memory.SubjectEntityId!=MemorySubject))) return true;
            if (Field==TEXT("count"))
            {
                if (Path.IsEmpty() || AtPath(State,Path)) ++Count;
                return true;
            }
            const auto Value=Field==TEXT("salience")?Exact(Memory.SalienceBps):AtPath(State,Path);
            if (!Value) return true;
            ++Count;
            if (Op==TEXT("contains"))
            {
                if (!Compare(Value,Expected?*Expected:nullptr,TEXT("eq"),Matched,Error)) return false;
                Continue=!Matched;
            }
            else Continue=false;
            return true;
        };
        if (!FOGCharacterWorldStateService::VisitAccessibleMemories(Store,Entity,C.WorldTick,Inspect,Error)) return false;
        if (Field==TEXT("count")) Actual=Exact(Count);
        else if (Op==TEXT("contains") || Op==TEXT("exists"))
        {
            // A decision needs the answer, not an array of every private
            // recollection duplicated in the action's public evidence.
            Result=Op==TEXT("contains")?Matched:Count>0;
            if (C.Evidence) C.Evidence->SetBoolField(TEXT("memory_match:")+Entity.ToString()+TEXT(":")+
                MemorySubject.ToString()+TEXT(":")+Id+TEXT(":")+Path+TEXT(":")+Field,Result);
            return true;
        }
        else if (Count>0)
        {
            // Preserve the established comparison type (an array, not the
            // first matching value) without persisting its private contents.
            Actual=MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>());
        }
    }
    else if (Source==TEXT("receipt"))
    {
        bool Found=false; FOGWorldEvent Event;
        if (!Store.TryReadWorldEvent(Entity,Found,Event,Error)) return false;
        if (Found && Event.WorldTick<=C.WorldTick)
        {
            if (Field==TEXT("type")) Actual=MakeShared<FJsonValueString>(Event.EventType.ToString());
            else { TSharedPtr<FJsonObject> Object; if (!ParseRule(Event.PayloadJson,Object,Error)) return false; Actual=AtPath(Object,Path); }
        }
    }
    const auto* Expected=P->Values.Find(TEXT("value"));
    if (C.Evidence)
    {
        const FString Key=Source+TEXT(":")+Entity.ToString()+TEXT(":")+Id+TEXT(":")+Path+TEXT(":")+Field;
        if (Actual.IsValid()) C.Evidence->SetField(Key,Actual);
        else C.Evidence->SetField(Key,MakeShared<FJsonValueNull>());
    }
    return Compare(Actual,Expected?*Expected:nullptr,Op,Result,Error);
}

FOGCalendarElapsedResolver FOGStrategicRuleExecution::CalendarResolver(const FOGCalendarElapsedResolver& Fallback)
{
    return [Fallback](const FOGCalendarElapsedQuery& Query,bool& Elapsed,FString& Error)
    {
        Elapsed=false;
        if (auto* Library=UOGDefinitionLibrary::Get())
            if (const auto* Calendar=Cast<UOGFixedDayCalendarDefinition>(Library->Resolve(UOGFixedDayCalendarDefinition::SystemId(),Query.CalendarId)))
            {
                if (!Calendar->ValidateDefinition(Error)) return false;
                return FOGWorldTimeService::MakeFixedDayCalendarResolver(Query.CalendarId,Calendar->LocalTicksPerDay,Calendar->DaysPerMonth)(Query,Elapsed,Error);
            }
        if (Fallback) return Fallback(Query,Elapsed,Error);
        Error=TEXT("The exact authored local calendar required by this strategic transition is not installed."); return false;
    };
}

bool FOGStrategicRuleExecution::CaptureDefinitionProvenance(IOGWorldStore& Store,UOGReusableDefinition& Definition,
    FOGOptionalPackageHost* Host,TSharedPtr<FJsonObject>& Out,FString& Error,
    TUniquePtr<FOGDefinitionConsumerLease>* RetainedConsumer)
{
    if (RetainedConsumer) RetainedConsumer->Reset();
    Out.Reset(); auto* Library=UOGDefinitionLibrary::Get();
    if (!Library) { Error=TEXT("Strategic execution requires its published definition library."); return false; }
    if (!Host && ScopedStrategicStore==&Store) Host=ScopedStrategicHost;
    auto Lease=Library->AcquireConsumerInternal(Definition.System,Definition.DefinitionId,&Definition,Host,Error,false,Store.IsWriteTransactionActive());
    if (!Lease) return false;
    TArray<FOGContentPackageRecord> Packages;
    if (!Lease->DescribeClosure(Packages,Error)) return false;
    Out=MakeShared<FJsonObject>(); auto Versions=MakeShared<FJsonObject>();
    for (const auto& Package:Packages)
    {
        auto P=MakeShared<FJsonObject>(); P->SetNumberField(TEXT("version"),Package.Version);
        P->SetStringField(TEXT("hash"),Package.ContentHash); Versions->SetObjectField(Package.PackageId.ToString(),P);
    }
    Out->SetObjectField(TEXT("package_versions"),Versions);
    TArray<TSharedPtr<FJsonValue>> Sources;
    for (const auto& Source:Lease->GetDefinitionSources()) Sources.Add(MakeShared<FJsonValueString>(Source));
    Out->SetArrayField(TEXT("definition_sources"),Sources);
    Out->SetStringField(TEXT("definition_id"),Definition.DefinitionId.ToString());
    Out->SetStringField(TEXT("definition_system"),Definition.System.ToString());
    if (RetainedConsumer) *RetainedConsumer=MoveTemp(Lease);
    return true;
}
