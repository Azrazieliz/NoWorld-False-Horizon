#include "OGAdvancementAnatomy.h"
#include "Characters/OGCharacterConstitution.h"
#include "Content/OGSystemBindingComponent.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "World/OGPhysicalItemStack.h"
#include "../World/OGSovereigntyJson.h"

namespace OGAdvancementAnatomy
{
using namespace OGSovereigntyJson;

namespace
{
bool StateOf(const IOGWorldStore& Store,const FOGEntityId& Subject,FName& Kind,FString& State,FString& Error)
{
    bool Found=false; int64 Revision=0;
    if (!Store.TryReadEntity(Subject,Found,Kind,State,Revision,Error)) return false;
    if (!Found) { Error=TEXT("The individual's physical state is no longer available."); return false; }
    return true;
}

bool SameId(const TSharedPtr<FJsonObject>& Object,const TCHAR* Field,const FOGEntityId& Expected)
{
    FOGEntityId Actual;
    return Object && Id(Object,Field,Actual) && Actual==Expected;
}

bool Field(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,TSharedPtr<FJsonObject>& Value)
{
    const TSharedPtr<FJsonObject>* ChildValue=nullptr;
    if (!Object || !Object->TryGetObjectField(Key,ChildValue) || !ChildValue || !*ChildValue) return false;
    Value=*ChildValue;
    return true;
}

bool Invalid(FString& Error)
{
    if (Error.IsEmpty()) Error=TEXT("The physical change cannot be traced to its approved development and original body.");
    return false;
}

bool Ordered(const IOGWorldStore& Store,const FOGEntityId& Before,const FOGEntityId& After,FString& Error)
{
    bool Comparable=false,Earlier=false;
    return Before!=After && Store.WasEventAppendedBefore(Before,After,Comparable,Earlier,Error) && Comparable && Earlier;
}
}

bool HasProjection(IOGWorldStore& Store,const FOGEntityId& Subject,bool& Declared,FString& Error)
{
    Declared=false;
    FName Kind; FString State; FOGContentId Profile; bool Available=false;
    if (!StateOf(Store,Subject,Kind,State,Error) ||
        !UOGSystemBindingComponent::ResolveCanonicalProfile(Store,Subject,State,Profile,Error,&Available)) return false;
    // Legacy mechanical-only individuals may have no installed composition.
    // They cannot acquire a native body witness through this path.
    if (!Available || !Profile.IsValid()) return true;
    TArray<FOGSystemBindingEntry> Bindings;
    if (!UOGSystemBindingComponent::ResolveCanonicalBindings(Store,Subject,State,Bindings,Error)) return false;
    Declared=Bindings.ContainsByPredicate([](const auto& Entry){return Entry.Definition.System==TEXT("constitution");});
    return true;
}

bool Changed(const FOGCommittedCharacterConstitution& Before,const FOGCommittedCharacterConstitution& After)
{
    return Before.bHasConstitution!=After.bHasConstitution || Before.EntityKind!=After.EntityKind ||
        Before.DefinitionId!=After.DefinitionId || Before.ProfileId!=After.ProfileId ||
        Before.Projection.BodyPlanId!=After.Projection.BodyPlanId ||
        Before.Projection.PresentParts!=After.Projection.PresentParts ||
        Before.Projection.Capabilities!=After.Projection.Capabilities;
}

bool ReadInjury(const IOGWorldStore& Store,const FOGEntityId& Subject,int64 Tick,FJsonObject& Out,FString& Error)
{
    FName Kind; FString State; TSharedPtr<FJsonObject> Entity;
    if (!StateOf(Store,Subject,Kind,State,Error) || !Read(State,Entity,Error) ||
        !FOGFoundationCharacterRuntime::ValidateInjuryObservationTick(*Entity,Tick,Error)) return false;
    const bool Recorded=Entity->HasField(TEXT("injury_state")) || Entity->HasField(TEXT("injury_severity_bps"));
    Out.SetBoolField(TEXT("recorded"),Recorded);
    if (!Recorded) return true;
    FString Name; int64 Severity=-1;
    if (!Entity->TryGetStringField(TEXT("injury_state"),Name) || Name.IsEmpty() ||
        !Integer(Entity,TEXT("injury_severity_bps"),Severity,-1) || Severity<0 || Severity>10000)
    { Error=TEXT("The prior injury has no exact state and severity."); return false; }
    Out.SetStringField(TEXT("state"),Name); Out.SetNumberField(TEXT("severity_bps"),Severity);
    return true;
}

bool Describe(IOGWorldStore& Store,const FOGEntityId& Subject,int64 Tick,
    const FOGCommittedCharacterConstitution& State,FJsonObject& Out,bool& Supported,FString& Error)
{
    Supported=true;
    Out.SetStringField(TEXT("profile_id"),State.ProfileId.ToString());
    Out.SetStringField(TEXT("constitution_id"),State.DefinitionId.ToString());
    Out.SetStringField(TEXT("body_plan_id"),State.Projection.BodyPlanId.ToString());
    TArray<TSharedPtr<FJsonValue>> Parts,Capabilities,Unavailable,Slots;
    auto PartRules=MakeShared<FJsonObject>(),CapabilityRules=MakeShared<FJsonObject>();
    for (const auto& Part:State.Projection.PresentParts)
        Parts.Add(MakeShared<FJsonValueString>(Part.ToString()));
    for (const auto& Name:State.Projection.Capabilities)
        Capabilities.Add(MakeShared<FJsonValueString>(Name.ToString()));
    for (const auto& Rule:State.Projection.PartCauses)
        PartRules->SetStringField(Rule.Key.ToString(),Rule.Value.ToString());
    for (const auto& Rule:State.Projection.CapabilityCauses)
        CapabilityRules->SetStringField(Rule.Key.ToString(),Rule.Value.ToString());
    auto Missing=State.Projection.UnavailableEquipmentSlots.Array();
    Missing.Sort([](const auto& A,const auto& B){return A.Value<B.Value;});
    for (const auto& Slot:Missing)
        Unavailable.Add(MakeShared<FJsonValueString>(Slot.ToString()));
    TArray<FOGEquipmentBindingRecord> Worn;
    if (!Store.ListEquipmentBindings(Subject,Worn,Error)) return false;
    Worn.Sort([](const auto& A,const auto& B){return A.SlotId.Value<B.SlotId.Value;});
    TSet<FOGContentId> Seen;
    for (const auto& Binding:Worn)
    {
        FOGItemInstanceRecord Item; bool Found=false,Available=false;
        if (Binding.WearerEntityId!=Subject || !Binding.SlotId.IsValid() || Seen.Contains(Binding.SlotId) ||
            !FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(Store,Binding,Error) ||
            !Store.TryReadItemInstance(Binding.ItemId,Found,Item,Error) || !Found ||
            Item.ItemId!=Binding.ItemId || !Item.OwnerEntityId.IsValid() || !Item.DefinitionId.IsValid() ||
            !FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error) || !Available)
        { if (Error.IsEmpty()) Error=TEXT("The original worn item and its custody are not current."); return false; }
        Seen.Add(Binding.SlotId);
        if (State.Projection.UnavailableEquipmentSlots.Contains(Binding.SlotId)) Supported=false;
        auto Record=MakeShared<FJsonObject>();
        Record->SetStringField(TEXT("item_id"),Binding.ItemId.ToString());
        Record->SetStringField(TEXT("slot_id"),Binding.SlotId.ToString());
        Record->SetStringField(TEXT("owner_id"),Item.OwnerEntityId.ToString());
        Record->SetStringField(TEXT("item_definition_id"),Item.DefinitionId.ToString());
        Slots.Add(MakeShared<FJsonValueObject>(Record));
    }
    Out.SetArrayField(TEXT("parts"),MoveTemp(Parts)); Out.SetArrayField(TEXT("capabilities"),MoveTemp(Capabilities));
    Out.SetObjectField(TEXT("part_causes"),PartRules); Out.SetObjectField(TEXT("capability_causes"),CapabilityRules);
    Out.SetArrayField(TEXT("unavailable_slots"),MoveTemp(Unavailable));
    Out.SetArrayField(TEXT("retained_slots"),MoveTemp(Slots));
    return true;
}

namespace
{
bool SameSlots(const TSharedPtr<FJsonObject>& Before,const TSharedPtr<FJsonObject>& After)
{
    const TArray<TSharedPtr<FJsonValue>>* Original=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Current=nullptr;
    if (!Before->TryGetArrayField(TEXT("retained_slots"),Original) || !Original ||
        !After->TryGetArrayField(TEXT("retained_slots"),Current) || !Current ||
        Original->Num()!=Current->Num()) return false;
    for (int32 Index=0;Index<Original->Num();++Index)
    {
        const auto& A=(*Original)[Index]; const auto& B=(*Current)[Index];
        const TSharedPtr<FJsonObject>* Left=nullptr; const TSharedPtr<FJsonObject>* Right=nullptr;
        if (!A || !B || !A->TryGetObject(Left) || !B->TryGetObject(Right) ||
            !Left || !Right || !*Left || !*Right) return false;
        for (const TCHAR* Key:{TEXT("slot_id"),TEXT("item_id"),TEXT("owner_id"),TEXT("item_definition_id")})
        {
            FString First,Last;
            if (!(*Left)->TryGetStringField(Key,First) || First.IsEmpty() || !(*Right)->TryGetStringField(Key,Last) ||
                !First.Equals(Last,ESearchCase::CaseSensitive)) return false;
        }
    }
    return true;
}

bool InspectNative(const TSharedPtr<FJsonObject>& Before,const TSharedPtr<FJsonObject>& After,
    const FOGWorldEvent& Receipt,bool InEncounter)
{
    TSharedPtr<FJsonObject> Native;
    FString Schema; bool Resident=false;
    if (!Field(After,TEXT("prepared_native_parts"),Native) ||
        !SameId(Native,TEXT("transition_id"),Receipt.EventId) || !SameId(Native,TEXT("entity_id"),Receipt.PrimaryEntity) ||
        !Native->TryGetBoolField(TEXT("resident"),Resident) || !Native->TryGetStringField(TEXT("schema"),Schema)) return false;
    for (const TCHAR* Key:{TEXT("profile_id"),TEXT("constitution_id"),TEXT("body_plan_id")})
    {
        FString A,B,C;
        if (!Before->TryGetStringField(Key,A) || A.IsEmpty() || !After->TryGetStringField(Key,B) ||
            !Native->TryGetStringField(FCString::Strcmp(Key,TEXT("constitution_id"))==0?TEXT("definition_id"):Key,C) ||
            !A.Equals(B,ESearchCase::CaseSensitive) || !A.Equals(C,ESearchCase::CaseSensitive)) return false;
    }
    TArray<FString> First,Last,Capabilities,NativeCapabilities;
    if (!Before->TryGetStringArrayField(TEXT("parts"),First) || !After->TryGetStringArrayField(TEXT("parts"),Last) ||
        !After->TryGetStringArrayField(TEXT("capabilities"),Capabilities)) return false;
    if (!Resident)
        return !InEncounter && Schema==TEXT("noworld.deferred_native_anatomy.v1") && !Native->HasField(TEXT("parts"));
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    FString Generation; uint64 Counter=0; int64 Revision=-1;
    if (Schema!=TEXT("noworld.prepared_native_anatomy.v2") ||
        !Native->TryGetStringField(TEXT("binding_generation_exact"),Generation) ||
        !LexTryParseString(Counter,*Generation) || Generation!=LexToString(Counter) ||
        !Integer(Native,TEXT("definition_revision_exact"),Revision,-1) || Revision<0 ||
        !Native->TryGetArrayField(TEXT("parts"),Rows) || !Rows ||
        !Native->TryGetStringArrayField(TEXT("capabilities"),NativeCapabilities) ||
        Capabilities!=NativeCapabilities) return false;
    TSet<FString> ChangedParts,VisibleParts,Tags;
    for (const auto& Id:First) if (!Last.Contains(Id)) ChangedParts.Add(Id);
    for (const auto& Id:Last) if (!First.Contains(Id)) ChangedParts.Add(Id);
    for (const auto& Value:*Rows)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr;
        FString Part,Tag,Asset; bool Was=false,Now=false,Visible=false;
        if (!Value || !Value->TryGetObject(Row) || !Row || !*Row ||
            !(*Row)->TryGetStringField(TEXT("part_id"),Part) || !ChangedParts.Contains(Part) ||
            !(*Row)->TryGetStringField(TEXT("native_tag"),Tag) || Tag.IsEmpty() || Tags.Contains(Tag) ||
            !(*Row)->TryGetBoolField(TEXT("present_before"),Was) || Was!=First.Contains(Part) ||
            !(*Row)->TryGetBoolField(TEXT("present_after"),Now) || Now!=Last.Contains(Part) ||
            !(*Row)->TryGetBoolField(TEXT("visible_when_present"),Visible)) return false;
        Tags.Add(Tag);
        if (Visible && (*Row)->TryGetStringField(TEXT("native_asset"),Asset) && !Asset.IsEmpty()) VisibleParts.Add(Part);
    }
    return VisibleParts.Num()==ChangedParts.Num();
}
}

bool VerifyReceipt(const IOGWorldStore& Store,const FOGWorldEvent& Receipt,
    const TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    if (!Payload) return Invalid(Error);
    if (!Payload->HasField(TEXT("physical_transition_id"))) return true; // legacy or wholly mechanical
    const auto& Subject=Receipt.PrimaryEntity;
    const auto& Transition=Receipt.EventId;
    const bool InEncounter=Payload->HasField(TEXT("live_development"));
    FOGEntityId Source,Qualification,Previous; TSharedPtr<FJsonObject> Admission,Before,After,Request;
    FString Definition,Schema;
    if (!Transition.IsValid() || !Subject.IsValid() || Receipt.EventType!=TEXT("character.advancement_applied") ||
        !SameId(Payload,TEXT("physical_transition_id"),Transition) || !SameId(Payload,TEXT("subject_id"),Subject) ||
        !Field(Payload,TEXT("request"),Request) || !SameId(Request,TEXT("subject_id"),Subject) ||
        !Id(Payload,TEXT("source_event_id"),Source) || !Receipt.RelatedEntities.Contains(Source) ||
        !SameId(Request,TEXT("source_event_id"),Source) || !Id(Payload,TEXT("qualification_receipt_id"),Qualification) ||
        Qualification!=StableId(TEXT("character_advancement_qualification"),Transition.ToString()) ||
        !Receipt.RelatedEntities.Contains(Qualification) || !Payload->TryGetStringField(TEXT("definition_id"),Definition) ||
        !Field(Payload,InEncounter?TEXT("live_development"):TEXT("physical_development"),Admission) ||
        !Admission->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.advancement_anatomy.v1") ||
        !SameId(Admission,TEXT("transition_id"),Transition) || !SameId(Admission,TEXT("subject_id"),Subject) ||
        !Field(Admission,TEXT("before"),Before) || !Field(Admission,TEXT("after"),After) ||
        !SameSlots(Before,After) || !InspectNative(Before,After,Receipt,InEncounter)) return Invalid(Error);
    if (InEncounter)
    {
        FOGEntityId Battle,Predecessor; FOGWorldEvent Event; bool Found=false;
        if (!Id(Admission,TEXT("battle_id"),Battle) || !Id(Admission,TEXT("combat_receipt_id"),Predecessor) ||
            !Store.TryReadWorldEvent(Predecessor,Found,Event,Error) || !Found || Event.EventId!=Predecessor ||
            !Event.RelatedEntities.Contains(Battle) || Event.WorldTick>Receipt.WorldTick ||
            !Ordered(Store,Predecessor,Transition,Error)) return Invalid(Error);
        for (const TCHAR* Key:{TEXT("identity_id"),TEXT("version_id"),TEXT("life_id"),TEXT("maximum_hp_exact")})
        {
            FString A,B;
            if (!Before->TryGetStringField(Key,A) || !After->TryGetStringField(Key,B) ||
                !A.Equals(B,ESearchCase::CaseSensitive)) return Invalid(Error);
        }
    }
    if (Admission->HasField(TEXT("previous_transition_id")))
    {
        FOGWorldEvent Prior; bool Found=false; TSharedPtr<FJsonObject> PreviousPayload;
        if (!Id(Admission,TEXT("previous_transition_id"),Previous) ||
            !Store.TryReadWorldEvent(Previous,Found,Prior,Error) || !Found || Prior.EventId!=Previous ||
            Prior.PrimaryEntity!=Subject || Prior.EventType!=Receipt.EventType || Prior.WorldTick>Receipt.WorldTick ||
            !Read(Prior.PayloadJson,PreviousPayload,Error) || !SameId(PreviousPayload,TEXT("physical_transition_id"),Previous) ||
            !Ordered(Store,Previous,Transition,Error)) return Invalid(Error);
    }
    const TArray<TSharedPtr<FJsonValue>>* Operations=nullptr;
    if (!Payload->TryGetArrayField(TEXT("operations"),Operations) || !Operations || Operations->IsEmpty()) return Invalid(Error);
    for (int32 Index=0;Index<Operations->Num();++Index)
    {
        const auto& Value=(*Operations)[Index]; const TSharedPtr<FJsonObject>* Action=nullptr;
        const auto Operation=StableId(TEXT("character_advancement_operation"),Transition.ToString()+TEXT(":")+LexToString(Index));
        if (!Value || !Value->TryGetObject(Action) || !Action || !SameId(*Action,TEXT("operation_id"),Operation))
            return Invalid(Error);
    }
    FOGWorldEvent Qualified; bool Found=false; TSharedPtr<FJsonObject> Evidence; FString QualifiedDefinition;
    if (!Store.TryReadWorldEvent(Qualification,Found,Qualified,Error) || !Found || Qualified.EventId!=Qualification ||
        Qualified.WorldTick!=Receipt.WorldTick || Qualified.PrimaryEntity!=Subject ||
        Qualified.EventType!=TEXT("character.advancement_qualified") || !Qualified.RelatedEntities.Contains(Source) ||
        !Read(Qualified.PayloadJson,Evidence,Error) || !SameId(Evidence,TEXT("subject_id"),Subject) ||
        !SameId(Evidence,TEXT("source_event_id"),Source) || !Evidence->TryGetStringField(TEXT("definition_id"),QualifiedDefinition) ||
        !QualifiedDefinition.Equals(Definition,ESearchCase::CaseSensitive) || !Ordered(Store,Qualification,Transition,Error))
        return Invalid(Error);
    return true;
}

bool VerifyRetained(const IOGWorldStore& Store,const FOGEntityId& Subject,const FString& State,int64 Tick,
    FOGEntityId& Transition,FString& Error)
{
    Transition={};
    TSharedPtr<FJsonObject> Entity,Physical;
    if (!Read(State,Entity,Error)) return false;
    if (!Entity->HasField(TEXT("physical_development"))) return true;
    if (!Field(Entity,TEXT("physical_development"),Physical)) return Invalid(Error);
    if (!Physical->HasField(TEXT("native_transition_id")) && !Physical->HasField(TEXT("native_transition_tick_exact")))
        return true; // older development_provenance is not a native preparation claim
    FOGWorldEvent Event; bool Found=false; TSharedPtr<FJsonObject> Payload; int64 Observed=-1;
    if (!Id(Physical,TEXT("native_transition_id"),Transition) ||
        !Integer(Physical,TEXT("native_transition_tick_exact"),Observed,-1) || Observed<0 || Observed>Tick ||
        !Store.TryReadWorldEvent(Transition,Found,Event,Error) || !Found || Event.EventId!=Transition ||
        Event.PrimaryEntity!=Subject || Event.WorldTick!=Observed || !Read(Event.PayloadJson,Payload,Error) ||
        !SameId(Payload,TEXT("physical_transition_id"),Transition) || !VerifyReceipt(Store,Event,Payload,Error))
        return Invalid(Error);
    return true;
}

bool Link(IOGWorldStore& Store,const FOGEntityId& Subject,const FOGEntityId& Transition,
    int64 Tick,FJsonObject& Admission,FString& Error)
{
    FName Kind; FString State; TSharedPtr<FJsonObject> Entity; FOGEntityId Previous;
    if (!StateOf(Store,Subject,Kind,State,Error) || !VerifyRetained(Store,Subject,State,Tick,Previous,Error) ||
        !Read(State,Entity,Error) || Previous==Transition) return Invalid(Error);
    Admission.SetStringField(TEXT("schema"),TEXT("noworld.advancement_anatomy.v1"));
    Admission.SetStringField(TEXT("transition_id"),Transition.ToString());
    Admission.SetStringField(TEXT("subject_id"),Subject.ToString());
    if (Previous.IsValid()) Admission.SetStringField(TEXT("previous_transition_id"),Previous.ToString());
    auto Physical=Child(Entity,TEXT("physical_development"));
    Physical->SetStringField(TEXT("native_transition_id"),Transition.ToString());
    PutInteger(Physical,TEXT("native_transition_tick_exact"),Tick);
    return Store.UpsertEntity(Subject,Kind,Tick,Write(Entity),Error);
}
}
