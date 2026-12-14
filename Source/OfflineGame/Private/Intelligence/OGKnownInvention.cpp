#include "OGKnownInvention.h"
#include "Narrative/OGNarrativeFingerprint.h"
#include "Progression/OGCharacterAdvancementDefinition.h"
#include "Progression/OGSkillSynthesisDefinition.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGDomainConceptSynthesis.h"
#include "World/OGSovereigntyDefinitions.h"

namespace OGKnownInvention
{
namespace
{
FString Field(const FObject& Object,const TCHAR* Name)
{ FString Value; if (Object) Object->TryGetStringField(Name,Value); return Value; }

FObject Child(const FObject& Object,const TCHAR* Name)
{
    const FObject* Value=nullptr;
    return Object && Object->TryGetObjectField(Name,Value) && Value?*Value:FObject();
}
bool Invalid(FString& Error)
{
    if (Error.IsEmpty()) Error=TEXT("Personal construction requires its exact discovered source, input grammar and actor authority.");
    return false;
}

bool Dynamic(const FOperator& Op)
{
    return Op.Effects.ContainsByPredicate([](const auto& E)
    { return E.PayloadJson.Contains(TEXT("$discovery."),ESearchCase::CaseSensitive); });
}

bool AcquiredPair(const UOGIntelligenceDefinition& D)
{
    const auto* A=D.OperativeRoles.FindByPredicate([](const auto& Role){return Role.Role==TEXT("construction_reasoner");});
    const auto* B=D.OperativeRoles.FindByPredicate([](const auto& Role){return Role.Role==TEXT("construction_critic");});
    return A && B && A->Interface==TEXT("noworld.creative-problem.v1") &&
        B->Interface==TEXT("noworld.creative-criticism.v1") &&
        (A->Namespace!=B->Namespace || A->Revision!=B->Revision || A->Operation!=B->Operation);
}

bool Actor(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FOGEntityId& Person,int64 Tick,
    FOGEntityId& Local,FString& Proof,FString& Error)
{
    using namespace OGNarrative;
    Local={}; Proof.Reset();
    if (!AcquiredPair(D) || !D.FormalDecisionJson.IsEmpty() || D.PerspectiveEntityKind==TEXT("protagonist")) return true;
    FOGEntityId Selection; bool Found=false;
    if (!FOGGate12LocalRulerBootstrap::TryLoad(Store,Found,Local,Error,&Selection)) return false;
    if (!Found || !Local.IsValid() || !Person.IsValid() || Person==Local || Person==Selection) return true;
    FOGWorldIndividualView Self;
    if (!FOGCharacterWorldStateService::ReadIndividualAt(Store,Person,Tick,Self,Error)) return false;
    if (Self.EntityId!=Person || Self.EntityKind!=D.PerspectiveEntityKind || !Self.bAvailable ||
        !Self.LifeId.IsValid() || Self.ContractRulerId==Local) return true;
    FString Key;
    for (const auto& Value:{Person.ToString(),Self.LifeId.ToString(),Self.ContractRulerId.ToString(),
            Self.LocationId.ToString(),Self.EntityKind.ToString(),Local.ToString()}) Part(Key,Value);
    if (Self.EntityKind==TEXT("character_manifestation"))
    {
        FOGCharacterManifestationRecord Copy;
        if (!Store.TryReadCharacterManifestation(Person,Found,Copy,Error)) return false;
        if (!Found || Copy.ManifestationId!=Person || Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Tick ||
            !Copy.IdentityId.IsValid() || !Copy.ActiveVersionId.IsValid() || !Copy.IsLiveLifecycle() ||
            !Copy.OwningRulerId.IsValid() || Copy.OwningRulerId==Local) return true;
        Part(Key,Copy.IdentityId.ToString()); Part(Key,Copy.ActiveVersionId.ToString()); Part(Key,Copy.OwningRulerId.ToString());
    }
    else if (Self.EntityKind!=TEXT("npc") && Self.EntityKind!=TEXT("ruler")) return true;
    Proof=Digest(Key);
    return !Proof.IsEmpty() || Invalid(Error);
}

// Explicit fixed primitive groups belong to the installed source. They are
// not synthesized by a reasoning call, and they are never treated as earned
// techniques. The action still has to qualify its actual input instances.
bool Fixed(const FOGSkillSynthesisSlot& Slot,const FObject& Primitives,const FObject& Groups,
    int32& Count,FString& Error)
{
    const FRows* Inputs=nullptr;
    if (!Primitives || !Primitives->TryGetArrayField(Slot.SlotId.ToString(),Inputs) || !Inputs ||
        Inputs->Num()<Slot.MinimumInputs || Inputs->Num()>Slot.MaximumInputs || Inputs->Num()>MAX_int32-Count)
        return Invalid(Error);
    TSet<FOGContentId> Seen;
    for (const auto& V:*Inputs)
    {
        FString Text;
        if (!V || V->Type!=EJson::String || !V->TryGetString(Text)) return Invalid(Error);
        const FOGContentId Id(Text);
        if (!Id.IsValid() || (!Slot.bAllowRepeatedInputs && Seen.Contains(Id)) ||
            !Slot.PrimitiveChoices.ContainsByPredicate([&](const auto& R){return R.Id==Id;})) return Invalid(Error);
        Seen.Add(Id);
    }
    Groups->SetArrayField(Slot.SlotId.ToString(),*Inputs); Count+=Inputs->Num();
    return true;
}

bool Skills(const FObject& Grant,const FOGContentId& Subject,const FOGDefinitionResolver& Resolve,
    FOperator& Candidate,const FObject& Payload,FBinding& Binding,FString& Error)
{
    const auto* Rule=Cast<UOGCharacterAdvancementDefinition>(Resolve(UOGCharacterAdvancementDefinition::SystemId(),Subject));
    const auto Primitives=Child(Grant,TEXT("primitive_inputs"));
    if (!Rule || Rule->DefinitionId!=Subject || Rule->System!=UOGCharacterAdvancementDefinition::SystemId() ||
        Rule->Operations.IsEmpty() || Rule->bAutomatic || Rule->HasOwnerInvitation() ||
        Field(Grant,TEXT("kind"))!=TEXT("technique") || Grant->Values.Num()!=(Primitives?3:2)) return Invalid(Error);
    auto Groups=MakeShared<FJsonObject>();
    TMap<FName,int32> Known;
    TSet<FName> FixedNames;
    for (const auto& Instruction:Rule->Operations)
    {
        if (Instruction.Kind!=EOGCharacterAdvancementOperation::SkillInvention || Instruction.bPlayerDirected ||
            Instruction.NativeDefinition.System!=UOGSkillSynthesisDefinition::SystemId()) return Invalid(Error);
        const auto* Grammar=Cast<UOGSkillSynthesisDefinition>(
            Resolve(Instruction.NativeDefinition.System,Instruction.NativeDefinition.Id));
        if (!Grammar || Grammar->DefinitionId!=Instruction.NativeDefinition.Id ||
            Grammar->System!=UOGSkillSynthesisDefinition::SystemId() || Grammar->Slots.IsEmpty()) return Invalid(Error);
        for (const auto& Slot:Grammar->Slots)
        {
            if (Slot.SlotId.IsNone() || Slot.MinimumInputs<0 || Slot.MaximumInputs<=0 || Slot.MaximumInputs<Slot.MinimumInputs)
                return Invalid(Error);
            if (Slot.Source==EOGSkillSynthesisInput::InstalledPrimitive)
            {
                if (Known.Contains(Slot.SlotId)) return Invalid(Error);
                int32 Count=0;
                if (!Fixed(Slot,Primitives,Groups,Count,Error)) return false;
                if (!FixedNames.Contains(Slot.SlotId))
                {
                    if (Count>MAX_int32-Binding.FixedInputs) return Invalid(Error);
                    Binding.FixedInputs+=Count; FixedNames.Add(Slot.SlotId);
                }
                continue;
            }
            if (Slot.Source!=EOGSkillSynthesisInput::LearnedTechnique || FixedNames.Contains(Slot.SlotId)) return Invalid(Error);
            const bool Passive=Slot.NativeKind==EOGSkillSynthesisNativeKind::Passive;
            if (const int32* Prior=Known.Find(Slot.SlotId))
            {
                // One request key shared by several earned outputs must
                // satisfy all source restrictions, never their union.
                auto& Role=Candidate.TechniqueSlots[*Prior];
                if (Role.NativeRoles.Contains(TEXT("passive"))!=Passive) return Invalid(Error);
                Role.MinimumSelections=FMath::Max(Role.MinimumSelections,Slot.MinimumInputs);
                Role.MaximumSelections=FMath::Min(Role.MaximumSelections,Slot.MaximumInputs);
                if (Role.MinimumSelections>Role.MaximumSelections) return Invalid(Error);
                Role.bAllowRepeatedSelections&=Slot.bAllowRepeatedInputs;
                if (Role.AllowedSkills.IsEmpty()) Role.AllowedSkills=Slot.AllowedLearnedSkills;
                else if (!Slot.AllowedLearnedSkills.IsEmpty())
                {
                    Role.AllowedSkills.RemoveAll([&](const auto& Skill){return !Slot.AllowedLearnedSkills.Contains(Skill);});
                    if (Role.AllowedSkills.IsEmpty()) return Invalid(Error);
                }
                continue;
            }
            const int32 Index=Candidate.TechniqueSlots.Num();
            auto& Role=Candidate.TechniqueSlots.AddDefaulted_GetRef();
            Role.Name=FName(*FString::Printf(TEXT("learned_%d"),Index));
            Role.MinimumSelections=Slot.MinimumInputs; Role.MaximumSelections=Slot.MaximumInputs;
            Role.bAllowRepeatedSelections=Slot.bAllowRepeatedInputs; Role.AllowedSkills=Slot.AllowedLearnedSkills;
            if (Passive) Role.NativeRoles.Add(TEXT("passive"));
            else { Role.NativeRoles.Add(TEXT("active")); Role.NativeRoles.Add(TEXT("ultimate")); }
            Groups->SetStringField(Slot.SlotId.ToString(),TEXT("$techniques.")+Role.Name.ToString());
            Known.Add(Slot.SlotId,Index);
        }
    }
    if (Known.IsEmpty() || (Primitives && Primitives->Values.Num()!=FixedNames.Num())) return Invalid(Error);
    Payload->SetStringField(TEXT("subject_id"),TEXT("$binding.subject"));
    Payload->SetStringField(TEXT("source_event_id"),TEXT("$binding.cause"));
    Payload->SetStringField(TEXT("definition_id"),TEXT("$content.grammar"));
    Payload->SetObjectField(TEXT("skill_input_sequences"),Groups);
    return true;
}

bool Concepts(const FObject& Grant,const FOGContentId& Subject,const FOGDefinitionResolver& Resolve,
    FOperator& Candidate,const FObject& Payload,FBinding& Binding,FString& Error)
{
    const auto* Profile=Cast<UOGDomainProfileDefinition>(Resolve(UOGDomainProfileDefinition::SystemId(),Subject));
    const FOGContentId OperationId(Field(Grant,TEXT("operation_id")));
    if (!Profile || Profile->DefinitionId!=Subject || Profile->System!=UOGDomainProfileDefinition::SystemId() ||
        Field(Grant,TEXT("kind"))!=TEXT("concept") || Grant->Values.Num()!=3 || !OperationId.IsValid()) return Invalid(Error);
    const auto* Rule=Profile->Operations.FindByPredicate([&](const auto& Op){return Op.OperationId==OperationId;});
    if (!Rule || Rule->Kind!=EOGDomainOperationKind::TransformConcept || Rule->bAutonomous ||
        Rule->ConceptSynthesis.System!=UOGDomainConceptSynthesisDefinition::SystemId()) return Invalid(Error);
    const auto* Grammar=Cast<UOGDomainConceptSynthesisDefinition>(Resolve(Rule->ConceptSynthesis.System,Rule->ConceptSynthesis.Id));
    if (!Grammar || Grammar->DefinitionId!=Rule->ConceptSynthesis.Id || Grammar->System!=UOGDomainConceptSynthesisDefinition::SystemId() ||
        Grammar->Groups.IsEmpty()) return Invalid(Error);
    auto Groups=MakeShared<FJsonObject>();
    for (const auto& Group:Grammar->Groups)
    {
        if (Group.Name.IsNone() || Group.MinimumInputs<0 || Group.MaximumInputs<=0 || Group.MinimumInputs>Group.MaximumInputs)
            return Invalid(Error);
        const int32 Index=Candidate.ConceptSlots.Num();
        auto& Role=Candidate.ConceptSlots.AddDefaulted_GetRef();
        Role.Name=FName(*FString::Printf(TEXT("owned_%d"),Index));
        Role.CoreSlot=TEXT("core");
        Role.MinimumSelections=Group.MinimumInputs; Role.MaximumSelections=Group.MaximumInputs;
        Role.AllowedConcepts=Group.AllowedConcepts;
        Groups->SetStringField(Group.Name.ToString(),TEXT("$concepts.")+Role.Name.ToString());
    }
    Binding.Profile=Subject.ToString();
    Payload->SetStringField(TEXT("core_id"),TEXT("$binding.core"));
    Payload->SetStringField(TEXT("definition_id"),OperationId.ToString());
    Payload->SetObjectField(TEXT("concept_inputs"),Groups);
    return true;
}

bool Form(const FObject& Grant,FName System,const FOGContentId& Subject,const FOGDefinitionResolver& Resolve,
    FOperator& Candidate,const FObject& Payload,FBinding& Binding,FString& Error)
{
    if (!Subject.IsValid() || !Grant || Field(Grant,TEXT("schema"))!=TEXT("noworld.personal-construction.v1"))
        return Invalid(Error);
    if (System==UOGCharacterAdvancementDefinition::SystemId())
        return Skills(Grant,Subject,Resolve,Candidate,Payload,Binding,Error);
    if (System==UOGDomainProfileDefinition::SystemId())
        return Concepts(Grant,Subject,Resolve,Candidate,Payload,Binding,Error);
    return Invalid(Error);
}

bool Instantiate(const FOperator& Template,const FObject& Entry,FBinding& Out,FString& Error)
{
    const auto Grant=Child(Child(Entry,TEXT("meaning")),TEXT("personal_construction"));
    const auto System=Template.ContentSlots[0].DefinitionSystem;
    if (!Grant || Field(Entry,TEXT("perspective"))!=TEXT("individual_belief") ||
        Field(Entry,TEXT("definition_system"))!=System.ToString()) return true;
    Out.Admission=Field(Entry,TEXT("admission_id")); FGuid Address;
    const FRows* Evidence=nullptr;
    if (!FGuid::Parse(Out.Admission,Address) || !Address.IsValid() ||
        !Entry->TryGetArrayField(TEXT("discovery_evidence"),Evidence) || !Evidence || Evidence->IsEmpty()) return Invalid(Error);
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Library) return Invalid(Error);
    const FOGDefinitionResolver Resolve=[Library](FName Scope,const FOGContentId& Id)->UDataAsset*
    { return Library->Resolve(Scope,Id); };
    auto Candidate=MakeShared<FOperator>(Template);
    FObject Payload=MakeShared<FJsonObject>();
    if (!Form(Grant,System,FOGContentId(Field(Entry,TEXT("definition_id"))),Resolve,*Candidate,Payload,Out,Error)) return false;
    FString Text;
    if (!FJsonSerializer::Serialize(Payload.ToSharedRef(),TJsonWriterFactory<>::Create(&Text))) return Invalid(Error);
    Candidate->Effects[0].PayloadJson=MoveTemp(Text);
    Out.Specialized=MoveTemp(Candidate);
    return true;
}
}

bool ValidateDeclaration(const FObject& Meaning,const FOGDefinitionReference& Subject,
    const FOGDefinitionResolver& Resolve,FString& Error)
{
    if (!Meaning || !Meaning->HasField(TEXT("personal_construction"))) return true;
    FBinding Binding; FOperator Inspection;
    return Form(Child(Meaning,TEXT("personal_construction")),Subject.System,Subject.Id,Resolve,
        Inspection,MakeShared<FJsonObject>(),Binding,Error);
}

bool ValidateTemplate(const UOGIntelligenceDefinition& D,const FOperator& Op,FString& Error)
{
    if (!Dynamic(Op)) return true;
    if (D.Perspective!=EOGIntelligencePerspective::Individual || Op.Slots.Num()!=1 ||
        Op.ContentSlots.Num()!=1 || !Op.PartySlots.IsEmpty() || !Op.TechniqueSlots.IsEmpty() ||
        !Op.ConceptSlots.IsEmpty() || Op.Effects.Num()!=1 || Op.bRepeatable) return Invalid(Error);
    const auto& Person=Op.Slots[0];
    const auto& Source=Op.ContentSlots[0];
    if (Source.Name!=TEXT("grammar") || Source.MinimumSelections!=1 || Source.MaximumSelections!=1 ||
        !Source.bProspectiveIntroduction || Source.bFromCausalAdmissionOnly || !Source.RequiredSemanticTags.IsEmpty() ||
        Person.bAllowOwnedManifestation || Person.bAllowCommandedArmy || Person.bAllowOwnMemory ||
        !Person.KnowledgeFactKeys.IsEmpty()) return Invalid(Error);
    FObject Body;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Op.Effects[0].PayloadJson),Body) ||
        !Body || Body->Values.Num()!=1 || Field(Body,TEXT("input_groups"))!=TEXT("$discovery.inputs")) return Invalid(Error);
    if (Op.Effects[0].Kind==TEXT("character_advancement"))
    {
        if (D.Responsibility!=TEXT("power_development") || !D.bIncludeOwnLearnedTechniques || !D.bAllowDevelopmentInquiries ||
            D.ExportedOperation!=TEXT("noworld.power_development.propose") || Source.DefinitionSystem!=UOGCharacterAdvancementDefinition::SystemId() ||
            Person.Name!=TEXT("subject") || Person.EntityKind!=D.PerspectiveEntityKind || Person.bAllowControlledCore ||
            !Person.bAllowPerspective) return Invalid(Error);
    }
    else if (Op.Effects[0].Kind!=TEXT("domain_operation") || D.Responsibility!=TEXT("domain_construction") ||
        !D.bIncludeOwnedDomainConcepts || !D.bAllowDomainInquiries || D.ExportedOperation!=TEXT("noworld.domain_construction.propose") ||
        Source.DefinitionSystem!=UOGDomainProfileDefinition::SystemId() || Person.Name!=TEXT("core") ||
        Person.EntityKind!=TEXT("domain_core") || !Person.bAllowControlledCore || Person.bAllowPerspective) return Invalid(Error);
    return true;
}

bool Project(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FOGEntityId& Person,int64 Tick,
    const FRows& Content,TArray<FBinding>& Out,FString& Error)
{
    Out.Reset();
    FString Proof; FOGEntityId Local; bool ReadActor=false;
    for (const auto& Op:D.Operators)
    {
        if (!Dynamic(Op)) { Out.AddDefaulted_GetRef().Installed=&Op; continue; }
        if (!ValidateTemplate(D,Op,Error)) return false;
        if (!ReadActor)
        {
            if (!Actor(Store,D,Person,Tick,Local,Proof,Error)) return false;
            ReadActor=true;
        }
        if (Proof.IsEmpty()) continue;
        for (const auto& Row:Content)
        {
            FBinding Bound; Bound.Installed=&Op; Bound.ActorProof=Proof; Bound.Local=Local;
            if (!Instantiate(Op,Row->AsObject(),Bound,Error)) return false;
            if (!Bound.Specialized) continue;
            const int32 Allowance=Bound.IsConcept()?D.MaximumDomainSelectedInputs:D.MaximumDevelopmentSelectedInputs;
            int64 Minimum=Bound.FixedInputs;
            for (const auto& Slot:Bound.Source().ConceptSlots) Minimum+=Slot.MinimumSelections;
            for (const auto& Slot:Bound.Source().TechniqueSlots) Minimum+=Slot.MinimumSelections;
            if (Minimum>Allowance) continue;
            Out.Add(MoveTemp(Bound));
        }
    }
    return true;
}

bool HasDiscoveryCause(const UOGIntelligenceDefinition& D,const FOGEntityId& Person,const FOGWorldEvent& Event,
    const FRows& Content,const TArray<FBinding>& Variants)
{
    if (D.Responsibility!=TEXT("power_development") || Event.EventType!=TEXT("knowledge.belief_resolved") ||
        !D.Operators.ContainsByPredicate([](const auto& Op){return Dynamic(Op);})) return true;
    if (Event.PrimaryEntity!=Person) return false;
    TSet<FString> Enabled;
    for (const auto& Variant:Variants)
        if (Variant.Specialized && !Variant.IsConcept()) Enabled.Add(Variant.Admission);
    for (const auto& Row:Content)
    {
        const auto Item=Row->AsObject();
        const FRows* Evidence=nullptr;
        if (!Enabled.Contains(Field(Item,TEXT("admission_id"))) ||
            !Item->TryGetArrayField(TEXT("discovery_evidence"),Evidence) || !Evidence) continue;
        if (Evidence->ContainsByPredicate([&](const auto& V)
            {return Field(V->AsObject(),TEXT("source_event_id"))==Event.EventId.ToString();})) return true;
    }
    return false;
}

bool Select(const UOGIntelligenceDefinition& D,const FOperator& Installed,const FObject& Context,
    const FObject& Row,FBinding& Out,FString& Error)
{
    Out=FBinding{}; Out.Installed=&Installed;
    if (!Dynamic(Installed)) return true;
    if (!ValidateTemplate(D,Installed,Error) || !AcquiredPair(D) || !D.FormalDecisionJson.IsEmpty()) return Invalid(Error);
    const FString Address=Field(Child(Row,TEXT("content_bindings")),TEXT("grammar"));
    const FRows* Content=nullptr;
    if (Address.IsEmpty() || !Context->TryGetArrayField(TEXT("installed_content"),Content) || !Content) return Invalid(Error);
    for (const auto& Entry:*Content)
    {
        const auto Item=Entry->AsObject();
        if (Field(Item,TEXT("admission_id"))!=Address) continue;
        if (Out.Specialized || !Instantiate(Installed,Item,Out,Error) || !Out.Specialized) return Invalid(Error);
    }
    if (!Out.Specialized) return Invalid(Error);
    for (const auto& Projected:Context->GetArrayField(TEXT("operators")))
    {
        const auto Item=Projected->AsObject();
        if (Field(Item,TEXT("id"))!=Installed.OperatorId.ToString() ||
            Field(Item,TEXT("construction_admission_id"))!=Address) continue;
        if (!Out.ActorProof.IsEmpty()) return Invalid(Error);
        Out.ActorProof=Field(Item,TEXT("construction_actor_proof"));
        if (Out.ActorProof.IsEmpty()) return Invalid(Error);
    }
    return !Out.ActorProof.IsEmpty() || Invalid(Error);
}

bool Recheck(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FOGEntityId& Person,
    const FBinding& Binding,int64 Tick,FString& Error)
{
    if (!Binding.Specialized) return true;
    FString Proof; FOGEntityId Local;
    if (!Actor(Store,D,Person,Tick,Local,Proof,Error)) return false;
    return (!Proof.IsEmpty() && Proof==Binding.ActorProof) || Invalid(Error);
}
}
