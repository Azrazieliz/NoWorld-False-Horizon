#include "World/OGDomainConceptSynthesis.h"
#include "World/OGDomainCoreService.h"
#include "Dom/JsonObject.h"
#include "JsonObjectConverter.h"
#include "Misc/Base64.h"
#include "Misc/SecureHash.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "UObject/UnrealType.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
FString Json(const FObject& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Parse(const FString& Text,FObject& Out,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) || !Out)
    { if (Error.IsEmpty()) Error=TEXT("Domain construction requires an unambiguous canonical object."); return false; }
    return true;
}
TSharedPtr<FJsonValue> Ordered(const TSharedPtr<FJsonValue>& Value)
{
    if (!Value) return MakeShared<FJsonValueNull>();
    if (Value->Type==EJson::Object)
    {
        auto Result=MakeShared<FJsonObject>(); TArray<FString> Keys; Value->AsObject()->Values.GetKeys(Keys); Keys.Sort();
        for (const auto& Key:Keys) Result->SetField(Key,Ordered(Value->AsObject()->Values[Key]));
        return MakeShared<FJsonValueObject>(Result);
    }
    if (Value->Type==EJson::Array)
    { TArray<TSharedPtr<FJsonValue>> Values; for (const auto& Item:Value->AsArray()) Values.Add(Ordered(Item)); return MakeShared<FJsonValueArray>(Values); }
    return Value;
}
FString Canonical(const FObject& Object) { return Json(Ordered(MakeShared<FJsonValueObject>(Object))->AsObject()); }
FOGEntityId Entity(const FObject& Object,const TCHAR* Key)
{ FString Text; FGuid Id; return Object && Object->TryGetStringField(Key,Text) && FGuid::Parse(Text,Id)?FOGEntityId(Id):FOGEntityId(); }
bool Exact(const FObject& Object,const TCHAR* Key,int64& Out)
{ FString Text; return Object->TryGetStringField(Key,Text) && LexTryParseString(Out,*Text) && Text==LexToString(Out); }
bool NativeSnapshot(const FOGConstructedDomainPowerSpecification& Value,FObject& Out,FString& Error)
{
    TArray<uint8> Bytes; FMemoryWriter Writer(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Writer,false);
    FOGConstructedDomainPowerSpecification::StaticStruct()->SerializeItem(Archive,const_cast<FOGConstructedDomainPowerSpecification*>(&Value),nullptr);
    if (Archive.IsError()) { Error=TEXT("The exact constructed Domain mechanics cannot be retained."); return false; }
    Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("schema"),TEXT("noworld.exact_domain_power.v1"));
    Out->SetStringField(TEXT("bytes"),FBase64::Encode(Bytes)); return true;
}
bool ExactObject(const UStruct* Type,const void* Value,FObject& Out,FString& Error)
{
    Out=MakeShared<FJsonObject>();
    const auto Export=FJsonObjectConverter::CustomExportCallback::CreateLambda([](FProperty* Property,const void* Address)->TSharedPtr<FJsonValue>
    {
        if (const auto* Integer=CastField<FInt64Property>(Property)) return MakeShared<FJsonValueString>(LexToString(Integer->GetPropertyValue(Address)));
        if (const auto* Integer=CastField<FUInt64Property>(Property)) return MakeShared<FJsonValueString>(LexToString(Integer->GetPropertyValue(Address)));
        if (const auto* Struct=CastField<FStructProperty>(Property))
        {
            if (Struct->Struct==FOGLargeNumber::StaticStruct()) return MakeShared<FJsonValueString>(static_cast<const FOGLargeNumber*>(Address)->ToExactString());
            if (Struct->Struct==FOGContentId::StaticStruct()) return MakeShared<FJsonValueString>(static_cast<const FOGContentId*>(Address)->ToString());
            if (Struct->Struct==FOGEntityId::StaticStruct()) return MakeShared<FJsonValueString>(static_cast<const FOGEntityId*>(Address)->ToString());
        }
        return nullptr;
    });
    if (!FJsonObjectConverter::UStructToJsonObject(Type,Value,Out.ToSharedRef(),0,0,&Export))
    { Error=TEXT("The actual Domain construction source cannot be retained exactly."); return false; }
    return true;
}
bool Bounded(const FObject& Value,int32 Maximum,FString& Error)
{
    const FString Text=Json(Value); const FTCHARToUTF8 Bytes(*Text);
    if (Bytes.Length()>Maximum) { Error=TEXT("Domain construction exhausted its source-owned evidence grant."); return false; }
    return true;
}
FObject Copy(const FObject& Source)
{ auto Out=MakeShared<FJsonObject>(); if (Source) Out->Values=Source->Values; return Out; }
FString IdentityHash(const FObject& Value)
{
    const FString Text=Canonical(Value); const FTCHARToUTF8 Bytes(*Text); uint8 Digest[20];
    FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest); return BytesToHex(Digest,20).ToLower();
}
FOGConstructedDomainPowerSpecification Specification(const UOGDomainCombatPowerDefinition& Power)
{
    FOGConstructedDomainPowerSpecification Out; Out.PowerId=Power.DefinitionId;
    Out.RecipientRequirementsJson=Power.RecipientRequirementsJson; Out.PersonalWorldInteractionJson=Power.PersonalWorldInteractionJson;
    Out.StatEffects=Power.StatEffects; Out.RuleEffects=Power.RuleEffects; Out.GrantedCapabilities=Power.GrantedCapabilities;
    Out.RulerCommands=Power.RulerCommands; Out.ConflictGroup=Power.ConflictGroup; Out.OverlapPolicy=Power.OverlapPolicy; Out.Priority=Power.Priority; return Out;
}
TStrongObjectPtr<UOGDomainCombatPowerDefinition> Materialize(const FOGConstructedDomainPowerSpecification& Value)
{
    TStrongObjectPtr<UOGDomainCombatPowerDefinition> Out(NewObject<UOGDomainCombatPowerDefinition>(GetTransientPackage()));
    Out->DefinitionId=Value.PowerId; Out->RecipientRequirementsJson=Value.RecipientRequirementsJson;
    Out->PersonalWorldInteractionJson=Value.PersonalWorldInteractionJson; Out->StatEffects=Value.StatEffects;
    Out->RuleEffects=Value.RuleEffects; Out->GrantedCapabilities=Value.GrantedCapabilities; Out->RulerCommands=Value.RulerCommands;
    Out->ConflictGroup=Value.ConflictGroup; Out->OverlapPolicy=Value.OverlapPolicy; Out->Priority=Value.Priority; return Out;
}
bool Reference(const FOGDefinitionReference& Ref,FName System)
{ return Ref.System==System && Ref.Id.IsValid() && Ref.MinimumVersion>0; }
bool References(const FObject& State,TArray<FOGDefinitionReference>& Out,FString& Error)
{
    Out.Reset(); const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
    if (!State->TryGetArrayField(TEXT("abilities"),Values))
    { if (!State->HasField(TEXT("abilities"))) return true; Error=TEXT("A source Concept has malformed native powers."); return false; }
    for (const auto& Value:*Values)
    {
        if (!Value || Value->Type!=EJson::Object) return false;
        const auto Row=Value->AsObject(); FString System,Id; double Version=1;
        if (!Row->TryGetStringField(TEXT("system"),System) || !Row->TryGetStringField(TEXT("id"),Id) || !FOGContentId(Id).IsValid()) return false;
        if (Row->HasField(TEXT("minimum_version")) && (!Row->TryGetNumberField(TEXT("minimum_version"),Version) ||
            !FMath::IsFinite(Version) || Version<1 || Version>MAX_int32 || FMath::FloorToDouble(Version)!=Version)) return false;
        FOGDefinitionReference Ref; Ref.System=FName(*System); Ref.Id=FOGContentId(Id); Ref.MinimumVersion=static_cast<int32>(Version); Out.Add(Ref);
    }
    return true;
}
bool Conjunction(const TArray<FString>& Sources,FString& Out,FString& Error,bool EmptyMeansUnavailable)
{
    TArray<TSharedPtr<FJsonValue>> Conditions;
    for (const auto& Source:Sources)
    {
        if (Source.IsEmpty())
        {
            if (EmptyMeansUnavailable) { Out.Reset(); return true; }
            continue; // The existing strategic predicate defines empty as true.
        }
        FObject Condition; if (!Parse(Source,Condition,Error) || !FOGStrategicRuleExecution::ValidatePredicate(Source,Error)) return false;
        Conditions.Add(MakeShared<FJsonValueObject>(Condition));
    }
    auto Result=MakeShared<FJsonObject>(); Result->SetArrayField(TEXT("all"),Conditions); Out=Json(Result); return true;
}
struct FWork
{
    int32 MaximumPowers=MAX_int32,MaximumDepth=MAX_int32,VisitedPowers=0;
    int32 MaximumConcepts=MAX_int32,VisitedConcepts=0;
    int32 MaximumLineageEdges=MAX_int32,VisitedLineageEdges=0;
    TSet<FString> Lineage;
};
bool Build(IOGWorldStore&,FOGOptionalPackageHost*,const FOGDomainConceptConstructionRequest&,
    const UOGDomainProfileDefinition&,const FOGDomainOperationRule&,const FOGStrategicRuleContext&,const FObject&,FOGDomainConceptConstruction&,FWork&,FString&);
bool HistoricalPower(IOGWorldStore&,FOGOptionalPackageHost*,const FOGEntityId&,const FOGContentId&,
    const FOGEntityId&,int64,TSharedPtr<FOGDomainConstructedPower>&,FWork&,FString&);
bool RetainSource(IOGWorldStore& Store,FOGOptionalPackageHost* Host,UOGReusableDefinition& Source,
    FOGDomainConstructedPower& Out,FObject& Provenance,FString& Error)
{
    TUniquePtr<FOGDefinitionConsumerLease> Consumer;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,Source,Host,Provenance,Error,&Consumer)) return false;
    Out.Consumers.Add(MoveTemp(Consumer)); return true;
}
bool InstalledPower(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGDefinitionReference& Ref,
    FOGDomainConstructedPower& Lifetime,FOGConstructedDomainPowerSpecification& Out,FObject& Proof,FWork& Work,FString& Error)
{
    if (Work.VisitedPowers>=Work.MaximumPowers)
    { Error=TEXT("Domain construction exhausted its source-owned native expansion grant."); return false; }
    ++Work.VisitedPowers;
    auto* Library=UOGDefinitionLibrary::Get(); auto* Definition=Library?Cast<UOGDomainCombatPowerDefinition>(Library->Resolve(Ref.System,Ref.Id)):nullptr;
    if (!Reference(Ref,UOGDomainCombatPowerDefinition::SystemId()) || !Definition || !Definition->ValidateDefinition(Error) ||
        !Definition->ValidateResolvedReferences([&](FName System,const FOGContentId& Id){return Library->Resolve(System,Id);},Error))
    { if (Error.IsEmpty()) Error=TEXT("The source power has no supported installed Domain native executor."); return false; }
    Proof=MakeShared<FJsonObject>(); FObject Provenance,Native;
    if (!RetainSource(Store,Host,*Definition,Lifetime,Provenance,Error)) return false;
    Out=Specification(*Definition); if (!NativeSnapshot(Out,Native,Error)) return false;
    Proof->SetObjectField(TEXT("source"),Provenance); Proof->SetObjectField(TEXT("native"),Native); return true;
}
FObject ConceptSnapshot(const FOGDomainCoreConceptRecord& Concept,const FObject& State)
{
    auto Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("concept_id"),Concept.ConceptId.ToString());
    Out->SetStringField(TEXT("core_id"),Concept.CoreId.ToString()); Out->SetNumberField(TEXT("grade"),Concept.Grade);
    Out->SetStringField(TEXT("origin_core_id"),Concept.OriginSourceCoreId.ToString());
    Out->SetStringField(TEXT("synthesis_rule_id"),Concept.SynthesisRuleId.ToString()); Out->SetObjectField(TEXT("state"),State); return Out;
}
bool ReadConcept(const FObject& Snapshot,FOGDomainCoreConceptRecord& Out,FObject& State,FString& Error)
{
    FString Concept,Rule; double Grade=0; const FObject* Saved=nullptr;
    if (!Snapshot || !Snapshot->TryGetStringField(TEXT("concept_id"),Concept) || !FOGContentId(Concept).IsValid() ||
        !Snapshot->TryGetNumberField(TEXT("grade"),Grade) || !FMath::IsFinite(Grade) || Grade<0 || Grade>MAX_int32 || FMath::FloorToDouble(Grade)!=Grade ||
        !Snapshot->TryGetObjectField(TEXT("state"),Saved))
    { Error=TEXT("A retained Concept constituent has lost its exact typed origin."); return false; }
    Out.CoreId=Entity(Snapshot,TEXT("core_id")); Out.ConceptId=FOGContentId(Concept); Out.Grade=static_cast<int32>(Grade);
    Out.OriginSourceCoreId=Entity(Snapshot,TEXT("origin_core_id")); Snapshot->TryGetStringField(TEXT("synthesis_rule_id"),Rule);
    Out.SynthesisRuleId=FOGContentId(Rule); State=*Saved; Out.StateJson=Json(State); return Out.CoreId.IsValid();
}
FObject ContextSnapshot(const FOGStrategicRuleContext& Context)
{
    auto Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("actor_id"),Context.ActorId.ToString());
    Out->SetStringField(TEXT("core_id"),Context.SubjectId.ToString()); Out->SetStringField(TEXT("target_id"),Context.TargetId.ToString());
    Out->SetStringField(TEXT("location_id"),Context.LocationId.ToString()); Out->SetStringField(TEXT("territory_id"),Context.TerritoryId.ToString());
    Out->SetStringField(TEXT("world_tick"),LexToString(Context.WorldTick)); Out->SetObjectField(TEXT("facts"),Context.Facts);
    Out->SetObjectField(TEXT("operation_evidence"),Context.Evidence?Context.Evidence:MakeShared<FJsonObject>()); return Out;
}
bool ReadContext(const FObject& Saved,FOGOptionalPackageHost* Host,FOGStrategicRuleContext& Out,FString& Error)
{
    const FObject* Facts=nullptr; const FObject* Evidence=nullptr;
    if (!Saved || !Exact(Saved,TEXT("world_tick"),Out.WorldTick) || Out.WorldTick<0 ||
        !Saved->TryGetObjectField(TEXT("facts"),Facts) || !Saved->TryGetObjectField(TEXT("operation_evidence"),Evidence))
    { Error=TEXT("The Domain construction lost its original causal context."); return false; }
    Out.ActorId=Entity(Saved,TEXT("actor_id")); Out.SubjectId=Entity(Saved,TEXT("core_id"));
    Out.TargetId=Entity(Saved,TEXT("target_id")); Out.LocationId=Entity(Saved,TEXT("location_id")); Out.TerritoryId=Entity(Saved,TEXT("territory_id"));
    Out.Facts=*Facts; Out.Evidence=*Evidence; Out.PackageHost=Host;
    return Out.ActorId.IsValid() && Out.SubjectId.IsValid() && Out.LocationId.IsValid() && Out.TerritoryId.IsValid();
}
bool ReadRequest(const FObject& Saved,FOGDomainConceptConstructionRequest& Out,FString& Error)
{
    FString Operation;
    if (!Saved || !Saved->TryGetStringField(TEXT("operation_id"),Operation) || !FOGContentId(Operation).IsValid() || !Out.ReadInputs(Saved,Error)) return false;
    Out.ActorId=Entity(Saved,TEXT("actor_id")); Out.CoreId=Entity(Saved,TEXT("core_id")); Out.TargetId=Entity(Saved,TEXT("target_id"));
    Out.OperationId=FOGContentId(Operation); return Out.ActorId.IsValid() && Out.CoreId.IsValid();
}
bool Marker(const FObject& State,FOGEntityId& Origin,FOGEntityId& Receipt,FOGContentId& Concept,FOGContentId& Power,int64& Tick,FString& Error)
{
    const FObject* Saved=nullptr; FString Schema,ConceptText,PowerText;
    if (!State->TryGetObjectField(TEXT("constructed_power"),Saved) || !(*Saved)->TryGetStringField(TEXT("schema"),Schema) ||
        Schema!=TEXT("noworld.owned_domain_power.v1") || !(*Saved)->TryGetStringField(TEXT("concept_id"),ConceptText) ||
        !(*Saved)->TryGetStringField(TEXT("power_id"),PowerText) || !Exact(*Saved,TEXT("world_tick"),Tick) || Tick<0)
    { Error=TEXT("The owned Domain power has no exact original construction receipt."); return false; }
    Origin=Entity(*Saved,TEXT("core_id")); Receipt=Entity(*Saved,TEXT("receipt_id")); Concept=FOGContentId(ConceptText); Power=FOGContentId(PowerText);
    if (!Origin.IsValid() || !Receipt.IsValid() || !Concept.IsValid() || !Power.IsValid())
    { Error=TEXT("The owned Domain power has malformed retained identities."); return false; }
    return true;
}
bool InheritedFrom(IOGWorldStore& Store,const FOGEntityId& Current,const FOGEntityId& Origin,int64 Tick,
    int64 Created,FWork& Work,TSet<FOGEntityId>& Visiting,bool& Found,FString& Error)
{
    Found=Current==Origin && Created<=Tick; if (Current==Origin) return true;
    if (Visiting.Num()>=Work.MaximumDepth || Visiting.Contains(Current))
    { Error=TEXT("The Domain construction inheritance exceeds its source-owned acyclic lineage grant."); return false; }
    Visiting.Add(Current); ON_SCOPE_EXIT { Visiting.Remove(Current); };
    TArray<FOGDomainCoreFusionRecord> Fusions; TArray<FOGDomainCoreLineageRecord> Lineage;
    if (!Store.ListDomainCoreFusionsForResult(Current,Fusions,Error) || !Store.ListDomainCoreLineage(Current,Lineage,Error)) return false;
    for (const auto& Edge:Lineage)
    {
        if (Work.VisitedLineageEdges>=Work.MaximumLineageEdges)
        { Error=TEXT("The owned construction exhausted its source-owned inheritance edge grant."); return false; }
        ++Work.VisitedLineageEdges;
        if (Edge.ResultCoreId!=Current || Edge.SourceCoreId==Current) continue;
        const auto* Fusion=Fusions.FindByPredicate([&](const auto& Row){return Row.FusionId==Edge.FusionId && Row.ResultCoreId==Current &&
            Row.AbsorberCoreId==Current && Row.AbsorbedCoreId==Edge.SourceCoreId && Row.FusionWorldTick<=Tick && Edge.LineageRole==TEXT("absorbed");});
        if (!Fusion) continue;
        bool Includes=false;
        if (!InheritedFrom(Store,Edge.SourceCoreId,Origin,Fusion->FusionWorldTick,Created,Work,Visiting,Includes,Error)) return false;
        if (Includes) { Found=true; return true; }
    }
    return true;
}
struct FCompositionSource
{
    FOGConstructedDomainPowerSpecification Native;
    FObject Proof;
    bool Stats=false,Rules=false,Capabilities=false,Commands=false;
};
bool AddComposition(TArray<FCompositionSource>& Sources,const FOGConstructedDomainPowerSpecification& Native,
    const FObject& Proof,const FOGDomainConceptSynthesisGroup& Group,FString& Error)
{
    auto* Prior=Sources.FindByPredicate([&](const auto& Value){return Value.Native.PowerId==Native.PowerId;});
    if (!Prior) { FCompositionSource Value; Value.Native=Native; Value.Proof=Proof; Prior=&Sources.Add_GetRef(MoveTemp(Value)); }
    else if (Canonical(Prior->Proof)!=Canonical(Proof))
    { Error=TEXT("The same constituent power has conflicting exact source revisions."); return false; }
    Prior->Stats|=Group.bIncludeStatEffects; Prior->Rules|=Group.bIncludeRuleEffects;
    Prior->Capabilities|=Group.bIncludeCapabilities; Prior->Commands|=Group.bIncludeRulerCommands; return true;
}
bool Build(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGDomainConceptConstructionRequest& Request,
    const UOGDomainProfileDefinition& Profile,const FOGDomainOperationRule& Operation,const FOGStrategicRuleContext& Context,
    const FObject& Retained,FOGDomainConceptConstruction& Out,FWork& Work,FString& Error)
{
    Out={}; const auto Decline=[&](const FString& Reason)
    { if (Retained) { Error=Reason; return false; } Out.Reason=Reason; return true; };
    if (!Request.ActorId.IsValid() || !Request.CoreId.IsValid() || Request.ActorId!=Context.ActorId || Request.CoreId!=Context.SubjectId ||
        Request.TargetId!=Context.TargetId || Request.OperationId!=Operation.OperationId || !Context.Facts || Context.WorldTick<0 ||
        Operation.Kind!=EOGDomainOperationKind::TransformConcept || Operation.bAutonomous || !Operation.Concepts.IsEmpty())
    { Error=TEXT("A Concept construction needs the actual owned TransformConcept operation and canonical actor context."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Rule=Library?Cast<UOGDomainConceptSynthesisDefinition>(Library->Resolve(Operation.ConceptSynthesis.System,Operation.ConceptSynthesis.Id)):nullptr;
    if (!Reference(Operation.ConceptSynthesis,UOGDomainConceptSynthesisDefinition::SystemId()) || !Rule ||
        !Rule->ValidateDefinition(Error) || !Rule->ValidateResolvedReferences([&](FName System,const FOGContentId& Id){return Library->Resolve(System,Id);},Error))
    { if (Error.IsEmpty()) Error=TEXT("The operation's exact installed Concept construction law is unavailable."); return false; }
    Work.MaximumPowers=FMath::Min(Work.MaximumPowers,Rule->MaximumSourcePowers);
    Work.MaximumDepth=FMath::Min(Work.MaximumDepth,Rule->MaximumLineageDepth);
    Work.MaximumConcepts=FMath::Min(Work.MaximumConcepts,Rule->MaximumConceptInputs);
    Work.MaximumLineageEdges=FMath::Min(Work.MaximumLineageEdges,Rule->MaximumLineageEdges);
    if (Work.Lineage.Num()>Work.MaximumDepth || Work.VisitedLineageEdges>Work.MaximumLineageEdges)
    { Error=TEXT("Domain construction exhausted its source-owned lineage grant."); return false; }
    if (Retained && !Bounded(Retained,Rule->MaximumProofBytes,Error)) return false;
    int64 InputCount=0;
    for (const auto& Pair:Request.ConceptInputs)
    {
        if (!Rule->Groups.ContainsByPredicate([&](const auto& Group){return Group.Name==Pair.Key;})) return Decline(TEXT("A chosen Concept role is outside the actual construction law."));
        InputCount+=Pair.Value.Num();
    }
    if (InputCount>static_cast<int64>(Work.MaximumConcepts)-Work.VisitedConcepts)
    { Error=TEXT("Domain construction exhausted its source-owned input expansion grant."); return false; }
    Work.VisitedConcepts+=static_cast<int32>(InputCount);
    Out.Power=MakeShared<FOGDomainConstructedPower>(); auto Proof=MakeShared<FJsonObject>();
    FObject ProfileProvenance,RuleProvenance,ProfileNative,RuleNative;
    if (!RetainSource(Store,Host,const_cast<UOGDomainProfileDefinition&>(Profile),*Out.Power,ProfileProvenance,Error) ||
        !RetainSource(Store,Host,*Rule,*Out.Power,RuleProvenance,Error) ||
        !ExactObject(Profile.GetClass(),&Profile,ProfileNative,Error) || !ExactObject(Rule->GetClass(),Rule,RuleNative,Error)) return false;
    Proof->SetStringField(TEXT("schema"),TEXT("noworld.domain_concept_construction.v1"));
    Proof->SetObjectField(TEXT("request"),FOGDomainConceptSynthesisService::SerializeRequest(Request));
    Proof->SetStringField(TEXT("profile_id"),Profile.DefinitionId.ToString()); Proof->SetObjectField(TEXT("profile_provenance"),ProfileProvenance);
    Proof->SetObjectField(TEXT("profile_definition"),ProfileNative); Proof->SetStringField(TEXT("constructor_id"),Rule->DefinitionId.ToString());
    Proof->SetObjectField(TEXT("constructor_provenance"),RuleProvenance); Proof->SetObjectField(TEXT("constructor_definition"),RuleNative);
    if (Retained) for (const TCHAR* Field:{TEXT("request"),TEXT("profile_provenance"),TEXT("profile_definition"),TEXT("constructor_provenance"),TEXT("constructor_definition")})
    {
        const FObject* Saved=nullptr;
        if (!Retained->TryGetObjectField(Field,Saved) || Canonical(*Saved)!=Canonical(Proof->GetObjectField(Field)))
        { Error=TEXT("The Domain construction requires its exact original operation, source law and native content revision."); return false; }
    }
    FOGConstructedDomainPowerSpecification Native; FObject EnvelopeProof;
    if (!InstalledPower(Store,Host,Rule->EnvelopePower,*Out.Power,Native,EnvelopeProof,Work,Error)) return false;
    const FOGContentId EnvelopeId=Native.PowerId; Proof->SetObjectField(TEXT("envelope"),EnvelopeProof);
    Proof->SetObjectField(TEXT("context"),ContextSnapshot(Context));
    auto BudgetProof=Copy(Proof); BudgetProof->SetStringField(TEXT("receipt_id"),Request.RequestId.ToString());
    BudgetProof->SetStringField(TEXT("world_tick"),LexToString(Context.WorldTick));
    if (!Bounded(BudgetProof,Rule->MaximumProofBytes,Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* OriginalInputs=nullptr;
    if (Retained && (!Retained->TryGetArrayField(TEXT("inputs"),OriginalInputs) || OriginalInputs->Num()!=InputCount))
    { Error=TEXT("The original Concept construction lost its complete ordered input proof."); return false; }
    TArray<FOGDomainCoreConceptRecord> Current;
    if (!Retained && !Store.ListDomainCoreConcepts(Request.CoreId,Current,Error)) return false;
    TSet<FOGContentId> Seen; TArray<TSharedPtr<FJsonValue>> InputProofs,SemanticInputs;
    int64 InputEvidenceBytes=0;
    TArray<FCompositionSource> Composition; FOGDomainCoreConceptRecord GradeSource; FObject GradeState; int32 Cursor=0;
    for (const auto& Group:Rule->Groups)
    {
        const auto* Selected=Request.ConceptInputs.Find(Group.Name); const int32 Count=Selected?Selected->Num():0;
        if (Count<Group.MinimumInputs || Count>Group.MaximumInputs) return Decline(TEXT("Concept input cardinality is outside its source-owned role."));
        for (int32 Occurrence=0;Occurrence<Count;++Occurrence,++Cursor)
        {
            const auto Id=(*Selected)[Occurrence];
            if (!Id.IsValid() || Seen.Contains(Id) || (!Group.AllowedConcepts.IsEmpty() && !Group.AllowedConcepts.Contains(Id)))
                return Decline(TEXT("Concept construction requires distinct actual Concepts admitted by each source role."));
            Seen.Add(Id); FOGDomainCoreConceptRecord Concept; FObject State,Original,Snapshot;
            if (Retained)
            {
                const auto& Value=(*OriginalInputs)[Cursor]; Original=Value && Value->Type==EJson::Object?Value->AsObject():nullptr;
                FString Name,Index; const FObject* Saved=nullptr;
                if (!Original || !Original->TryGetStringField(TEXT("group"),Name) || Name!=Group.Name.ToString() ||
                    !Original->TryGetStringField(TEXT("occurrence"),Index) || Index!=LexToString(Occurrence) ||
                    !Original->TryGetObjectField(TEXT("concept"),Saved) || !ReadConcept(*Saved,Concept,State,Error) || Concept.ConceptId!=Id)
                { if (Error.IsEmpty()) Error=TEXT("The original Concept input order or identity is unavailable."); return false; }
                Snapshot=*Saved;
            }
            else
            {
                const auto* Found=Current.FindByPredicate([&](const auto& Value){return Value.ConceptId==Id;});
                if (!Found) return Decline(TEXT("A chosen Concept does not belong to the actual selected Core."));
                Concept=*Found; if (!Parse(Concept.StateJson,State,Error)) return false; Snapshot=ConceptSnapshot(Concept,State);
            }
            FString Status=TEXT("active");
            if (State->HasField(TEXT("state")) && !State->TryGetStringField(TEXT("state"),Status)) return false;
            int64 Updated=0;
            if (Concept.CoreId!=Request.CoreId || Concept.Grade<0 || Status!=TEXT("active") ||
                (State->HasField(TEXT("updated_world_tick")) && (!Exact(State,TEXT("updated_world_tick"),Updated) || Updated<0 || Updated>Context.WorldTick)))
                return Decline(TEXT("A constituent Concept is not active in this exact Core chronology."));
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("group"),Group.Name.ToString());
            Row->SetStringField(TEXT("occurrence"),LexToString(Occurrence)); Row->SetObjectField(TEXT("concept"),Snapshot);
            FObject InputEvidence=MakeShared<FJsonObject>();
            if (Retained)
            {
                const FObject* Saved=nullptr; if (!Original->TryGetObjectField(TEXT("qualification_evidence"),Saved)) return false; InputEvidence=*Saved;
            }
            else
            {
                FOGStrategicRuleContext Check=Context; Check.Facts=Copy(Context.Facts); Check.Evidence=InputEvidence;
                Check.Facts->SetObjectField(TEXT("input_concept"),Snapshot); Check.Facts->SetStringField(TEXT("input_group"),Group.Name.ToString());
                Check.Facts->SetStringField(TEXT("input_occurrence"),LexToString(Occurrence)); bool Eligible=false;
                if (!FOGStrategicRuleExecution::Evaluate(Store,Group.QualificationJson,Check,Eligible,Error)) return false;
                if (!Eligible) return Decline(TEXT("The constituent does not meet its source-owned Concept compatibility requirements."));
            }
            Row->SetObjectField(TEXT("qualification_evidence"),InputEvidence);
            TArray<FOGDefinitionReference> Powers; if (!References(State,Powers,Error)) return false;
            TArray<TSharedPtr<FJsonValue>> PowerProofs;
            for (const auto& Ref:Powers)
            {
                FOGConstructedDomainPowerSpecification Part; FObject Source;
                if (!InstalledPower(Store,Host,Ref,*Out.Power,Part,Source,Work,Error) || !AddComposition(Composition,Part,Source,Group,Error)) return false;
                PowerProofs.Add(MakeShared<FJsonValueObject>(Source));
            }
            if (State->HasField(TEXT("constructed_power")))
            {
                FOGEntityId Origin,Receipt; FOGContentId SavedConcept,SavedPower; int64 Created=0;
                if (!Marker(State,Origin,Receipt,SavedConcept,SavedPower,Created,Error) || SavedConcept!=Concept.ConceptId || Created>Context.WorldTick) return false;
                TSharedPtr<FOGDomainConstructedPower> Part;
                if (!HistoricalPower(Store,Host,Origin,SavedConcept,Receipt,Context.WorldTick,Part,Work,Error) ||
                    Part->Definition->DefinitionId!=SavedPower) return false;
                int64 ReceiptTick=0;
                if (!Exact(Part->Provenance,TEXT("world_tick"),ReceiptTick) || ReceiptTick!=Created)
                { Error=TEXT("The constructed constituent's origin clock does not match its actual receipt."); return false; }
                TSet<FOGEntityId> Visiting; bool Inherited=false;
                if (!InheritedFrom(Store,Request.CoreId,Origin,Context.WorldTick,Created,Work,Visiting,Inherited,Error)) return false;
                if (!Inherited) { Error=TEXT("A constructed constituent has no actual canonical Core inheritance."); return false; }
                auto Source=MakeShared<FJsonObject>(); Source->SetStringField(TEXT("origin_core_id"),Origin.ToString());
                Source->SetStringField(TEXT("concept_id"),SavedConcept.ToString()); Source->SetStringField(TEXT("receipt_id"),Receipt.ToString());
                FObject ExactNative; const auto PartNative=Specification(*Part->Definition);
                if (!NativeSnapshot(PartNative,ExactNative,Error)) return false;
                Source->SetObjectField(TEXT("native"),ExactNative); Source->SetStringField(TEXT("original_recipe_hash"),Part->Provenance->GetStringField(TEXT("recipe_hash")));
                if (!AddComposition(Composition,PartNative,Source,Group,Error)) return false;
                Out.Power->ConstituentConsumers.Add(Part); PowerProofs.Add(MakeShared<FJsonValueObject>(Source));
            }
            Row->SetArrayField(TEXT("powers"),PowerProofs);
            const FString RowText=Json(Row),SnapshotText=Json(Snapshot);
            const int64 NewBytes=static_cast<int64>(FTCHARToUTF8(*RowText).Length())+FTCHARToUTF8(*SnapshotText).Length();
            if (NewBytes>static_cast<int64>(Rule->MaximumProofBytes)-InputEvidenceBytes)
            { Error=TEXT("The combined Domain input evidence exceeds its source-owned proof grant."); return false; }
            InputEvidenceBytes+=NewBytes;
            if (Retained && Canonical(Row)!=Canonical(Original))
            { Error=TEXT("A constituent no longer matches its original exact native source and causal proof."); return false; }
            InputProofs.Add(MakeShared<FJsonValueObject>(Row)); SemanticInputs.Add(MakeShared<FJsonValueObject>(Snapshot));
            if (Group.Name==Rule->GradeSourceGroup && Occurrence==Rule->GradeSourceOccurrence) { GradeSource=Concept; GradeState=State; }
            FOGDomainConceptChange Change; Change.ConceptId=Concept.ConceptId; Change.Grade=Concept.Grade; Change.State=Rule->InputResultState;
            Change.PropertiesJson=Json(State); Change.Abilities=Powers; Out.InputChanges.Add(MoveTemp(Change));
        }
    }
    if (!GradeState) { Error=TEXT("The exact source Concept for the constructed grade is unavailable."); return false; }
    bool AddedMechanics=false; TArray<FString> Recipients={Native.RecipientRequirementsJson},PersonalWorlds={Native.PersonalWorldInteractionJson};
    TSet<FOGContentId> RuleEffects; for (const auto& Ref:Native.RuleEffects) RuleEffects.Add(Ref.Id);
    for (const auto& Part:Composition)
    {
        if (Part.Native.PowerId==EnvelopeId || (!Part.Stats && !Part.Rules && !Part.Capabilities && !Part.Commands)) continue;
        const bool Adds=(Part.Stats && !Part.Native.StatEffects.IsEmpty()) || (Part.Rules && !Part.Native.RuleEffects.IsEmpty()) ||
            (Part.Capabilities && !Part.Native.GrantedCapabilities.IsEmpty()) || (Part.Commands && !Part.Native.RulerCommands.IsEmpty());
        if (!Adds) continue;
        if (Part.Native.ConflictGroup!=Native.ConflictGroup || Part.Native.OverlapPolicy!=Native.OverlapPolicy ||
            FOGRulePriority::Compare(Part.Native.Priority,Native.Priority)!=0)
            return Decline(TEXT("Constituent Authority, priority or overlap requires an explicit compatible source construction law."));
        Recipients.Add(Part.Native.RecipientRequirementsJson); PersonalWorlds.Add(Part.Native.PersonalWorldInteractionJson);
        if (Part.Stats && !Part.Native.StatEffects.IsEmpty()) { Native.StatEffects.Append(Part.Native.StatEffects); AddedMechanics=true; }
        if (Part.Rules) for (const auto& Ref:Part.Native.RuleEffects)
        {
            if (RuleEffects.Contains(Ref.Id)) return Decline(TEXT("Repeated ambient rule identities have no admitted native multiplicity semantics."));
            Native.RuleEffects.Add(Ref); RuleEffects.Add(Ref.Id); AddedMechanics=true;
        }
        if (Part.Capabilities) for (const auto& Capability:Part.Native.GrantedCapabilities)
            if (!Native.GrantedCapabilities.Contains(Capability)) { Native.GrantedCapabilities.Add(Capability); AddedMechanics=true; }
        if (Part.Commands) for (const auto& Ref:Part.Native.RulerCommands)
        {
            const auto* Existing=Native.RulerCommands.FindByPredicate([&](const auto& Value){return Value.System==Ref.System && Value.Id==Ref.Id;});
            if (Existing && Existing->MinimumVersion!=Ref.MinimumVersion) return Decline(TEXT("A constructed command requires one exact compatible source reference."));
            if (!Existing) { Native.RulerCommands.Add(Ref); AddedMechanics=true; }
        }
    }
    if (!AddedMechanics) return Decline(TEXT("The selected Concepts contribute no new executable mechanics beyond the source envelope."));
    if (Native.OverlapPolicy==TEXT("exclusive") && Rule->InputResultState==TEXT("active"))
        return Decline(TEXT("Contributing Concepts would retain equal exclusive Authority beside the constructed result."));
    if (!Conjunction(Recipients,Native.RecipientRequirementsJson,Error,false) ||
        !Conjunction(PersonalWorlds,Native.PersonalWorldInteractionJson,Error,true)) return false;
    Native.PowerId={}; FObject RecipeNative; if (!NativeSnapshot(Native,RecipeNative,Error)) return false;
    auto Recipe=Copy(Proof); Recipe->RemoveField(TEXT("context")); Recipe->SetArrayField(TEXT("inputs"),InputProofs);
    // Eligibility is historical evidence; a passing clock value does not rename
    // the same owned construction. Input state and exact mechanics remain part
    // of identity, while per-attempt predicate observations remain in the proof.
    TArray<TSharedPtr<FJsonValue>> RecipeInputs;
    for (const auto& Value:InputProofs) { auto Row=Copy(Value->AsObject()); Row->RemoveField(TEXT("qualification_evidence")); RecipeInputs.Add(MakeShared<FJsonValueObject>(Row)); }
    Recipe->SetArrayField(TEXT("inputs"),RecipeInputs); Recipe->SetObjectField(TEXT("native"),RecipeNative);
    const FString Hash=IdentityHash(Recipe); Native.PowerId=FOGContentId(TEXT("domain_power:")+Hash);
    Out.ResultConcept.ConceptId=FOGContentId(TEXT("domain_synthesis:")+Hash); Out.ResultConcept.Grade=GradeSource.Grade; Out.ResultConcept.State=TEXT("active");
    Out.Power->Definition=Materialize(Native);
    if (!Out.Power->Definition->ValidateDefinition(Error) || !Out.Power->Definition->ValidateResolvedReferences(
        [&](FName System,const FOGContentId& Id){return Library->Resolve(System,Id);},Error)) return false;
    FObject MechanicalFacts; if (!ExactObject(FOGConstructedDomainPowerSpecification::StaticStruct(),&Native,MechanicalFacts,Error)) return false;
    auto ConstructionFacts=MakeShared<FJsonObject>(); ConstructionFacts->SetArrayField(TEXT("inputs"),SemanticInputs);
    ConstructionFacts->SetObjectField(TEXT("native"),MechanicalFacts); ConstructionFacts->SetNumberField(TEXT("grade"),GradeSource.Grade);
    FObject Qualification=MakeShared<FJsonObject>();
    if (Retained)
    { const FObject* Saved=nullptr; if (!Retained->TryGetObjectField(TEXT("qualification_evidence"),Saved)) return false; Qualification=*Saved; }
    else
    {
        FOGStrategicRuleContext Check=Context; Check.Facts=Copy(Context.Facts); Check.Evidence=Qualification;
        Check.Facts->SetObjectField(TEXT("construction"),ConstructionFacts); bool Eligible=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Rule->QualificationJson,Check,Eligible,Error)) return false;
        if (!Eligible) return Decline(TEXT("The actual native construction has not established its source-owned higher-order qualification."));
        if (Current.ContainsByPredicate([&](const auto& Concept){return Concept.ConceptId==Out.ResultConcept.ConceptId;}))
            return Decline(TEXT("This exact owned construction already exists; no second payment or acquisition is admitted."));
    }
    auto Properties=Copy(GradeState);
    for (const TCHAR* Field:{TEXT("state"),TEXT("abilities"),TEXT("previous"),TEXT("updated_world_tick"),TEXT("constructed_power")}) Properties->RemoveField(Field);
    auto Marker=MakeShared<FJsonObject>(); Marker->SetStringField(TEXT("schema"),TEXT("noworld.owned_domain_power.v1"));
    Marker->SetStringField(TEXT("core_id"),Request.CoreId.ToString()); Marker->SetStringField(TEXT("concept_id"),Out.ResultConcept.ConceptId.ToString());
    Marker->SetStringField(TEXT("power_id"),Native.PowerId.ToString()); Marker->SetStringField(TEXT("constructor_id"),Rule->DefinitionId.ToString());
    Properties->SetObjectField(TEXT("constructed_power"),Marker); Properties->SetArrayField(TEXT("constituent_concepts"),SemanticInputs);
    Out.ResultConcept.PropertiesJson=Json(Properties);
    Proof->SetArrayField(TEXT("inputs"),InputProofs); Proof->SetObjectField(TEXT("qualification_evidence"),Qualification);
    Proof->SetObjectField(TEXT("construction_facts"),ConstructionFacts); Proof->SetStringField(TEXT("recipe_hash"),Hash);
    Proof->SetStringField(TEXT("concept_id"),Out.ResultConcept.ConceptId.ToString()); Proof->SetStringField(TEXT("power_id"),Native.PowerId.ToString());
    FObject ResultNative; if (!NativeSnapshot(Native,ResultNative,Error)) return false; Proof->SetObjectField(TEXT("native"),ResultNative);
    FObject ResultConcept; if (!ExactObject(FOGDomainConceptChange::StaticStruct(),&Out.ResultConcept,ResultConcept,Error)) return false;
    Proof->SetObjectField(TEXT("result_concept"),ResultConcept);
    BudgetProof=Copy(Proof); BudgetProof->SetStringField(TEXT("receipt_id"),Request.RequestId.ToString());
    BudgetProof->SetStringField(TEXT("world_tick"),LexToString(Context.WorldTick));
    if (!Bounded(BudgetProof,Rule->MaximumProofBytes,Error)) return false;
    if (Retained)
    {
        auto Original=Copy(Retained); Original->RemoveField(TEXT("receipt_id")); Original->RemoveField(TEXT("world_tick"));
        if (Canonical(Original)!=Canonical(Proof))
        { Error=TEXT("Recovered Domain mechanics differ from the actual original construction receipt."); return false; }
    }
    // BuildCoreFacts can share nested condition objects with the operation.
    // Later spending and state changes must not rewrite this earlier proof.
    FObject Frozen;
    if (!Parse(Canonical(Proof),Frozen,Error)) return false;
    Out.Proof=Frozen; Out.Power->Provenance=Frozen; Out.bQualified=true; return true;
}
bool HistoricalPower(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Core,const FOGContentId& Concept,
    const FOGEntityId& ReceiptId,int64 Tick,TSharedPtr<FOGDomainConstructedPower>& Out,FWork& Work,FString& Error)
{
    Out.Reset(); const FString Key=Core.ToString()+TEXT("|")+Concept.ToString()+TEXT("|")+ReceiptId.ToString();
    if (Work.Lineage.Contains(Key) || Work.Lineage.Num()>=Work.MaximumDepth)
    { Error=TEXT("The owned Domain construction has cyclic or over-budget historical constituents."); return false; }
    Work.Lineage.Add(Key); ON_SCOPE_EXIT { Work.Lineage.Remove(Key); };
    bool Found=false; FOGWorldEvent Event; FObject Payload;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Event,Error)) return false;
    if (!Found || Event.EventType!=TEXT("domain_core.operation_resolved") || Event.PrimaryEntity!=Core || Event.WorldTick<0 || Event.WorldTick>Tick ||
        !Parse(Event.PayloadJson,Payload,Error))
    { if (Error.IsEmpty()) Error=TEXT("The owned Domain power requires its actual original operation receipt."); return false; }
    const FObject* Saved=nullptr; const FObject* RequestJson=nullptr; const FObject* ContextJson=nullptr;
    FString Schema,ProfileText,ConceptText,OperationText,ResultText; int64 Created=0;
    if (!Payload->TryGetObjectField(TEXT("concept_construction"),Saved) || !(*Saved)->TryGetStringField(TEXT("schema"),Schema) ||
        Schema!=TEXT("noworld.domain_concept_construction.v1") || !(*Saved)->TryGetStringField(TEXT("profile_id"),ProfileText) ||
        !(*Saved)->TryGetStringField(TEXT("concept_id"),ConceptText) || FOGContentId(ConceptText)!=Concept ||
        !Payload->TryGetStringField(TEXT("result_concept_id"),ResultText) || ResultText!=ConceptText ||
        Entity(*Saved,TEXT("receipt_id"))!=ReceiptId || !Exact(*Saved,TEXT("world_tick"),Created) || Created!=Event.WorldTick ||
        !(*Saved)->TryGetObjectField(TEXT("request"),RequestJson) || !(*Saved)->TryGetObjectField(TEXT("context"),ContextJson))
    { Error=TEXT("The operation receipt has no matching exact owned Concept construction."); return false; }
    FOGDomainConceptConstructionRequest Request; FOGStrategicRuleContext Context;
    if (!ReadRequest(*RequestJson,Request,Error) || !ReadContext(*ContextJson,Host,Context,Error)) return false;
    Request.RequestId=ReceiptId;
    const FObject* PayloadRequest=nullptr; const FObject* ProfileProof=nullptr; const FObject* PayloadProfile=nullptr;
    if (Request.CoreId!=Core || Context.WorldTick!=Created || Context.ActorId!=Request.ActorId || Context.SubjectId!=Core ||
        Entity(Payload,TEXT("ruler_id"))!=Request.ActorId || Entity(Payload,TEXT("core_id"))!=Core ||
        Entity(Payload,TEXT("target_id"))!=Request.TargetId || !Event.RelatedEntities.Contains(Request.ActorId) ||
        !Payload->TryGetStringField(TEXT("operation_id"),OperationText) || FOGContentId(OperationText)!=Request.OperationId ||
        !Payload->TryGetObjectField(TEXT("construction_request"),PayloadRequest) || Canonical(*PayloadRequest)!=Canonical(*RequestJson) ||
        !(*Saved)->TryGetObjectField(TEXT("profile_provenance"),ProfileProof) || !Payload->TryGetObjectField(TEXT("definition_provenance"),PayloadProfile) ||
        Canonical(*ProfileProof)!=Canonical(*PayloadProfile))
    { Error=TEXT("The retained construction does not match its canonical actor, operation and Core receipt."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Profile=Library?Cast<UOGDomainProfileDefinition>(Library->Resolve(UOGDomainProfileDefinition::SystemId(),FOGContentId(ProfileText))):nullptr;
    if (!Profile || !Profile->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The exact original Domain construction profile is unavailable for recovery."); return false; }
    const auto* Operation=Profile->Operations.FindByPredicate([&](const auto& Value){return Value.OperationId==Request.OperationId;});
    if (!Operation) { Error=TEXT("The original Domain operation is unavailable for exact recovery."); return false; }
    FOGDomainConceptConstruction Construction;
    if (!Build(Store,Host,Request,*Profile,*Operation,Context,*Saved,Construction,Work,Error) || !Construction.bQualified ||
        Construction.ResultConcept.ConceptId!=Concept) return false;
    Construction.Power->Provenance=*Saved; Out=MoveTemp(Construction.Power); return true;
}
}

bool UOGDomainConceptSynthesisDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        !Reference(EnvelopePower,UOGDomainCombatPowerDefinition::SystemId()) || Groups.IsEmpty() || GradeSourceOccurrence<0 ||
        (InputResultState!=TEXT("active") && InputResultState!=TEXT("suppressed") && InputResultState!=TEXT("lost")) ||
        MaximumSourcePowers<=0 || MaximumConceptInputs<=0 || MaximumProofBytes<=0 || MaximumLineageDepth<=0 || MaximumLineageEdges<=0 ||
        !FOGStrategicRuleExecution::ValidatePredicate(QualificationJson,Error))
    { if (Error.IsEmpty()) Error=TEXT("Domain construction needs exact source authority, an executable envelope, explicit input fate and work grants."); return false; }
    TSet<FName> Names; bool Composes=false,HasGrade=false;
    for (const auto& Group:Groups)
    {
        if (Group.Name.IsNone() || Names.Contains(Group.Name) || Group.MinimumInputs<0 || Group.MaximumInputs<=0 || Group.MinimumInputs>Group.MaximumInputs ||
            !FOGStrategicRuleExecution::ValidatePredicate(Group.QualificationJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Concept construction groups require distinct names and explicit compatibility/cardinality."); return false; }
        Names.Add(Group.Name); TSet<FOGContentId> Concepts;
        for (const auto& Id:Group.AllowedConcepts)
        { if (!Id.IsValid() || Concepts.Contains(Id)) { Error=TEXT("Allowed source Concepts must have distinct actual identities."); return false; } Concepts.Add(Id); }
        if (!Concepts.IsEmpty() && Group.MinimumInputs>Concepts.Num())
        { Error=TEXT("The constructor requires more distinct Concepts than its actual admitted choices."); return false; }
        if (Group.Name==GradeSourceGroup) HasGrade=Group.MinimumInputs>GradeSourceOccurrence;
        Composes|=Group.bIncludeStatEffects || Group.bIncludeRuleEffects || Group.bIncludeCapabilities || Group.bIncludeRulerCommands;
    }
    if (!HasGrade || !Composes) { Error=TEXT("Domain construction requires an actual grade source and supported native mechanical composition."); return false; }
    return true;
}
void UOGDomainConceptSynthesisDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{ Super::CollectRequiredDefinitions(Out); Out.Add(EnvelopePower); }
bool UOGDomainConceptSynthesisDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    const auto* Envelope=Cast<UOGDomainCombatPowerDefinition>(Resolve(EnvelopePower.System,EnvelopePower.Id));
    if (!Envelope || !Envelope->ValidateDefinition(Error) || !Envelope->ValidateResolvedReferences(Resolve,Error))
    { if (Error.IsEmpty()) Error=TEXT("The Concept construction envelope requires actual supported Domain mechanics."); return false; }
    return true;
}

bool FOGDomainConceptConstructionRequest::ReadInputs(const FObject& Payload,FString& Error)
{
    const FObject* Groups=nullptr;
    if (!Payload || !Payload->TryGetObjectField(TEXT("concept_inputs"),Groups))
    { Error=TEXT("Concept construction requires explicit named arrays of actual Core Concepts."); return false; }
    TMap<FName,TArray<FOGContentId>> Result;
    for (const auto& Pair:(*Groups)->Values)
    {
        const FName Name(*Pair.Key); const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
        if (Name.IsNone() || Result.Contains(Name) || !Pair.Value || !Pair.Value->TryGetArray(Values)) return false;
        TArray<FOGContentId> Concepts;
        for (const auto& Value:*Values)
        { FString Id; if (!Value || !Value->TryGetString(Id) || !FOGContentId(Id).IsValid()) return false; Concepts.Add(FOGContentId(Id)); }
        Result.Add(Name,MoveTemp(Concepts));
    }
    ConceptInputs=MoveTemp(Result); return true;
}
FObject FOGDomainConceptSynthesisService::SerializeRequest(const FOGDomainConceptConstructionRequest& Request)
{
    auto Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("actor_id"),Request.ActorId.ToString());
    Out->SetStringField(TEXT("core_id"),Request.CoreId.ToString()); Out->SetStringField(TEXT("target_id"),Request.TargetId.ToString());
    Out->SetStringField(TEXT("operation_id"),Request.OperationId.ToString()); auto Inputs=MakeShared<FJsonObject>();
    TArray<FName> Names; Request.ConceptInputs.GetKeys(Names); Names.Sort([](FName A,FName B){return A.ToString()<B.ToString();});
    for (FName Name:Names)
    { TArray<TSharedPtr<FJsonValue>> Values; for (const auto& Id:Request.ConceptInputs.FindChecked(Name)) Values.Add(MakeShared<FJsonValueString>(Id.ToString())); Inputs->SetArrayField(Name.ToString(),Values); }
    Out->SetObjectField(TEXT("concept_inputs"),Inputs); return Out;
}

bool FOGDomainConceptSynthesisService::Compile(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGDomainConceptConstructionRequest& Request,const UOGDomainProfileDefinition& Profile,const FOGDomainOperationRule& Operation,
    const FOGStrategicRuleContext& Context,const FObject& Retained,FOGDomainConceptConstruction& Out,FString& Error)
{
    FWork Work; return Build(Store,Host,Request,Profile,Operation,Context,Retained,Out,Work,Error);
}
bool FOGDomainConceptSynthesisService::Review(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGDomainConceptConstructionRequest& Request,int64 Tick,FOGDomainConceptConstruction& Out,FString& Error)
{
    Out={}; FOGCanonicalReadStamp Before,After;
    const bool InTransaction=Store.IsWriteTransactionActive();
    const auto ReadStamp=[&](FOGCanonicalReadStamp& Stamp)
    { return InTransaction?Store.TryGetActiveTransactionReadStamp(Stamp):Store.TryGetCanonicalReadStamp(Stamp); };
    if (!IsInGameThread() || !ReadStamp(Before))
    { Error=TEXT("Domain construction review requires a stable canonical read boundary."); return false; }
    FOGStrategicDefinitionScope Scope(Store,Host); UOGDomainProfileDefinition* Profile=nullptr;
    FOGDomainOperationRule Operation; FOGStrategicRuleContext Context; bool Eligible=false; FString Reason;
    if (!FOGDomainCoreService(Store).ReadConstructionContext(Request,Tick,Profile,Operation,Context,Eligible,Reason,Error,Host)) return false;
    FOGDomainConceptConstruction Candidate;
    if (Eligible)
    { if (!Profile || !Compile(Store,Host,Request,*Profile,Operation,Context,nullptr,Candidate,Error)) return false; }
    else Candidate.Reason=Reason;
    if (Store.IsWriteTransactionActive()!=InTransaction || !ReadStamp(After) || Before!=After)
    { Error=TEXT("The actual Core changed during Concept construction review."); return false; }
    Out=MoveTemp(Candidate); return true;
}
bool FOGDomainConceptSynthesisService::Execute(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGDomainConceptConstructionRequest& Request,int64 Tick,FOGContentId& OutConcept,FString& Error)
{
    FOGStrategicDefinitionScope Scope(Store,Host);
    return FOGDomainCoreService(Store).ExecuteConceptConstruction(Request,Tick,OutConcept,Error,Host);
}
bool FOGDomainConceptSynthesisService::ReadPower(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Core,
    const FOGContentId& Concept,int64 Tick,TSharedPtr<FOGDomainConstructedPower>& Out,FString& Error)
{
    Out.Reset(); if (!Core.IsValid() || !Concept.IsValid() || Tick<0 || !IsInGameThread())
    { Error=TEXT("Owned Domain power projection requires exact current canonical identities."); return false; }
    FOGStrategicDefinitionScope Scope(Store,Host); TArray<FOGDomainCoreConceptRecord> Concepts;
    if (!Store.ListDomainCoreConcepts(Core,Concepts,Error)) return false;
    const auto* Current=Concepts.FindByPredicate([&](const auto& Value){return Value.CoreId==Core && Value.ConceptId==Concept;});
    FObject State;
    if (!Current || !Parse(Current->StateJson,State,Error))
    { if (Error.IsEmpty()) Error=TEXT("The actual Core does not own this constructed Concept."); return false; }
    FString Status=TEXT("active"); int64 Updated=0;
    if ((State->HasField(TEXT("state")) && !State->TryGetStringField(TEXT("state"),Status)) || Status!=TEXT("active") ||
        (State->HasField(TEXT("updated_world_tick")) && (!Exact(State,TEXT("updated_world_tick"),Updated) || Updated<0 || Updated>Tick)))
    { Error=TEXT("The constructed Concept is unavailable in this active Core chronology."); return false; }
    FOGEntityId Origin,Receipt; FOGContentId SavedConcept,Power; int64 Created=0; FWork Work;
    if (!Marker(State,Origin,Receipt,SavedConcept,Power,Created,Error) || SavedConcept!=Concept || Created>Tick) return false;
    TSharedPtr<FOGDomainConstructedPower> Candidate;
    if (!HistoricalPower(Store,Host,Origin,Concept,Receipt,Tick,Candidate,Work,Error)) return false;
    int64 ReceiptTick=0; TSet<FOGEntityId> Visiting; bool Inherited=false;
    if (!Exact(Candidate->Provenance,TEXT("world_tick"),ReceiptTick) || ReceiptTick!=Created || Candidate->Definition->DefinitionId!=Power ||
        !InheritedFrom(Store,Core,Origin,Tick,Created,Work,Visiting,Inherited,Error)) return false;
    if (!Inherited) { Error=TEXT("The owned construction has no actual canonical Core inheritance."); return false; }
    Out=MoveTemp(Candidate); return true;
}
