#include "Intelligence/OGIntelligenceDomainConceptContext.h"
#include "Content/OGDefinitionLibrary.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGSovereigntyDefinitions.h"
#include "World/OGSovereigntyService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGTerritoryControlService.h"
#include "../World/OGSovereigntyJson.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;

TSharedPtr<FJsonValue> Ordered(const TSharedPtr<FJsonValue>& Value)
{
    if (!Value) return MakeShared<FJsonValueNull>();
    if (Value->Type==EJson::Object)
    {
        auto Result=MakeShared<FJsonObject>(); TArray<FString> Keys;
        Value->AsObject()->Values.GetKeys(Keys); Keys.Sort();
        for (const auto& Key:Keys) Result->SetField(Key,Ordered(Value->AsObject()->Values[Key]));
        return MakeShared<FJsonValueObject>(Result);
    }
    if (Value->Type==EJson::Array)
    {
        TArray<TSharedPtr<FJsonValue>> Values;
        for (const auto& Item:Value->AsArray()) Values.Add(Ordered(Item));
        return MakeShared<FJsonValueArray>(Values);
    }
    return Value;
}
FObject OrderedObject(const FObject& Value)
{ return Ordered(MakeShared<FJsonValueObject>(Value))->AsObject(); }
bool Fits(const FObject& Value,int32 MaximumBytes)
{
    const FString Text=OGSovereigntyJson::Write(Value); const FTCHARToUTF8 Bytes(*Text);
    return Bytes.Length()<=MaximumBytes;
}
FString Witness(const FOGDomainCoreRecord& Core,const FObject& Provenance)
{
    auto Value=MakeShared<FJsonObject>();
    Value->SetStringField(TEXT("core"),Core.CoreId.ToString());
    Value->SetStringField(TEXT("territory"),Core.TerritoryId.ToString());
    Value->SetStringField(TEXT("controller"),Core.ControllerRulerId.ToString());
    Value->SetStringField(TEXT("created_world_tick"),LexToString(Core.CreatedWorldTick));
    Value->SetStringField(TEXT("durability"),Core.CurrentDurability.ToExactString());
    Value->SetStringField(TEXT("maximum"),Core.MaxDurability.ToExactString());
    Value->SetNumberField(TEXT("lifecycle"),static_cast<int32>(Core.Lifecycle));
    auto Aspects=Core.Aspects;
    Aspects.Sort([](const auto& A,const auto& B)
    { return A.AspectId==B.AspectId?A.Grade<B.Grade:A.AspectId.ToString()<B.AspectId.ToString(); });
    TArray<TSharedPtr<FJsonValue>> Entries;
    for (const auto& Aspect:Aspects)
    {
        auto Entry=MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("concept_id"),Aspect.AspectId.ToString());
        Entry->SetNumberField(TEXT("grade"),Aspect.Grade); Entries.Add(MakeShared<FJsonValueObject>(Entry));
    }
    Value->SetArrayField(TEXT("aspects"),Entries); Value->SetObjectField(TEXT("definition_provenance"),Provenance);
    const FString Text=OGSovereigntyJson::Write(OrderedObject(Value)); const FTCHARToUTF8 Bytes(*Text);
    uint8 Digest[20]; FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest);
    return BytesToHex(Digest,20).ToLower();
}
bool ReadProfile(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGDomainCoreRecord& Core,
    int64 Tick,FOGContentId& OutId,FObject& OutProvenance,
    TUniquePtr<FOGDefinitionConsumerLease>& OutLease,FString& Error)
{
    bool Found=false; FOGTerritoryRecord Territory; FObject Runtime;
    if (!Store.TryReadTerritory(Core.TerritoryId,Found,Territory,Error)) return false;
    if (!Found || Territory.TerritoryId!=Core.TerritoryId)
    { Error=TEXT("The controlled Core has no actual Territory."); return false; }
    const FOGEntityId RuntimeId=OGSovereigntyJson::StableId(TEXT("domain_core_runtime"),Core.CoreId.ToString());
    if (!OGSovereigntyJson::Load(Store,RuntimeId,TEXT("domain_core_runtime"),Found,Runtime,Error)) return false;
    FString ProfileText; int64 LastTick=0; FOGEntityId RuntimeCore;
    if (!Found || !OGSovereigntyJson::Id(Runtime,TEXT("core_id"),RuntimeCore) || RuntimeCore!=Core.CoreId ||
        !Runtime->TryGetStringField(TEXT("profile_id"),ProfileText) ||
        !OGSovereigntyJson::Integer(Runtime,TEXT("last_world_tick"),LastTick) || LastTick<0 || LastTick>Tick)
    { Error=TEXT("The controlled Core has no current admitted operational source."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); OutId=FOGContentId(ProfileText);
    auto* Profile=Library && OutId.IsValid()?Cast<UOGDomainProfileDefinition>(
        Library->Resolve(UOGDomainProfileDefinition::SystemId(),OutId)):nullptr;
    if (!Profile || !Profile->ValidateDefinition(Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Profile,Host,OutProvenance,Error,&OutLease))
    { if (Error.IsEmpty()) Error=TEXT("The controlled Core's native profile is unavailable."); return false; }
    OutProvenance=OrderedObject(OutProvenance); return true;
}
}

bool FOGIntelligenceDomainConceptContext::CanInspect(IOGWorldStore& Store,const FOGEntityId& Perspective,
    const FOGDomainCoreRecord& Core,int64 Tick,bool& Allowed,FString& Error)
{
    Allowed=false;
    if (!Perspective.IsValid() || !Core.CoreId.IsValid() || Core.CreatedWorldTick<0 || Core.CreatedWorldTick>Tick ||
        Core.Lifecycle==EOGDomainCoreLifecycle::Broken || Core.Lifecycle==EOGDomainCoreLifecycle::Absorbed ||
        !Core.ControllerRulerId.IsValid() || !Core.TerritoryId.IsValid()) return true;
    FOGTerritoryEffectiveControlResult Control;
    if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Core.TerritoryId,Tick,Control,Error))
    { Error=TEXT("Current Domain authority could not be inspected."); return false; }
    if (!Control.EffectiveRulerIds.Contains(Core.ControllerRulerId)) return true;
    Allowed=Core.ControllerRulerId==Perspective;
    // Match CoreExecution::Controls exactly. The canonical sovereign grant
    // runs from the acting perspective to the effective Core controller.
    if (!Allowed && !FOGSovereigntyService(Store).HasDelegatedPermission(Perspective,
        Core.ControllerRulerId,Core.TerritoryId,TEXT("domain"),Tick,Allowed,Error))
    { Error=TEXT("Current Domain authority could not be inspected."); return false; }
    return true;
}

bool FOGIntelligenceDomainConceptContext::Project(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGEntityId& Perspective,int64 Tick,int32 MaximumCoresExamined,int32 MaximumConcepts,
    int32 MaximumEvidenceBytes,FObject& Out,FString& Error)
{
    Out.Reset(); Error.Reset();
    const bool InTransaction=Store.IsWriteTransactionActive();
    const auto ReadStamp=[&](FOGCanonicalReadStamp& Stamp)
    { return InTransaction?Store.TryGetActiveTransactionReadStamp(Stamp):Store.TryGetCanonicalReadStamp(Stamp); };
    FOGCanonicalReadStamp Before,After;
    if (!IsInGameThread() || !Store.IsOpen() || !Perspective.IsValid() || Tick<0 ||
        MaximumCoresExamined<0 || MaximumConcepts<0 || MaximumEvidenceBytes<0 || !ReadStamp(Before))
    { Error=TEXT("Domain Concept context requires current canonical state and explicit nonnegative work grants."); return false; }
    FOGStrategicDefinitionScope Scope(Store,Host);
    auto Candidate=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> CoreEntries;
    // Reserve the longer false spelling so truncation can never overflow a
    // result that fitted while it was complete. No omitted identities/counts.
    Candidate->SetBoolField(TEXT("complete"),false); Candidate->SetArrayField(TEXT("cores"),CoreEntries);
    if (!Fits(Candidate,MaximumEvidenceBytes))
    { Error=TEXT("The Domain Concept evidence grant cannot contain its result envelope."); return false; }
    bool Found=false; FName Kind; FString PerspectiveState; int64 Revision=0;
    if (!Store.TryReadEntity(Perspective,Found,Kind,PerspectiveState,Revision,Error)) return false;
    if (!Found || Kind!=TEXT("ruler"))
    { Error=TEXT("Domain Concept operands require the actual sovereign perspective."); return false; }
    TArray<FOGEntityId> CoreIds;
    FOGEntityId Next;
    const int32 Window=MaximumCoresExamined==MAX_int32?MAX_int32:MaximumCoresExamined+1;
    if (!Store.ListEntityIdsByKindPage(TEXT("domain_core"),{},Window,CoreIds,Next,Error)) return false;
    bool Complete=true,Stop=false; int32 CoresExamined=0,ConceptsExamined=0;
    for (const auto& CoreId:CoreIds)
    {
        if (CoresExamined>=MaximumCoresExamined) { Complete=false; break; }
        ++CoresExamined; FOGDomainCoreRecord Core;
        if (!Store.TryReadDomainCore(CoreId,Found,Core,Error))
        { Error=TEXT("Current Domain authority could not be inspected."); return false; }
        if (!Found || Core.CoreId!=CoreId) continue;
        bool Allowed=false;
        if (!CanInspect(Store,Perspective,Core,Tick,Allowed,Error)) return false;
        if (!Allowed) continue;

        FOGContentId ProfileId; FObject Provenance; TUniquePtr<FOGDefinitionConsumerLease> Source;
        if (!ReadProfile(Store,Host,Core,Tick,ProfileId,Provenance,Source,Error)) return false;
        auto Row=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> ConceptEntries;
        Row->SetStringField(TEXT("core_id"),CoreId.ToString());
        Row->SetStringField(TEXT("territory_id"),Core.TerritoryId.ToString());
        Row->SetStringField(TEXT("controller_id"),Core.ControllerRulerId.ToString());
        Row->SetStringField(TEXT("profile_id"),ProfileId.ToString());
        Row->SetStringField(TEXT("source_witness"),Witness(Core,Provenance));
        Row->SetObjectField(TEXT("definition_provenance"),Provenance);
        Row->SetArrayField(TEXT("concepts"),ConceptEntries);
        CoreEntries.Add(MakeShared<FJsonValueObject>(Row)); Candidate->SetArrayField(TEXT("cores"),CoreEntries);
        if (!Fits(Candidate,MaximumEvidenceBytes))
        { CoreEntries.Pop(); Candidate->SetArrayField(TEXT("cores"),CoreEntries); Complete=false; break; }
        TArray<FOGDomainCoreConceptRecord> Concepts;
        if (!Store.ListDomainCoreConcepts(CoreId,Concepts,Error)) return false;
        Concepts.Sort([](const auto& A,const auto& B){return A.ConceptId.ToString()<B.ConceptId.ToString();});
        for (const auto& Concept:Concepts)
        {
            if (ConceptsExamined>=MaximumConcepts) { Complete=false; Stop=true; break; }
            ++ConceptsExamined;
            // Bound object construction before parsing any potentially large
            // saved native specification or retained construction lineage.
            const FTCHARToUTF8 StateBytes(*Concept.StateJson);
            if (StateBytes.Length()>MaximumEvidenceBytes) { Complete=false; Stop=true; break; }
            FObject State;
            if (Concept.CoreId!=CoreId || !Concept.ConceptId.IsValid() || Concept.Grade<0 ||
                !UOGDefinitionLibrary::ValidateUnambiguousJson(Concept.StateJson,Error) ||
                !OGSovereigntyJson::Read(Concept.StateJson,State,Error))
            { if (Error.IsEmpty()) Error=TEXT("An owned Concept has malformed canonical state."); return false; }
            FString Status=TEXT("active");
            if (State->HasField(TEXT("state")) && !State->TryGetStringField(TEXT("state"),Status))
            { Error=TEXT("An owned Concept has malformed current activity state."); return false; }
            if (Status!=TEXT("active")) continue;
            if (State->HasField(TEXT("updated_world_tick")))
            {
                FString ExactTick; int64 Updated=0;
                if (!State->TryGetStringField(TEXT("updated_world_tick"),ExactTick) ||
                    !LexTryParseString(Updated,*ExactTick) || ExactTick!=LexToString(Updated) || Updated<0)
                { Error=TEXT("An owned Concept has malformed exact chronology."); return false; }
                if (Updated>Tick) continue;
            }
            auto Entry=MakeShared<FJsonObject>();
            Entry->SetStringField(TEXT("concept_id"),Concept.ConceptId.ToString());
            Entry->SetNumberField(TEXT("grade"),Concept.Grade);
            Entry->SetStringField(TEXT("origin_core_id"),Concept.OriginSourceCoreId.ToString());
            Entry->SetStringField(TEXT("synthesis_rule_id"),Concept.SynthesisRuleId.ToString());
            Entry->SetObjectField(TEXT("state"),OrderedObject(State));
            ConceptEntries.Add(MakeShared<FJsonValueObject>(Entry)); Row->SetArrayField(TEXT("concepts"),ConceptEntries);
            if (!Fits(Candidate,MaximumEvidenceBytes))
            {
                ConceptEntries.Pop(); Row->SetArrayField(TEXT("concepts"),ConceptEntries);
                Complete=false; Stop=true; break;
            }
        }
        if (!Source || !Source->ValidateResidency(Error)) return false;
        if (Stop) break;
    }
    if (Store.IsWriteTransactionActive()!=InTransaction || !ReadStamp(After) || Before!=After)
    { Error=TEXT("The actual Domain changed during Concept context projection."); return false; }
    Candidate->SetBoolField(TEXT("complete"),Complete); Out=MoveTemp(Candidate); return true;
}
