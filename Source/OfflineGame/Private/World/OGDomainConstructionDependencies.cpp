#include "World/OGDomainConstructionDependencies.h"
#include "Content/OGDefinitionLibrary.h"
#include "Persistence/OGWorldStore.h"
#include "OGSovereigntyJson.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
FString Hash(const FString& Text)
{
    const FTCHARToUTF8 Bytes(*Text); uint8 Digest[20];
    FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest); return BytesToHex(Digest,20).ToLower();
}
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
FString Canonical(const FObject& Value)
{ return OGSovereigntyJson::Write(Ordered(MakeShared<FJsonValueObject>(Value))->AsObject()); }
FObject Object(const FObject& Parent,const TCHAR* Field)
{
    const FObject* Value=nullptr;
    return Parent && Parent->TryGetObjectField(Field,Value) && Value?*Value:FObject();
}
FOGEntityId Entity(const FObject& Parent,const TCHAR* Field)
{
    FOGEntityId Out; if (Parent) OGSovereigntyJson::Id(Parent,Field,Out); return Out;
}
FOGContentId Content(const FObject& Parent,const TCHAR* Field)
{
    FString Text; if (Parent) Parent->TryGetStringField(Field,Text); return FOGContentId(Text);
}
bool ExactTick(const FObject& Parent,const TCHAR* Field,int64& Out)
{
    FString Text; return Parent && Parent->TryGetStringField(Field,Text) &&
        LexTryParseString(Out,*Text) && Out>=0 && Text==LexToString(Out);
}
bool Parse(const FString& Text,FObject& Out)
{
    FString Ignored;
    return UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Ignored) && OGSovereigntyJson::Read(Text,Out,Ignored);
}
FString SourceIdentity(const FOGDomainConstructionPackageSource& Source)
{
    auto Value=MakeShared<FJsonObject>();
    Value->SetStringField(TEXT("receipt"),Source.ReceiptId.ToString());
    Value->SetStringField(TEXT("role"),Source.Role.ToString());
    Value->SetStringField(TEXT("definition_system"),Source.DefinitionSystem);
    Value->SetStringField(TEXT("definition_id"),Source.DefinitionId.ToString());
    Value->SetStringField(TEXT("package_id"),Source.PackageId.ToString());
    Value->SetNumberField(TEXT("version"),Source.Version); Value->SetStringField(TEXT("hash"),Source.ContentHash);
    TArray<TSharedPtr<FJsonValue>> Names;
    for (const auto& Name:Source.DefinitionSources) Names.Add(MakeShared<FJsonValueString>(Name));
    Value->SetArrayField(TEXT("definition_sources"),Names); return Canonical(Value);
}
struct FOrigin
{
    FOGEntityId Receipt,Core;
    FOGContentId Concept,Power,Constructor;
    FString RecipeHash,LineageWitness;
    int64 Tick=0;
    bool bValid=false;
};
struct FReceipt
{
    FOGEntityId Id,Core;
    FOGContentId Concept,Power,Constructor;
    int64 Tick=0;
    FString RecipeHash,Witness;
    TArray<FOGDomainConstructionPackageSource> Sources;
    TArray<FOrigin> Origins;
    TArray<FString> CurrentHolders;
    bool bValid=false;
};
bool Marker(const FObject& State,FOrigin& Out,FOGContentId& Constructor)
{
    const auto Saved=Object(State,TEXT("constructed_power")); FString Schema;
    if (!Saved || !Saved->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.owned_domain_power.v1") ||
        !ExactTick(Saved,TEXT("world_tick"),Out.Tick)) return false;
    Out.Receipt=Entity(Saved,TEXT("receipt_id")); Out.Core=Entity(Saved,TEXT("core_id"));
    Out.Concept=Content(Saved,TEXT("concept_id")); Out.Power=Content(Saved,TEXT("power_id"));
    Constructor=Content(Saved,TEXT("constructor_id"));
    Out.Constructor=Constructor;
    return Out.Receipt.IsValid() && Out.Core.IsValid() && Out.Concept.IsValid() && Out.Power.IsValid() && Constructor.IsValid();
}
bool AddProvenance(const FObject& Proof,FName Role,FReceipt& Receipt,
    const FOGContentId& ExpectedId=FOGContentId(),const FString& ExpectedSystem=FString())
{
    FOGDomainConstructionPackageSource Source; Source.ReceiptId=Receipt.Id; Source.Role=Role;
    const auto Packages=Object(Proof,TEXT("package_versions")); const TArray<TSharedPtr<FJsonValue>>* Names=nullptr;
    if (!Proof || !Packages || !Proof->TryGetStringField(TEXT("definition_system"),Source.DefinitionSystem) ||
        Source.DefinitionSystem.IsEmpty() || !Proof->TryGetArrayField(TEXT("definition_sources"),Names)) return false;
    Source.DefinitionId=Content(Proof,TEXT("definition_id"));
    if (!Source.DefinitionId.IsValid() || (ExpectedId.IsValid() && ExpectedId!=Source.DefinitionId) ||
        (!ExpectedSystem.IsEmpty() && ExpectedSystem!=Source.DefinitionSystem)) return false;
    for (const auto& Name:*Names)
    {
        FString Text; if (!Name || !Name->TryGetString(Text) || Text.IsEmpty()) return false;
        Source.DefinitionSources.Add(Text);
    }
    TArray<FString> Keys; Packages->Values.GetKeys(Keys); Keys.Sort(); bool Complete=true;
    for (const auto& Key:Keys)
    {
        const auto Entry=Object(Packages,*Key); double Version=0; FString ContentHash;
        if (!FOGContentId(Key).IsValid() || !Entry || !Entry->TryGetNumberField(TEXT("version"),Version) ||
            !FMath::IsFinite(Version) || Version<1 || Version>MAX_int32 || Version!=FMath::FloorToDouble(Version) ||
            !Entry->TryGetStringField(TEXT("hash"),ContentHash)) { Complete=false; continue; }
        auto Pin=Source; Pin.PackageId=FOGContentId(Key); Pin.Version=static_cast<int32>(Version);
        Pin.ContentHash=MoveTemp(ContentHash); Receipt.Sources.Add(MoveTemp(Pin));
    }
    return Complete;
}
bool ReadReceipt(const FOGWorldEvent& Event,const FObject& Payload,FReceipt& Out)
{
    const auto Proof=Object(Payload,TEXT("concept_construction")); FString Schema;
    const auto Request=Object(Proof,TEXT("request")); const auto PayloadRequest=Object(Payload,TEXT("construction_request"));
    const auto Context=Object(Proof,TEXT("context")); const auto Profile=Object(Proof,TEXT("profile_provenance"));
    const auto PayloadProfile=Object(Payload,TEXT("definition_provenance"));
    Out.Id=Event.EventId; Out.Core=Event.PrimaryEntity; Out.Tick=Event.WorldTick;
    auto Fingerprint=MakeShared<FJsonObject>(); Fingerprint->SetStringField(TEXT("event_id"),Out.Id.ToString());
    Fingerprint->SetStringField(TEXT("core"),Out.Core.ToString()); Fingerprint->SetStringField(TEXT("world_tick"),LexToString(Out.Tick));
    Fingerprint->SetStringField(TEXT("payload"),Hash(Event.PayloadJson));
    Out.Witness=Hash(Canonical(Fingerprint));
    int64 SavedTick=0,ContextTick=0;
    if (!Proof || !Request || !PayloadRequest || !Context || !Profile || !PayloadProfile ||
        !Proof->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.domain_concept_construction.v1") ||
        Event.EventType!=TEXT("domain_core.operation_resolved") || !Out.Id.IsValid() || !Out.Core.IsValid() || Out.Tick<0 ||
        Entity(Proof,TEXT("receipt_id"))!=Out.Id || !ExactTick(Proof,TEXT("world_tick"),SavedTick) || SavedTick!=Out.Tick ||
        !ExactTick(Context,TEXT("world_tick"),ContextTick) || ContextTick!=Out.Tick ||
        Entity(Request,TEXT("core_id"))!=Out.Core || Entity(Payload,TEXT("core_id"))!=Out.Core ||
        Entity(Context,TEXT("core_id"))!=Out.Core || !Entity(Request,TEXT("actor_id")).IsValid() ||
        Entity(Request,TEXT("actor_id"))!=Entity(Payload,TEXT("ruler_id")) ||
        Entity(Context,TEXT("actor_id"))!=Entity(Request,TEXT("actor_id")) ||
        !Event.RelatedEntities.Contains(Entity(Request,TEXT("actor_id"))) ||
        Entity(Request,TEXT("target_id"))!=Entity(Payload,TEXT("target_id")) ||
        Entity(Context,TEXT("target_id"))!=Entity(Request,TEXT("target_id")) ||
        !Content(Request,TEXT("operation_id")).IsValid() ||
        Content(Request,TEXT("operation_id"))!=Content(Payload,TEXT("operation_id")) ||
        Canonical(Request)!=Canonical(PayloadRequest) || Canonical(Profile)!=Canonical(PayloadProfile)) return false;
    Out.Concept=Content(Proof,TEXT("concept_id")); Out.Power=Content(Proof,TEXT("power_id"));
    Out.Constructor=Content(Proof,TEXT("constructor_id"));
    const auto ProfileId=Content(Proof,TEXT("profile_id"));
    if (!Out.Concept.IsValid() || !Out.Power.IsValid() || !Out.Constructor.IsValid() || !ProfileId.IsValid() ||
        Out.Concept!=Content(Payload,TEXT("result_concept_id")) ||
        !Proof->TryGetStringField(TEXT("recipe_hash"),Out.RecipeHash) || Out.RecipeHash.IsEmpty()) return false;
    Out.bValid=true; bool Complete=true;
    Complete&=AddProvenance(Profile,TEXT("profile"),Out,ProfileId,TEXT("domain_profile"));
    Complete&=AddProvenance(Object(Proof,TEXT("constructor_provenance")),TEXT("constructor"),Out,Out.Constructor,TEXT("domain_concept_synthesis"));
    Complete&=AddProvenance(Object(Object(Proof,TEXT("envelope")),TEXT("source")),TEXT("envelope"),Out);
    const TArray<TSharedPtr<FJsonValue>>* Inputs=nullptr;
    if (!Proof->TryGetArrayField(TEXT("inputs"),Inputs)) return false;
    for (const auto& Input:*Inputs)
    {
        const auto Row=Input && Input->Type==EJson::Object?Input->AsObject():FObject();
        const TArray<TSharedPtr<FJsonValue>>* Powers=nullptr;
        if (!Row || !Row->TryGetArrayField(TEXT("powers"),Powers)) { Complete=false; continue; }
        for (const auto& Power:*Powers)
        {
            const auto Value=Power && Power->Type==EJson::Object?Power->AsObject():FObject();
            if (!Value) { Complete=false; continue; }
            if (Value->HasField(TEXT("source")))
            {
                Complete&=AddProvenance(Object(Value,TEXT("source")),TEXT("input"),Out); continue;
            }
            FOrigin Origin; FOGContentId Constructor;
            if (!Marker(Object(Object(Row,TEXT("concept")),TEXT("state")),Origin,Constructor) || Origin.Tick>Out.Tick ||
                Origin.Core!=Entity(Value,TEXT("origin_core_id")) || Origin.Receipt!=Entity(Value,TEXT("receipt_id")) ||
                Origin.Concept!=Content(Value,TEXT("concept_id")) || !Object(Value,TEXT("native")) ||
                !Value->TryGetStringField(TEXT("original_recipe_hash"),Origin.RecipeHash) || Origin.RecipeHash.IsEmpty())
            { Complete=false; continue; }
            Out.Origins.Add(MoveTemp(Origin));
        }
    }
    return Complete;
}
bool Inherited(IOGWorldStore& Store,const FOGEntityId& Current,const FOrigin& Origin,int64 Tick,
    bool& Found,FString& Witness,FString& Error)
{
    Found=Current==Origin.Core && Origin.Tick<=Tick; Witness.Reset(); if (Found) return true;
    struct FStep { FOGEntityId Core; int64 Tick=0; };
    TArray<FStep> Pending; Pending.Add({Current,Tick}); TSet<FString> Visited; TArray<FString> Edges;
    for (int32 Index=0;Index<Pending.Num();++Index)
    {
        const auto Step=Pending[Index]; const FString Key=Step.Core.ToString()+TEXT(":")+LexToString(Step.Tick);
        if (Visited.Contains(Key)) continue; Visited.Add(Key);
        TArray<FOGDomainCoreLineageRecord> Lineage; TArray<FOGDomainCoreFusionRecord> Fusions;
        if (!Store.ListDomainCoreLineage(Step.Core,Lineage,Error) || !Store.ListDomainCoreFusionsForResult(Step.Core,Fusions,Error)) return false;
        for (const auto& Edge:Lineage)
        {
            if (Edge.ResultCoreId!=Step.Core || Edge.SourceCoreId==Step.Core || Edge.LineageRole!=TEXT("absorbed")) continue;
            const auto* Fusion=Fusions.FindByPredicate([&](const auto& Value)
            { return Value.FusionId==Edge.FusionId && Value.ResultCoreId==Step.Core && Value.AbsorberCoreId==Step.Core &&
                Value.AbsorbedCoreId==Edge.SourceCoreId && Value.FusionWorldTick>=Origin.Tick && Value.FusionWorldTick<=Step.Tick; });
            if (!Fusion) continue;
            auto Proof=MakeShared<FJsonObject>(); Proof->SetStringField(TEXT("fusion"),Fusion->FusionId.ToString());
            Proof->SetStringField(TEXT("result"),Step.Core.ToString()); Proof->SetStringField(TEXT("source"),Edge.SourceCoreId.ToString());
            Proof->SetStringField(TEXT("world_tick"),LexToString(Fusion->FusionWorldTick));
            Proof->SetStringField(TEXT("ordinal"),LexToString(Fusion->SequenceOrdinal));
            Proof->SetStringField(TEXT("rule"),Fusion->SynthesisRuleId.ToString());
            Proof->SetStringField(TEXT("outcome"),Fusion->OutcomeKind.ToString());
            Proof->SetStringField(TEXT("seed"),LexToString(Fusion->ResolutionSeed));
            Proof->SetStringField(TEXT("instability"),Hash(Fusion->InstabilityStateJson)); Edges.AddUnique(Canonical(Proof));
            if (Edge.SourceCoreId==Origin.Core) Found=true;
            else Pending.Add({Edge.SourceCoreId,Fusion->FusionWorldTick});
        }
    }
    Edges.Sort(); auto Proof=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> Values;
    for (const auto& Edge:Edges) Values.Add(MakeShared<FJsonValueString>(Edge));
    Proof->SetArrayField(TEXT("lineage"),Values); Witness=Hash(Canonical(Proof)); return true;
}
}

bool FOGDomainConstructionDependencies::Read(IOGWorldStore& Store,int64 WorldTick,
    const TArray<FOGContentId>& AffectedPackages,FOGDomainConstructionDependencySnapshot& Out,FString& Error)
{
    Out={}; Error.Reset(); FOGCanonicalReadStamp Before,After;
    if (!IsInGameThread() || WorldTick<0 || Store.IsWriteTransactionActive() || !Store.TryGetCanonicalReadStamp(Before))
    { Error=TEXT("Saved Domain source inspection requires stable current World state."); return false; }
    TSet<FOGContentId> Affected; for (const auto& Id:AffectedPackages) if (Id.IsValid()) Affected.Add(Id);
    FOGDomainConstructionDependencySnapshot Candidate; TMap<FOGEntityId,FReceipt> Receipts; TArray<FString> Issues;
    FOGWorldEventCursor Cursor;
    for (;;)
    {
        TArray<FOGWorldEvent> Events; FOGWorldEventCursor Next;
        // A bounded database page is not a retained-history horizon.
        if (!Store.ListWorldEventsPage(FOGEntityId(),TEXT("domain_core.operation_resolved"),false,128,Cursor,Events,Next,Error)) return false;
        for (const auto& Event:Events)
        {
            if (Event.WorldTick>WorldTick) continue;
            FObject Payload;
            if (!Parse(Event.PayloadJson,Payload))
            { Candidate.bComplete=false; Issues.Add(Event.EventId.ToString()+TEXT(":")+Hash(Event.PayloadJson)); continue; }
            if (!Payload->HasField(TEXT("concept_construction")))
            {
                if (Payload->HasField(TEXT("construction_request")) || Payload->HasField(TEXT("result_concept_id")))
                { Candidate.bComplete=false; Issues.Add(Event.EventId.ToString()+TEXT(":")+Hash(Event.PayloadJson)); }
                continue;
            }
            FReceipt Receipt;
            if (!ReadReceipt(Event,Payload,Receipt))
            { Candidate.bComplete=false; Issues.Add(Event.EventId.ToString()+TEXT(":")+Hash(Event.PayloadJson)); }
            Receipts.Add(Event.EventId,MoveTemp(Receipt));
        }
        if (!Next.EventId.IsValid()) break;
        if (Events.IsEmpty() || (Cursor.EventId.IsValid() && (Next.WorldTick>Cursor.WorldTick ||
            (Next.WorldTick==Cursor.WorldTick && Next.EventId.ToString()>=Cursor.EventId.ToString()))))
        { Error=TEXT("Saved Domain receipt traversal did not advance."); return false; }
        Cursor=Next;
    }
    TMap<FOGEntityId,TArray<FOGEntityId>> Dependents;
    for (auto& Pair:Receipts)
    {
        auto& Receipt=Pair.Value;
        for (auto& Origin:Receipt.Origins)
        {
            const auto* Actual=Receipts.Find(Origin.Receipt);
            Origin.bValid=Receipt.bValid && Actual && Actual->bValid && Actual->Core==Origin.Core &&
                Actual->Concept==Origin.Concept && Actual->Power==Origin.Power && Actual->Tick==Origin.Tick &&
                Actual->Constructor==Origin.Constructor && Actual->Tick<=Receipt.Tick &&
                Actual->RecipeHash==Origin.RecipeHash && Origin.Receipt!=Receipt.Id;
            if (Origin.bValid)
            {
                bool bInherited=false;
                if (!Inherited(Store,Receipt.Core,Origin,Receipt.Tick,bInherited,Origin.LineageWitness,Error)) return false;
                Origin.bValid=bInherited;
            }
            if (!Origin.bValid) { Candidate.bComplete=false; Issues.Add(Receipt.Witness); continue; }
            Dependents.FindOrAdd(Origin.Receipt).AddUnique(Receipt.Id);
        }
    }
    // Detect cyclic receipt ancestry independently of shared, legitimate parents.
    TMap<FOGEntityId,int32> Remaining; TArray<FOGEntityId> Leaves; TSet<FOGEntityId> Removed;
    for (const auto& Pair:Receipts)
    {
        TSet<FOGEntityId> Parents;
        for (const auto& Origin:Pair.Value.Origins) if (Origin.bValid) Parents.Add(Origin.Receipt);
        Remaining.Add(Pair.Key,Parents.Num()); if (Parents.IsEmpty()) Leaves.Add(Pair.Key);
    }
    for (int32 Index=0;Index<Leaves.Num();++Index)
    {
        const auto Id=Leaves[Index]; if (Removed.Contains(Id)) continue; Removed.Add(Id);
        if (const auto* Children=Dependents.Find(Id)) for (const auto& Child:*Children)
            if (--Remaining.FindChecked(Child)==0) Leaves.Add(Child);
    }
    for (auto& Pair:Receipts) if (!Removed.Contains(Pair.Key))
    {
        Candidate.bComplete=false; Issues.Add(Pair.Value.Witness);
        for (auto& Origin:Pair.Value.Origins) if (!Removed.Contains(Origin.Receipt)) Origin.bValid=false;
    }
    Dependents.Reset();
    for (const auto& Pair:Receipts) for (const auto& Origin:Pair.Value.Origins)
        if (Origin.bValid) Dependents.FindOrAdd(Origin.Receipt).AddUnique(Pair.Key);

    TArray<FOGEntityId> CoreIds;
    if (!Store.ListEntityIdsByKind(TEXT("domain_core"),CoreIds,Error)) return false;
    CoreIds.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:CoreIds)
    {
        bool Found=false; FOGDomainCoreRecord Core;
        if (!Store.TryReadDomainCore(Id,Found,Core,Error)) return false;
        if (!Found || Core.CreatedWorldTick>WorldTick) continue;
        TArray<FOGDomainCoreConceptRecord> Concepts;
        if (!Store.ListDomainCoreConcepts(Id,Concepts,Error)) return false;
        for (const auto& Concept:Concepts)
        {
            FObject State; const FString StateWitness=Id.ToString()+TEXT(":")+Concept.ConceptId.ToString()+TEXT(":")+Hash(Concept.StateJson);
            if (!Parse(Concept.StateJson,State)) { Candidate.bComplete=false; Issues.Add(StateWitness); continue; }
            if (!State->HasField(TEXT("constructed_power"))) continue;
            int64 Updated=0;
            if (State->HasField(TEXT("updated_world_tick")))
            {
                if (!ExactTick(State,TEXT("updated_world_tick"),Updated))
                { Candidate.bComplete=false; Issues.Add(StateWitness); continue; }
                if (Updated>WorldTick) continue;
            }
            FOrigin Origin; FOGContentId Constructor;
            if (!Marker(State,Origin,Constructor)) { Candidate.bComplete=false; Issues.Add(StateWitness); continue; }
            if (Origin.Tick>WorldTick) continue;
            auto* Receipt=Receipts.Find(Origin.Receipt);
            if (Concept.CoreId!=Id || !Receipt || !Receipt->bValid || Origin.Core!=Receipt->Core ||
                Origin.Concept!=Concept.ConceptId || Origin.Concept!=Receipt->Concept || Origin.Power!=Receipt->Power ||
                Constructor!=Receipt->Constructor || Origin.Tick!=Receipt->Tick)
            { Candidate.bComplete=false; Issues.Add(StateWitness); continue; }
            bool bInherited=false; FString Lineage;
            if (!Inherited(Store,Id,Origin,WorldTick,bInherited,Lineage,Error)) return false;
            if (!bInherited) { Candidate.bComplete=false; Issues.Add(StateWitness+TEXT(":")+Lineage); continue; }
            auto Holder=MakeShared<FJsonObject>(); Holder->SetStringField(TEXT("core"),Id.ToString());
            Holder->SetStringField(TEXT("concept"),Concept.ConceptId.ToString()); Holder->SetStringField(TEXT("state"),StateWitness);
            Holder->SetNumberField(TEXT("grade"),Concept.Grade); Holder->SetStringField(TEXT("origin"),Concept.OriginSourceCoreId.ToString());
            Holder->SetStringField(TEXT("synthesis"),Concept.SynthesisRuleId.ToString()); Holder->SetStringField(TEXT("lineage"),Lineage);
            Holder->SetNumberField(TEXT("lifecycle"),static_cast<int32>(Core.Lifecycle));
            Holder->SetStringField(TEXT("controller"),Core.ControllerRulerId.ToString());
            Receipt->CurrentHolders.Add(Canonical(Holder));
        }
    }

    TSet<FOGEntityId> Relevant; TArray<FOGEntityId> Pending;
    for (const auto& Pair:Receipts)
        if (Pair.Value.Sources.ContainsByPredicate([&](const auto& Source){return Affected.Contains(Source.PackageId);}))
        { Relevant.Add(Pair.Key); Pending.Add(Pair.Key); }
    // A surviving construction can require a package only through an original
    // constituent's receipt. Walk these actual links back to every consumer.
    for (int32 Index=0;Index<Pending.Num();++Index)
        if (const auto* Children=Dependents.Find(Pending[Index])) for (const auto& Child:*Children)
            if (!Relevant.Contains(Child)) { Relevant.Add(Child); Pending.Add(Child); }
    // Retain every exact source needed by those constructions, while leaving
    // the host's actual deactivation set untouched.
    for (int32 Index=0;Index<Pending.Num();++Index)
        for (const auto& Origin:Receipts.FindChecked(Pending[Index]).Origins)
            if (Origin.bValid && !Relevant.Contains(Origin.Receipt)) { Relevant.Add(Origin.Receipt); Pending.Add(Origin.Receipt); }
    Pending.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    auto Snapshot=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> Rows; TSet<FOGContentId> Packages;
    for (const auto& Id:Pending)
    {
        const auto& Receipt=Receipts.FindChecked(Id); Candidate.bHasRetainedReceipts=true;
        Candidate.bHasCurrentMarkers|=!Receipt.CurrentHolders.IsEmpty();
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("receipt"),Id.ToString());
        Row->SetStringField(TEXT("source"),Receipt.Witness); auto Holders=Receipt.CurrentHolders; Holders.Sort();
        TArray<FString> OriginIdentities;
        for (const auto& Origin:Receipt.Origins)
        {
            auto Link=MakeShared<FJsonObject>(); Link->SetStringField(TEXT("receipt"),Origin.Receipt.ToString());
            Link->SetStringField(TEXT("lineage"),Origin.LineageWitness); Link->SetBoolField(TEXT("valid"),Origin.bValid);
            OriginIdentities.Add(Canonical(Link));
        }
        OriginIdentities.Sort(); TArray<TSharedPtr<FJsonValue>> Origins;
        for (const auto& Origin:OriginIdentities) Origins.Add(MakeShared<FJsonValueString>(Origin));
        Row->SetArrayField(TEXT("origins"),Origins);
        TArray<TSharedPtr<FJsonValue>> Current;
        for (const auto& Holder:Holders) Current.Add(MakeShared<FJsonValueString>(Holder));
        Row->SetArrayField(TEXT("current"),Current); Rows.Add(MakeShared<FJsonValueObject>(Row));
        for (const auto& Source:Receipt.Sources) { Candidate.Sources.Add(Source); Packages.Add(Source.PackageId); }
    }
    Candidate.Sources.Sort([](const auto& A,const auto& B){return SourceIdentity(A)<SourceIdentity(B);});
    Candidate.Packages=Packages.Array();
    Candidate.Packages.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    Issues.Sort(); TArray<TSharedPtr<FJsonValue>> Unknown;
    for (const auto& Issue:Issues) Unknown.Add(MakeShared<FJsonValueString>(Issue));
    Snapshot->SetArrayField(TEXT("receipts"),Rows); Snapshot->SetArrayField(TEXT("unresolved"),Unknown);
    Snapshot->SetBoolField(TEXT("complete"),Candidate.bComplete); Candidate.SourceWitness=Hash(Canonical(Snapshot));
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("Saved Domain dependencies changed during inspection."); return false; }
    Out=MoveTemp(Candidate); return true;
}
