#include "Progression/OGCharacterSkillSynthesisService.h"
#include "OGCharacterAdvancementInternal.h"
#include "JsonObjectConverter.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Misc/Base64.h"
#include "Combat/OGCombatResourceDefinition.h"
#include "Combat/OGNativeCombatMechanism.h"

using namespace OGAdvancement;

namespace
{
struct FCompiledInput
{
    FName Slot;
    int32 SlotIndex=INDEX_NONE,Occurrence=0;
    EOGSkillSynthesisNativeKind Kind=EOGSkillSynthesisNativeKind::Ability;
    FOGContentId SelectedId;
    FOGNativeAbilityDefinition Ability;
    FOGNativePassiveSpecification Passive;
    TArray<FOGNativeAbilityDefinition> ReactionAbilities;
    TArray<FOGDefinitionReference> Sources,Resources;
    TSharedPtr<FJsonObject> Proof;
};
struct FSelectedInput
{
    int32 SlotIndex=INDEX_NONE,Occurrence=0;
    FOGContentId Id;
    TSharedPtr<FJsonObject> Historical;
};
bool Variable(const FOGSkillSynthesisSlot& Slot)
{ return Slot.MinimumInputs!=1 || Slot.MaximumInputs!=1; }
bool SelectInputs(const UOGSkillSynthesisDefinition& Rule,const FOGCharacterAdvancementRequest& Request,
    const TArray<TSharedPtr<FJsonValue>>* Retained,TArray<FSelectedInput>& Out,bool& Complete,FString& Reason,FString& Error)
{
    Out.Reset(); Complete=false; int32 Cursor=0;
    for (int32 SlotIndex=0;SlotIndex<Rule.Slots.Num();++SlotIndex)
    {
        const auto& Slot=Rule.Slots[SlotIndex]; TArray<FSelectedInput> Selected;
        if (Retained)
        {
            // Old single-input receipts are already in source slot order.
            // Variable inputs retain that order plus contiguous occurrences;
            // no caller can reorder or append historical proof on recovery.
            while (Retained->IsValidIndex(Cursor))
            {
                const auto& Value=(*Retained)[Cursor];
                auto Row=Value && Value->Type==EJson::Object?Value->AsObject():nullptr; FString Name,Id;
                if (!Row || !Row->TryGetStringField(TEXT("slot"),Name))
                { Error=TEXT("The retained construction has a malformed source input."); return false; }
                if (FName(*Name)!=Slot.SlotId) break;
                const int32 Occurrence=Selected.Num(); FString Exact;
                if (Occurrence>=Slot.MaximumInputs ||
                    (Variable(Slot) && (!Row->TryGetStringField(TEXT("occurrence_exact"),Exact) || Exact!=LexToString(Occurrence))) ||
                    (!Variable(Slot) && Row->HasField(TEXT("occurrence_exact"))) ||
                    !Row->TryGetStringField(TEXT("selected_id"),Id) || !FOGContentId(Id).IsValid())
                { Error=TEXT("An original construction lost its exact source occurrence or identity."); return false; }
                Selected.Add({SlotIndex,Occurrence,FOGContentId(Id),Row}); ++Cursor;
            }
        }
        else
        {
            const auto* Sequence=Request.SkillInputSequences.Find(Slot.SlotId);
            const auto* Scalar=Request.SkillInputs.Find(Slot.SlotId);
            if (Sequence && Scalar)
            { Error=TEXT("A synthesis role cannot bind both one input and an ordered input sequence."); return false; }
            if (Sequence && (Sequence->Num()<Slot.MinimumInputs || Sequence->Num()>Slot.MaximumInputs))
            { Reason=TEXT("The explicit technique sequence is outside its source-admitted input cardinality."); return true; }
            if (Sequence)
                for (const auto& Id:*Sequence) Selected.Add({SlotIndex,Selected.Num(),Id,nullptr});
            else if (Scalar) Selected.Add({SlotIndex,0,*Scalar,nullptr});
            else if (!Variable(Slot))
            {
                FOGContentId Id;
                if (Slot.Source==EOGSkillSynthesisInput::InstalledPrimitive && Slot.PrimitiveChoices.Num()==1) Id=Slot.PrimitiveChoices[0].Id;
                if (Slot.Source==EOGSkillSynthesisInput::LearnedTechnique && Slot.AllowedLearnedSkills.Num()==1) Id=Slot.AllowedLearnedSkills[0];
                if (Id.IsValid()) Selected.Add({SlotIndex,0,Id,nullptr});
            }
        }
        if (Selected.Num()<Slot.MinimumInputs || Selected.Num()>Slot.MaximumInputs)
        {
            const FString Message=FString::Printf(TEXT("Input group %s requires its source-admitted number of actual techniques."),*Slot.SlotId.ToString());
            if (Retained) { Error=Message; return false; }
            Reason=Message; return true;
        }
        TSet<FOGContentId> Seen;
        for (const auto& Input:Selected)
        {
            if (!Input.Id.IsValid() || (!Slot.bAllowRepeatedInputs && Seen.Contains(Input.Id)))
            {
                const FString Message=TEXT("A construction needs valid actual inputs and explicit source permission for repeated techniques.");
                if (Retained) { Error=Message; return false; }
                Reason=Message; return true;
            }
            Seen.Add(Input.Id);
        }
        if (Selected.Num()>MAX_int32-Out.Num())
        { Error=TEXT("The requested construction exceeds the native input representation."); return false; }
        Out.Append(MoveTemp(Selected));
    }
    if (Retained && Cursor!=Retained->Num())
    { Error=TEXT("An original construction retains extra or reordered input proof outside its source rules."); return false; }
    Complete=true; return true;
}
bool ReadRetainedInternal(IOGWorldStore&,const FOGEntityId&,const FOGContentId&,const FOGEntityId&,int64,
    FOGOptionalPackageHost*,FOGSynthesizedSkillProjection&,TSet<FString>&,FString&);
bool ReadRecordInternal(IOGWorldStore&,const FOGEntitySkillRecord&,int64,FOGOptionalPackageHost*,
    FOGSynthesizedSkillProjection&,TSet<FString>&,FString&);

TSharedPtr<FJsonObject> StructJson(UScriptStruct* Type,const void* Value,FString& Error)
{
    TArray<uint8> Bytes; FMemoryWriter Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    Type->SerializeItem(Archive,const_cast<void*>(Value),nullptr);
    if (Archive.IsError())
    { Error=TEXT("The actual typed synthesis result could not be retained."); return nullptr; }
    auto Result=MakeShared<FJsonObject>(); Result->SetStringField(TEXT("schema"),TEXT("noworld.exact_native_snapshot.v1"));
    Result->SetStringField(TEXT("type"),Type->GetName()); Result->SetStringField(TEXT("bytes"),FBase64::Encode(Bytes));
    return Result;
}
bool ReadStruct(const TSharedPtr<FJsonObject>& Object,UScriptStruct* Type,void* Value,FString& Error)
{
    FString Schema,Name,Encoded; TArray<uint8> Bytes;
    if (!Object || !Object->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.exact_native_snapshot.v1") ||
        !Object->TryGetStringField(TEXT("type"),Name) || Name!=Type->GetName() || !Object->TryGetStringField(TEXT("bytes"),Encoded) ||
        !FBase64::Decode(Encoded,Bytes))
    { Error=TEXT("The original ability has no exact typed native snapshot."); return false; }
    FMemoryReader Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    Type->SerializeItem(Archive,Value,nullptr);
    if (Archive.IsError() || Memory.Tell()!=Memory.TotalSize())
    { Error=TEXT("The original typed native snapshot cannot be reconstructed exactly."); return false; }
    return true;
}
void AddReference(TArray<FOGDefinitionReference>& Values,const FOGDefinitionReference& Reference)
{
    for (auto& Existing:Values)
        if (Existing.System==Reference.System && Existing.Id==Reference.Id)
        { Existing.MinimumVersion=FMath::Max(Existing.MinimumVersion,Reference.MinimumVersion); return; }
    Values.Add(Reference);
}
FOGDefinitionReference Reference(FName System,const FOGContentId& Id)
{ FOGDefinitionReference Out; Out.System=System; Out.Id=Id; return Out; }
UOGSkillSynthesisDefinition* Grammar(const FOGContentId& Id,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Result=Library?Cast<UOGSkillSynthesisDefinition>(Library->Resolve(UOGSkillSynthesisDefinition::SystemId(),Id)):nullptr;
    if (!Result || !Result->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The actual installed skill synthesis grammar is unavailable."); return nullptr; }
    return Result;
}
bool ResolveNative(const FOGDefinitionReference& Reference,FOGNativeAbilityDefinition& Out,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Native=Library?Cast<UOGNativeCombatAbility>(Library->Resolve(Reference.System,Reference.Id)):nullptr;
    if (Reference.System!=TEXT("ability") || !Native || !Native->ValidateInstalled(Error) || Native->Definition.SkillId!=Reference.Id)
    { if (Error.IsEmpty()) Error=TEXT("A synthesis input is not an admitted shared native ability primitive."); return false; }
    Out=Native->Definition; return true;
}
bool ResolvePassive(const FOGDefinitionReference& Ref,FOGNativePassiveSpecification& Out,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Native=Library?Cast<UOGNativeCombatPassive>(Library->Resolve(Ref.System,Ref.Id)):nullptr;
    const FOGDefinitionResolver Resolve=[&](FName System,const FOGContentId& Id)->UDataAsset*
    {return Library?Library->Resolve(System,Id):nullptr;};
    if (Ref.System!=TEXT("passive") || !Native || !Native->ValidateDefinition(Error) ||
        Native->Specification.PassiveSkillId!=Ref.Id || !Native->ValidateResolvedReferences(Resolve,Error))
    { if (Error.IsEmpty()) Error=TEXT("A synthesis input has no exact installed native passive rules."); return false; }
    Out=Native->Specification; return true;
}
bool AddReactionSource(TMap<FOGContentId,FOGNativeAbilityDefinition>& Sources,
    const FOGNativeAbilityDefinition& Ability,FString& Error)
{
    if (const auto* Existing=Sources.Find(Ability.SkillId))
    {
        if (!(*Existing==Ability))
        { Error=TEXT("Passive synthesis has competing immutable mechanics for one actual reaction identity."); return false; }
    }
    else Sources.Add(Ability.SkillId,Ability);
    return true;
}
void AbilityReferences(const FOGNativeAbilityDefinition& Ability,TArray<FOGDefinitionReference>& Sources,
    TArray<FOGDefinitionReference>& Resources)
{
    TArray<FOGContentId> Effects,Fields;
    Ability.CollectMechanicalEffectReferences(Effects); Ability.CollectFieldReferences(Fields);
    for (const auto& Id:Effects) AddReference(Sources,Reference(TEXT("effect"),Id));
    for (const auto& Id:Fields) AddReference(Sources,Reference(TEXT("combat_field"),Id));
    for (const auto* Rows:{&Ability.ResourceCosts,&Ability.ResourceChanges})
        for (const auto& Row:*Rows) AddReference(Resources,Reference(TEXT("combat_resource"),Row.ResourceId));
    const auto Resource=[&](const FOGContentId& Id,bool Owned)
    {
        const auto Ref=Reference(TEXT("combat_resource"),Id); AddReference(Sources,Ref);
        if (Owned) AddReference(Resources,Ref);
    };
    const auto Conditions=[&](const FOGNativeMechanicalCondition& Condition)
    {
        for (const auto& Node:Condition.Nodes)
            if (Node.Kind==EOGNativeConditionKind::Resource)
                Resource(Node.ContentId,Node.Subject==EOGNativeConditionSubject::Source);
    };
    for (const auto& Packet:Ability.Packets) Conditions(Packet.Condition);
    for (const auto& Operation:Ability.Effects)
    {
        Conditions(Operation.Condition);
        if (Operation.Operation==EOGNativeEffectOperation::ResourceChange || Operation.Operation==EOGNativeEffectOperation::ResourceConversion)
            Resource(Operation.Id,Operation.bToSource);
        if (Operation.Operation==EOGNativeEffectOperation::ResourceConversion)
            Resource(Operation.DestinationResourceId,Operation.bResourceDestinationIsSource);
    }
    for (const auto* Program:{&Ability.BeforeEffectProgram,&Ability.AfterEffectProgram})
        for (const auto& Node:*Program) Conditions(Node.Condition);
}
int32 AppendProgram(TArray<FOGNativeCompositionNode>& Out,const TArray<FOGNativeCompositionNode>& Source,
    const TArray<FOGNativeAbilityEffectOperation>& Effects,int32 EffectOffset,bool Before)
{
    if (Source.IsEmpty())
    {
        TArray<int32> Leaves;
        for (int32 Index=0;Index<Effects.Num();++Index)
            if (Effects[Index].bBeforePackets==Before)
            {
                FOGNativeCompositionNode Node; Node.OperationIndex=EffectOffset+Index;
                Leaves.Add(Out.Add(Node));
            }
        if (Leaves.IsEmpty()) return INDEX_NONE;
        if (Leaves.Num()==1) return Leaves[0];
        FOGNativeCompositionNode Root; Root.Kind=EOGNativeCompositionKind::Sequence; Root.Children=MoveTemp(Leaves);
        return Out.Add(Root);
    }
    const int32 Offset=Out.Num();
    for (auto Node:Source)
    {
        if (Node.Kind==EOGNativeCompositionKind::Operation) Node.OperationIndex+=EffectOffset;
        for (auto& Child:Node.Children) Child+=Offset;
        Out.Add(MoveTemp(Node));
    }
    return Out.Num()-1;
}
void GraftEffects(FOGNativeAbilityDefinition& Out,const FOGNativeAbilityDefinition& Input)
{
    if (Input.Effects.IsEmpty()) return;
    const int32 Offset=Out.Effects.Num();
    for (bool Before:{true,false})
    {
        auto& Existing=Before?Out.BeforeEffectProgram:Out.AfterEffectProgram;
        const auto& Added=Before?Input.BeforeEffectProgram:Input.AfterEffectProgram;
        TArray<FOGNativeCompositionNode> Program;
        const int32 First=AppendProgram(Program,Existing,Out.Effects,0,Before);
        const int32 Second=AppendProgram(Program,Added,Input.Effects,Offset,Before);
        if (First!=INDEX_NONE && Second!=INDEX_NONE)
        {
            FOGNativeCompositionNode Root; Root.Kind=EOGNativeCompositionKind::Sequence; Root.Children={First,Second};
            Program.Add(MoveTemp(Root));
        }
        Existing=MoveTemp(Program);
    }
    Out.Effects.Append(Input.Effects);
}

bool Compile(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGCharacterAdvancementRequest& Request,
    const UOGSkillSynthesisDefinition& Rule,int64 Tick,const TSharedPtr<FJsonObject>& Retained,
    FOGSynthesizedSkillProjection& Out,TSharedPtr<FJsonObject>& Proof,bool& Qualified,FString& Reason,
    TSet<FString>& Stack,FString& Error)
{
    Out={}; Proof=MakeShared<FJsonObject>(); Qualified=false; Reason.Reset();
    const auto Missing=[&](const FString& Text){Reason=Text; return true;};
    TSharedPtr<FJsonObject> GrammarProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,const_cast<UOGSkillSynthesisDefinition&>(Rule),Host,GrammarProvenance,Error)) return false;
    if (Retained)
    {
        const TSharedPtr<FJsonObject>* Original=nullptr;
        if (!Retained->TryGetObjectField(TEXT("grammar_provenance"),Original) || Write(*Original)!=Write(GrammarProvenance))
        { Error=TEXT("The synthesis grammar no longer matches the original retained content revision."); return false; }
    }
    FOGWorldEvent Source; TSharedPtr<FJsonObject> SourceFacts;
    if (!Retained && !ReadSource(Store,Request,Tick,Source,SourceFacts,Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* RetainedInputs=nullptr;
    if (Retained && !Retained->TryGetArrayField(TEXT("inputs"),RetainedInputs))
    { Error=TEXT("The original ability has no retained constituent proof."); return false; }
    TArray<FOGEntitySkillRecord> Learned;
    if (!Retained && !Store.ListEntitySkills(Request.SubjectId,Learned,Error)) return false;
    TArray<FSelectedInput> Selected; bool Complete=false;
    if (!SelectInputs(Rule,Request,RetainedInputs,Selected,Complete,Reason,Error)) return false;
    if (!Complete) return true;
    TArray<FCompiledInput> Inputs; TArray<TSharedPtr<FJsonValue>> InputProofs,RecipeInputs,CompositionInputs;
    for (const auto& Selection:Selected)
    {
        const auto& Slot=Rule.Slots[Selection.SlotIndex]; const auto Historical=Selection.Historical;
        FCompiledInput Input; Input.Slot=Slot.SlotId; Input.SlotIndex=Selection.SlotIndex; Input.Occurrence=Selection.Occurrence;
        Input.Kind=Slot.NativeKind; Input.SelectedId=Selection.Id;
        Input.Proof=MakeShared<FJsonObject>(); Input.Proof->SetStringField(TEXT("slot"),Slot.SlotId.ToString());
        Input.Proof->SetStringField(TEXT("selected_id"),Input.SelectedId.ToString());
        if (Variable(Slot)) Input.Proof->SetStringField(TEXT("occurrence_exact"),LexToString(Input.Occurrence));
        auto InputFacts=MakeShared<FJsonObject>(); InputFacts->SetStringField(TEXT("skill_id"),Input.SelectedId.ToString());
        InputFacts->SetStringField(TEXT("slot"),Slot.SlotId.ToString());
        InputFacts->SetStringField(TEXT("occurrence_exact"),LexToString(Input.Occurrence));
        if (Slot.Source==EOGSkillSynthesisInput::InstalledPrimitive)
        {
            const auto* Choice=Slot.PrimitiveChoices.FindByPredicate([&](const auto& Ref){return Ref.Id==Input.SelectedId;});
            if (!Choice) return Missing(TEXT("The chosen primitive is not admitted by this actual synthesis grammar."));
            if (Input.Kind==EOGSkillSynthesisNativeKind::Passive)
            { if (!ResolvePassive(*Choice,Input.Passive,Error)) return false; }
            else if (!ResolveNative(*Choice,Input.Ability,Error)) return false;
            AddReference(Input.Sources,*Choice); Input.Proof->SetStringField(TEXT("source_kind"),TEXT("installed_primitive"));
        }
        else
        {
            if (!Slot.AllowedLearnedSkills.IsEmpty() && !Slot.AllowedLearnedSkills.Contains(Input.SelectedId))
                return Missing(TEXT("The actual learned technique is outside this synthesis slot's authored compatibility."));
            FOGEntitySkillRecord Skill;
            if (Historical)
            {
                const TSharedPtr<FJsonObject>* Saved=nullptr;
                if (!Historical->TryGetObjectField(TEXT("learned_record"),Saved) ||
                    !ReadStruct(*Saved,FOGEntitySkillRecord::StaticStruct(),&Skill,Error)) return false;
            }
            else
            {
                const auto* Existing=Learned.FindByPredicate([&](const auto& Row){return Row.SkillId==Input.SelectedId;});
                if (!Existing) return Missing(TEXT("This individual has not actually acquired the selected synthesis input."));
                Skill=*Existing;
            }
            if (Skill.OwnerEntityId!=Request.SubjectId || Skill.SkillId!=Input.SelectedId ||
                (!Slot.RequiredLearnedState.IsNone() && Skill.CurrentState!=Slot.RequiredLearnedState))
                return Missing(TEXT("The synthesis input does not match this individual's required learned state."));
            if (FOGCharacterSkillSynthesisService::IsSynthesisRecord(Skill))
            {
                FOGSynthesizedSkillProjection Previous;
                if (!ReadRecordInternal(Store,Skill,Tick,Host,Previous,Stack,Error)) return false;
                if (!Previous.GetSkillId().IsValid()) return Missing(TEXT("The original learned synthesis input is currently unavailable."));
                if (Previous.IsPassive()!=(Input.Kind==EOGSkillSynthesisNativeKind::Passive))
                    return Missing(TEXT("The learned invention does not have the native kind required by this synthesis input."));
                Input.Ability=Previous.Ability; Input.Passive=Previous.Passive; Input.ReactionAbilities=Previous.ReactionAbilities;
                Input.Sources=Previous.Sources; Input.Resources=Previous.Resources;
                AddReference(Input.Sources,Previous.Grammar);
            }
            else
            {
                FOGNativeLearnedSkillIntegration Integration;
                if (!FOGCharacterAdvancementService::ReadNativeSkillIntegration(Store,Skill,Tick,Integration,Error)) return false;
                const FName Expected=Input.Kind==EOGSkillSynthesisNativeKind::Passive?TEXT("passive"):TEXT("ability");
                if (!Integration.Definition.Id.IsValid() || Integration.Definition.System!=Expected)
                    return Missing(TEXT("The learned input has no available native definition of the authored synthesis kind."));
                if (Input.Kind==EOGSkillSynthesisNativeKind::Passive)
                { if (!ResolvePassive(Integration.Definition,Input.Passive,Error)) return false; }
                else if (!ResolveNative(Integration.Definition,Input.Ability,Error)) return false;
                auto* SourceRule=Definition(Integration.SourceDefinitionId,Error); TSharedPtr<FJsonObject> Provenance;
                if (!SourceRule || !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*SourceRule,Host,Provenance,Error)) return false;
                Input.Proof->SetObjectField(TEXT("source_provenance"),Provenance);
                AddReference(Input.Sources,Reference(UOGCharacterAdvancementDefinition::SystemId(),SourceRule->DefinitionId));
                AddReference(Input.Sources,Integration.Definition); Input.Resources=Integration.Resources;
            }
            auto Saved=StructJson(FOGEntitySkillRecord::StaticStruct(),&Skill,Error); if (!Saved) return false;
            Input.Proof->SetObjectField(TEXT("learned_record"),Saved); Input.Proof->SetStringField(TEXT("source_kind"),TEXT("learned_technique"));
            InputFacts->SetStringField(TEXT("learned_state"),Skill.CurrentState.ToString());
            TSharedPtr<FJsonObject> Development;
            if (!DevelopmentObject(Skill.DevelopmentStateJson,Development,Error)) return false;
            InputFacts->SetObjectField(TEXT("development"),Development);
        }
        const bool PassiveInput=Input.Kind==EOGSkillSynthesisNativeKind::Passive;
        auto Native=PassiveInput?StructJson(FOGNativePassiveSpecification::StaticStruct(),&Input.Passive,Error):
            StructJson(FOGNativeAbilityDefinition::StaticStruct(),&Input.Ability,Error);
        if (!Native) return false;
        Input.Proof->SetObjectField(TEXT("native_source"),Native); InputFacts->SetObjectField(TEXT("native_source"),Native);
        InputFacts->SetStringField(TEXT("native_skill_id"),(PassiveInput?Input.Passive.PassiveSkillId:Input.Ability.SkillId).ToString());
        InputFacts->SetStringField(TEXT("identity_scope"),(PassiveInput?Input.Passive.IdentityId:Input.Ability.IdentityId).ToString());
        InputFacts->SetStringField(TEXT("version_scope"),(PassiveInput?Input.Passive.VersionId:Input.Ability.VersionId).ToString());
        if (PassiveInput) InputFacts->SetNumberField(TEXT("trigger_count"),Input.Passive.Triggers.Num());
        else
        {
            InputFacts->SetNumberField(TEXT("packet_count"),Input.Ability.Packets.Num());
            InputFacts->SetNumberField(TEXT("effect_count"),Input.Ability.Effects.Num());
        }
        if (Historical)
        {
            const TSharedPtr<FJsonObject>* Expected=nullptr;
            if (!Historical->TryGetObjectField(TEXT("native_source"),Expected) || Write(*Expected)!=Write(Native))
            { Error=TEXT("The exact source mechanics of an invented technique changed after its original learning receipt."); return false; }
            const TSharedPtr<FJsonObject>* PreviousProvenance=nullptr;
            if (Input.Proof->HasField(TEXT("source_provenance")) &&
                (!Historical->TryGetObjectField(TEXT("source_provenance"),PreviousProvenance) ||
                    Write(*PreviousProvenance)!=Write(Input.Proof->GetObjectField(TEXT("source_provenance")))))
            { Error=TEXT("An invention input no longer resolves its original learned content revision."); return false; }
            Input.Proof=Historical;
        }
        else
        {
            auto Facts=MakeShared<FJsonObject>(); Facts->SetObjectField(TEXT("source_outcome"),SourceFacts);
            Facts->SetObjectField(TEXT("synthesis_input"),InputFacts); auto C=Context(Request,Tick,Facts,Host); bool Eligible=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Slot.QualificationJson,C,Eligible,Error)) return false;
            if (!Eligible) return Missing(TEXT("The actual experience, body or learned input does not support this synthesis step."));
            Input.Proof->SetObjectField(TEXT("qualification"),C.Evidence);
        }
        auto Recipe=MakeShared<FJsonObject>(); Recipe->SetStringField(TEXT("slot"),Slot.SlotId.ToString());
        Recipe->SetStringField(TEXT("selected_id"),Input.SelectedId.ToString()); Recipe->SetObjectField(TEXT("native_source"),Native);
        if (Variable(Slot)) Recipe->SetStringField(TEXT("occurrence_exact"),LexToString(Input.Occurrence));
        CompositionInputs.Add(MakeShared<FJsonValueObject>(InputFacts));
        RecipeInputs.Add(MakeShared<FJsonValueObject>(Recipe)); InputProofs.Add(MakeShared<FJsonValueObject>(Input.Proof)); Inputs.Add(MoveTemp(Input));
    }
    Out.Grammar=Reference(UOGSkillSynthesisDefinition::SystemId(),Rule.DefinitionId); Out.Role=Rule.NativeRole;
    Out.DisplayName=Rule.DisplayName; Out.Description=Rule.Description; Out.ReplacesSkillId=Rule.ReplacesSkillId;
    AddReference(Out.Sources,Out.Grammar); Out.Resources=Rule.Resources;
    const bool PassiveOutput=Out.IsPassive();
    TMap<FOGContentId,FOGNativeAbilityDefinition> ReactionSources;
    const auto CompatibleSpecializedScope=[&](const FOGNativePassiveSpecification& Source)
    {
        return !Source.Triggers.ContainsByPredicate([](const auto& Trigger){return !Trigger.SpecializedActionIds.IsEmpty();}) ||
            (Source.IdentityId==Rule.OutputIdentityId && Source.VersionId==Rule.OutputVersionId);
    };
    if (Rule.EnvelopeInputSlot.IsNone())
    {
        if (PassiveOutput)
        {
            if (!ResolvePassive(Rule.EnvelopePassive,Out.Passive,Error)) return false;
            if (!CompatibleSpecializedScope(Out.Passive))
                return Missing(TEXT("A compiled reaction must retain its original exact Identity and Version authority."));
            AddReference(Out.Sources,Rule.EnvelopePassive);
        }
        else
        {
            if (!ResolveNative(Rule.EnvelopeAbility,Out.Ability,Error)) return false;
            AddReference(Out.Sources,Rule.EnvelopeAbility);
        }
    }
    else
    {
        const auto* Envelope=Inputs.FindByPredicate([&](const auto& Input){return Input.Slot==Rule.EnvelopeInputSlot;});
        if (!Envelope) { Error=TEXT("The actual synthesis envelope input is unavailable."); return false; }
        if (PassiveOutput)
        {
            Out.Passive=Envelope->Passive;
            if (!CompatibleSpecializedScope(Out.Passive))
                return Missing(TEXT("The learned passive envelope cannot move compiled reaction authority into another scope."));
        }
        else Out.Ability=Envelope->Ability;
    }
    bool Composed=false;
    for (const auto& Input:Inputs)
    {
        const auto& Slot=Rule.Slots[Input.SlotIndex];
        for (const auto& SourceRef:Input.Sources) AddReference(Out.Sources,SourceRef);
        for (const auto& Resource:Input.Resources) AddReference(Out.Resources,Resource);
        if (PassiveOutput)
        {
            if (Input.Kind==EOGSkillSynthesisNativeKind::Ability && !AddReactionSource(ReactionSources,Input.Ability,Error)) return false;
            for (const auto& Reaction:Input.ReactionAbilities)
                if (!AddReactionSource(ReactionSources,Reaction,Error)) return false;
            for (int32 Trigger:Slot.TriggerIndices)
            {
                if (!Input.Passive.Triggers.IsValidIndex(Trigger))
                    return Missing(TEXT("The actual passive does not contain the exact trigger required by this synthesis."));
                if (!Input.Passive.Triggers[Trigger].SpecializedActionIds.IsEmpty() && !CompatibleSpecializedScope(Input.Passive))
                    return Missing(TEXT("A copied compiled reaction must retain its original native source scope."));
                Out.Passive.Triggers.Add(Input.Passive.Triggers[Trigger]); Composed=true;
            }
            continue;
        }
        for (int32 Packet:Slot.PacketIndices)
        {
            if (!Input.Ability.Packets.IsValidIndex(Packet)) return Missing(TEXT("The actual technique does not contain the authored primitive packet required by this synthesis."));
            Out.Ability.Packets.Add(Input.Ability.Packets[Packet]); Composed=true;
        }
        if (Slot.bIncludeEffects)
        { Composed|=!Input.Ability.Effects.IsEmpty(); GraftEffects(Out.Ability,Input.Ability); }
    }
    TArray<TSharedPtr<FJsonValue>> ReactionProofs,BindingProofs;
    if (PassiveOutput)
    {
        for (const auto& Binding:Rule.ReactionBindings)
        {
            const auto* Input=Inputs.FindByPredicate([&](const auto& Value)
            {return Value.Slot==Binding.AbilityInputSlot && Value.Occurrence==Binding.AbilityInputOccurrence;});
            if (!Input || Input->Kind!=EOGSkillSynthesisNativeKind::Ability || !Out.Passive.Triggers.IsValidIndex(Binding.TriggerIndex) ||
                !Out.Passive.Triggers[Binding.TriggerIndex].Trigger.ActionIds.IsValidIndex(Binding.ActionIndex))
                return Missing(TEXT("The actual composed passive has no authored reaction position for this ability input."));
            auto& Trigger=Out.Passive.Triggers[Binding.TriggerIndex];
            if (Trigger.SpecializedActionIds.Contains(Trigger.Trigger.ActionIds[Binding.ActionIndex]))
                return Missing(TEXT("Shared synthesis cannot replace an exact compiled mechanism's reaction action."));
            Composed|=Trigger.Trigger.ActionIds[Binding.ActionIndex]!=Input->Ability.SkillId;
            Trigger.Trigger.ActionIds[Binding.ActionIndex]=Input->Ability.SkillId;
            auto Bound=MakeShared<FJsonObject>(); Bound->SetNumberField(TEXT("trigger_index"),Binding.TriggerIndex);
            Bound->SetNumberField(TEXT("action_index"),Binding.ActionIndex); Bound->SetStringField(TEXT("input_slot"),Binding.AbilityInputSlot.ToString());
            if (Variable(Rule.Slots[Input->SlotIndex])) Bound->SetStringField(TEXT("input_occurrence_exact"),LexToString(Input->Occurrence));
            BindingProofs.Add(MakeShared<FJsonValueObject>(Bound));
        }
        TArray<FOGContentId> ActionIds;
        for (const auto& Trigger:Out.Passive.Triggers) for (const auto& Action:Trigger.Trigger.ActionIds)
            if (!Trigger.SpecializedActionIds.Contains(Action)) ActionIds.AddUnique(Action);
        ActionIds.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
        for (const auto& Id:ActionIds)
        {
            FOGNativeAbilityDefinition Ability;
            if (const auto* Earned=ReactionSources.Find(Id)) Ability=*Earned;
            else
            {
                const auto Ref=Reference(TEXT("ability"),Id);
                if (!ResolveNative(Ref,Ability,Error)) return false;
                AddReference(Out.Sources,Ref);
            }
            if (!Ability.Validate(Error)) return false;
            AbilityReferences(Ability,Out.Sources,Out.Resources);
            auto Saved=StructJson(FOGNativeAbilityDefinition::StaticStruct(),&Ability,Error); if (!Saved) return false;
            ReactionProofs.Add(MakeShared<FJsonValueObject>(Saved)); Out.ReactionAbilities.Add(MoveTemp(Ability));
        }
        TArray<FOGDefinitionReference> Required; Out.Passive.CollectRequiredDefinitions(Required);
        for (const auto& Ref:Required)
            if (Ref.System==TEXT("combat_resource")) AddReference(Out.Resources,Ref);
            else if (Ref.System!=TEXT("ability")) AddReference(Out.Sources,Ref);
        auto* Library=UOGDefinitionLibrary::Get();
        for (const auto& Ref:Out.Resources)
        {
            const auto* Resource=Library?Cast<UOGCombatResourceDefinition>(Library->Resolve(Ref.System,Ref.Id)):nullptr;
            if (Ref.System!=TEXT("combat_resource") || !Resource || !Resource->ValidateDefinition(Error))
            { if (Error.IsEmpty()) Error=TEXT("A composed passive requires its exact installed reaction/condition resource definition."); return false; }
        }
    }
    // Historical learning remains governed by its retained original proof.
    // New proposals must actually contribute mechanics, including when every
    // variable group is optional; a renamed envelope is not a new construction.
    if (!Composed && !Retained) return Missing(TEXT("The chosen construction contributes no actual native mechanics beyond its envelope."));
    if (!Rule.CompositionQualificationJson.IsEmpty())
    {
        if (Retained)
        {
            const TSharedPtr<FJsonObject>* Evidence=nullptr;
            if (!Retained->TryGetObjectField(TEXT("composition_qualification"),Evidence))
            { Error=TEXT("The original construction lost its whole-composition qualification evidence."); return false; }
            Proof->SetObjectField(TEXT("composition_qualification"),*Evidence);
        }
        else
        {
            auto Facts=MakeShared<FJsonObject>(),Composition=MakeShared<FJsonObject>(),Groups=MakeShared<FJsonObject>();
            Composition->SetArrayField(TEXT("inputs"),CompositionInputs);
            for (const auto& Slot:Rule.Slots)
            {
                auto Group=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> Values;
                for (const auto& Value:CompositionInputs)
                    if (Value->AsObject()->GetStringField(TEXT("slot"))==Slot.SlotId.ToString()) Values.Add(Value);
                Group->SetArrayField(TEXT("inputs"),Values); Group->SetStringField(TEXT("count_exact"),LexToString(Values.Num()));
                Groups->SetObjectField(Slot.SlotId.ToString(),Group);
            }
            Composition->SetObjectField(TEXT("groups"),Groups);
            Composition->SetStringField(TEXT("input_count_exact"),LexToString(Inputs.Num()));
            Composition->SetStringField(TEXT("native_role"),Out.Role.ToString());
            Composition->SetStringField(TEXT("packet_count_exact"),LexToString(Out.Ability.Packets.Num()));
            Composition->SetStringField(TEXT("effect_count_exact"),LexToString(Out.Ability.Effects.Num()));
            Composition->SetStringField(TEXT("trigger_count_exact"),LexToString(Out.Passive.Triggers.Num()));
            auto Native=PassiveOutput?StructJson(FOGNativePassiveSpecification::StaticStruct(),&Out.Passive,Error):
                StructJson(FOGNativeAbilityDefinition::StaticStruct(),&Out.Ability,Error);
            if (!Native) return false;
            Composition->SetObjectField(TEXT("native_structure"),Native);
            Facts->SetObjectField(TEXT("source_outcome"),SourceFacts); Facts->SetObjectField(TEXT("synthesis"),Composition);
            auto C=Context(Request,Tick,Facts,Host); bool Eligible=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Rule.CompositionQualificationJson,C,Eligible,Error)) return false;
            if (!Eligible) return Missing(TEXT("The actual inputs and resulting native structure do not satisfy the source's whole-construction requirements."));
            Proof->SetObjectField(TEXT("composition_qualification"),C.Evidence);
        }
    }
    auto Recipe=MakeShared<FJsonObject>(); Recipe->SetStringField(TEXT("owner_id"),Request.SubjectId.ToString());
    Recipe->SetStringField(TEXT("grammar_id"),Rule.DefinitionId.ToString()); Recipe->SetObjectField(TEXT("grammar_provenance"),GrammarProvenance);
    Recipe->SetArrayField(TEXT("inputs"),RecipeInputs);
    auto MechanicalRecipe=PassiveOutput?StructJson(FOGNativePassiveSpecification::StaticStruct(),&Out.Passive,Error):
        StructJson(FOGNativeAbilityDefinition::StaticStruct(),&Out.Ability,Error);
    if (!MechanicalRecipe) return false;
    Recipe->SetObjectField(TEXT("composed_primitives"),MechanicalRecipe);
    Recipe->SetStringField(TEXT("output_identity_scope"),Rule.OutputIdentityId.ToString()); Recipe->SetStringField(TEXT("output_version_scope"),Rule.OutputVersionId.ToString());
    Recipe->SetStringField(TEXT("role"),Rule.NativeRole.ToString()); Recipe->SetStringField(TEXT("replacement"),Rule.ReplacesSkillId.ToString());
    if (PassiveOutput)
    {
        Recipe->SetArrayField(TEXT("reaction_abilities"),ReactionProofs);
        Recipe->SetArrayField(TEXT("reaction_bindings"),BindingProofs);
        // Retain actual package revisions for dynamically earned constituents
        // as well as the grammar's statically declared primitive choices.
        TArray<FOGDefinitionReference> Closure=Out.Sources;
        for (const auto& Ref:Out.Resources) AddReference(Closure,Ref);
        Closure.Sort([](const auto& A,const auto& B)
        {return A.System==B.System?A.Id.ToString()<B.Id.ToString():A.System.ToString()<B.System.ToString();});
        TArray<TSharedPtr<FJsonValue>> ProvenanceRows; auto* Library=UOGDefinitionLibrary::Get();
        for (const auto& Ref:Closure)
        {
            auto* Asset=Library?Library->Resolve(Ref.System,Ref.Id):nullptr;
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("system"),Ref.System.ToString());
            Row->SetStringField(TEXT("id"),Ref.Id.ToString()); Row->SetNumberField(TEXT("minimum_version"),Ref.MinimumVersion);
            if (auto* Reusable=Cast<UOGReusableDefinition>(Asset))
            {
                TSharedPtr<FJsonObject> Provenance;
                if (!Reusable->ValidateDefinition(Error) ||
                    !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Reusable,Host,Provenance,Error)) return false;
                Row->SetObjectField(TEXT("provenance"),Provenance);
            }
            else if (const auto* Ability=Cast<UOGNativeCombatAbility>(Asset))
            {
                if (Ref.System!=TEXT("ability") || Ability->Definition.SkillId!=Ref.Id || !Ability->ValidateInstalled(Error)) return false;
                auto Snapshot=StructJson(FOGNativeAbilityDefinition::StaticStruct(),&Ability->Definition,Error); if (!Snapshot) return false;
                Row->SetObjectField(TEXT("native_source"),Snapshot);
            }
            else { Error=TEXT("The composed passive has a missing actual installed source dependency."); return false; }
            ProvenanceRows.Add(MakeShared<FJsonValueObject>(Row));
        }
        Recipe->SetArrayField(TEXT("dependency_provenance"),ProvenanceRows);
    }
    if (Rule.bHasWorldAbility)
    {
        auto WorldRecipe=StructJson(FOGWorldAbilitySpecification::StaticStruct(),&Rule.WorldAbility,Error); if (!WorldRecipe) return false;
        Recipe->SetObjectField(TEXT("world_delivery"),WorldRecipe);
    }
    const FString Hash=FMD5::HashAnsiString(*Write(Recipe)).ToLower();
    if (PassiveOutput)
    {
        Out.Passive.PassiveSkillId=FOGContentId(TEXT("synthesis:")+Hash);
        Out.Passive.IdentityId=Rule.OutputIdentityId; Out.Passive.VersionId=Rule.OutputVersionId;
        Out.Passive.OriginalSourceReference=Rule.OriginalSourceReference;
        for (int32 Index=0;Index<Out.Passive.Triggers.Num();++Index)
            Out.Passive.Triggers[Index].Trigger.TriggerId=FOGContentId(TEXT("synthesis_trigger:")+Hash+TEXT(":")+LexToString(Index));
        auto* Library=UOGDefinitionLibrary::Get();
        const FOGDefinitionResolver Resolve=[&](FName System,const FOGContentId& Id)->UDataAsset*
        {return Library?Library->Resolve(System,Id):nullptr;};
        const FOGNativePassiveAbilityResolver Reactions=[&](const FOGContentId& Id){return Out.FindAbility(Id);};
        if (!Out.Passive.Validate(Error) || !Out.Passive.ValidateResolvedReferences(Resolve,Error,Reactions)) return false;
    }
    else
    {
        Out.Ability.SkillId=FOGContentId(TEXT("synthesis:")+Hash);
        Out.Ability.IdentityId=Rule.OutputIdentityId; Out.Ability.VersionId=Rule.OutputVersionId;
        Out.Ability.OriginalSourceReference=Rule.OriginalSourceReference;
        if (!Out.Ability.Validate(Error)) return false;
        TArray<FOGContentId> Effects,Fields;
        Out.Ability.CollectMechanicalEffectReferences(Effects); Out.Ability.CollectFieldReferences(Fields);
        for (const auto& Effect:Effects) AddReference(Out.Sources,Reference(TEXT("effect"),Effect));
        for (const auto& Field:Fields) AddReference(Out.Sources,Reference(TEXT("combat_field"),Field));
    }
    if (Rule.bHasWorldAbility)
    {
        Out.bHasWorldAbility=true; Out.WorldAbility=Rule.WorldAbility;
        Out.WorldAbility.SkillId=Out.Ability.SkillId; Out.WorldAbility.IdentityId=Rule.OutputIdentityId; Out.WorldAbility.VersionId=Rule.OutputVersionId;
        Out.WorldAbility.OriginalSourceReference=Rule.OriginalSourceReference;
        if (!Out.WorldAbility.Validate(Error) || !Out.WorldAbility.ValidatePackets(Out.Ability,Error)) return false;
    }
    Proof->SetObjectField(TEXT("grammar_provenance"),GrammarProvenance); Proof->SetObjectField(TEXT("recipe"),Recipe);
    Proof->SetArrayField(TEXT("inputs"),InputProofs);
    auto Native=PassiveOutput?StructJson(FOGNativePassiveSpecification::StaticStruct(),&Out.Passive,Error):
        StructJson(FOGNativeAbilityDefinition::StaticStruct(),&Out.Ability,Error);
    if (!Native) return false;
    Proof->SetObjectField(PassiveOutput?TEXT("passive"):TEXT("ability"),Native);
    if (PassiveOutput) Proof->SetArrayField(TEXT("reaction_abilities"),ReactionProofs);
    if (Out.bHasWorldAbility)
    {
        auto World=StructJson(FOGWorldAbilitySpecification::StaticStruct(),&Out.WorldAbility,Error); if (!World) return false;
        Proof->SetObjectField(TEXT("world_ability"),World);
    }
    Qualified=true; return true;
}
}

namespace
{
bool InventionReceipt(IOGWorldStore& Store,const FOGEntityId& Subject,const FOGContentId& SkillId,
    const FOGEntityId& ReceiptId,int64 Tick,FOGWorldEvent& Event,TSharedPtr<FJsonObject>& Proof,FString& Error)
{
    Proof.Reset(); bool Found=false;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Event,Error)) return false;
    TSharedPtr<FJsonObject> Payload; const TArray<TSharedPtr<FJsonValue>>* Operations=nullptr;
    if (!Found || Event.EventType!=TEXT("character.advancement_applied") || Event.PrimaryEntity!=Subject || Event.WorldTick>Tick ||
        !Read(Event.PayloadJson,Payload,Error) || !Payload->TryGetArrayField(TEXT("operations"),Operations))
    { Error=TEXT("The invented technique has no actual committed developmental receipt for this individual."); return false; }
    for (const auto& Value:*Operations)
    {
        const auto Operation=Value && Value->Type==EJson::Object?Value->AsObject():nullptr;
        FString Kind,Id; const TSharedPtr<FJsonObject>* Candidate=nullptr;
        if (!Operation || !Operation->TryGetStringField(TEXT("kind"),Kind) || Kind!=TEXT("skill_invention") ||
            !Operation->TryGetStringField(TEXT("skill_id"),Id) || FOGContentId(Id)!=SkillId ||
            !Operation->TryGetObjectField(TEXT("invention"),Candidate)) continue;
        if (Proof) { Error=TEXT("An invention receipt cannot declare competing mechanics for one learned technique."); return false; }
        Proof=*Candidate;
    }
    if (!Proof) { Error=TEXT("The actual development receipt did not invent this technique."); return false; }
    return true;
}
bool ReadRetainedInternal(IOGWorldStore& Store,const FOGEntityId& Subject,const FOGContentId& SkillId,
    const FOGEntityId& ReceiptId,int64 Tick,FOGOptionalPackageHost* Host,FOGSynthesizedSkillProjection& Out,
    TSet<FString>& Stack,FString& Error)
{
    Out={}; const FString Key=Subject.ToString()+TEXT(":")+SkillId.ToString()+TEXT(":")+ReceiptId.ToString();
    if (Stack.Contains(Key)) { Error=TEXT("Original skill provenance contains a causal synthesis cycle."); return false; }
    Stack.Add(Key);
    struct FRelease { TSet<FString>& Set; FString Key; ~FRelease(){Set.Remove(Key);} } Release{Stack,Key};
    FOGWorldEvent Event; TSharedPtr<FJsonObject> Proof;
    if (!InventionReceipt(Store,Subject,SkillId,ReceiptId,Tick,Event,Proof,Error)) return false;
    FOGEntityId Owner,RecordedReceipt,Qualification,Source; FString Schema,RecordedSkill,Profile,ParentRule,OperationId,Required;
    int64 Observed=-1; bool DefaultSelected=false,Selectable=false;
    if (!Proof->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.skill_invention.v1") ||
        !Id(Proof,TEXT("owner_id"),Owner) || Owner!=Subject || !Id(Proof,TEXT("receipt_id"),RecordedReceipt) || RecordedReceipt!=ReceiptId ||
        !Id(Proof,TEXT("qualification_receipt_id"),Qualification) || !Id(Proof,TEXT("source_event_id"),Source) ||
        !Proof->TryGetStringField(TEXT("skill_id"),RecordedSkill) || FOGContentId(RecordedSkill)!=SkillId ||
        !Proof->TryGetStringField(TEXT("grammar_id"),Profile) || !Proof->TryGetStringField(TEXT("advancement_definition_id"),ParentRule) ||
        !Proof->TryGetStringField(TEXT("operation_id"),OperationId) || !Proof->TryGetStringField(TEXT("required_skill_state"),Required) ||
        !Proof->TryGetBoolField(TEXT("selected"),DefaultSelected) || !Proof->TryGetBoolField(TEXT("owner_selectable"),Selectable) ||
        !Integer(Proof,TEXT("world_tick"),Observed,-1) || Observed!=Event.WorldTick || !Event.RelatedEntities.Contains(Qualification))
    { Error=TEXT("The invented technique has lost its exact original identity, source or chronology."); return false; }
    bool Found=false; FOGWorldEvent QualificationEvent;
    if (!Store.TryReadWorldEvent(Qualification,Found,QualificationEvent,Error)) return false;
    TSharedPtr<FJsonObject> QualificationPayload; FString QualifiedRule;
    if (!Found || QualificationEvent.EventType!=TEXT("character.advancement_qualified") || QualificationEvent.PrimaryEntity!=Subject ||
        QualificationEvent.WorldTick!=Observed || !QualificationEvent.RelatedEntities.Contains(Source) ||
        !Read(QualificationEvent.PayloadJson,QualificationPayload,Error) ||
        !QualificationPayload->TryGetStringField(TEXT("definition_id"),QualifiedRule) || QualifiedRule!=ParentRule)
    { Error=TEXT("The invented technique is not backed by its actual source-qualified advancement."); return false; }
    auto* Advancement=Definition(FOGContentId(ParentRule),Error); auto* Rule=Grammar(FOGContentId(Profile),Error);
    const auto* Operation=Advancement?Advancement->Operations.FindByPredicate([&](const auto& Candidate)
    {
        return Candidate.Kind==EOGCharacterAdvancementOperation::SkillInvention && Candidate.Id==FOGContentId(OperationId) &&
            Candidate.NativeDefinition.System==UOGSkillSynthesisDefinition::SystemId() && Candidate.NativeDefinition.Id==FOGContentId(Profile) &&
            Candidate.ResultState==FName(*Required);
    }):nullptr;
    if (!Rule || !Operation) { if (Error.IsEmpty()) Error=TEXT("The original ability no longer has its exact installed qualifying operation."); return false; }
    FOGCharacterAdvancementRequest Request; Request.SubjectId=Subject; Request.ActorId=Subject; Request.SourceEventId=Source;
    Request.DefinitionId=Advancement->DefinitionId;
    TSharedPtr<FJsonObject> Compiled; bool Qualified=false; FString Reason;
    if (!Compile(Store,Host,Request,*Rule,Observed,Proof,Out,Compiled,Qualified,Reason,Stack,Error)) return false;
    if (!Qualified) { Error=Reason; return false; }
    const TSharedPtr<FJsonObject>* ExpectedRecipe=nullptr;
    if (Out.GetSkillId()!=SkillId || !Proof->TryGetObjectField(TEXT("recipe"),ExpectedRecipe) ||
        Write(*ExpectedRecipe)!=Write(Compiled->GetObjectField(TEXT("recipe"))))
    { Error=TEXT("The invented technique's immutable mechanics differ from its actual bounded synthesis."); return false; }
    const TSharedPtr<FJsonObject>* ExpectedNative=nullptr;
    if (Out.IsPassive())
    {
        FOGNativePassiveSpecification Expected; const TArray<TSharedPtr<FJsonValue>> *Reactions=nullptr,*CompiledReactions=nullptr;
        if (Proof->HasField(TEXT("ability")) || !Proof->TryGetObjectField(TEXT("passive"),ExpectedNative) ||
            !ReadStruct(*ExpectedNative,FOGNativePassiveSpecification::StaticStruct(),&Expected,Error) ||
            !FOGNativePassiveSpecification::StaticStruct()->CompareScriptStruct(&Expected,&Out.Passive,0) ||
            !Proof->TryGetArrayField(TEXT("reaction_abilities"),Reactions) ||
            !Compiled->TryGetArrayField(TEXT("reaction_abilities"),CompiledReactions) || Reactions->Num()!=CompiledReactions->Num())
        { if (Error.IsEmpty()) Error=TEXT("The invented passive has lost its exact trigger or reaction source proof."); return false; }
        for (int32 Index=0;Index<Reactions->Num();++Index)
        {
            const auto& Saved=(*Reactions)[Index]; const auto& Actual=(*CompiledReactions)[Index];
            if (!Saved || Saved->Type!=EJson::Object || !Actual || Actual->Type!=EJson::Object ||
                Write(Saved->AsObject())!=Write(Actual->AsObject()))
            { Error=TEXT("A retained passive reaction differs from its actual earned/installed synthesis input."); return false; }
        }
    }
    else
    {
        FOGNativeAbilityDefinition Expected;
        if (Proof->HasField(TEXT("passive")) || Proof->HasField(TEXT("reaction_abilities")) ||
            !Proof->TryGetObjectField(TEXT("ability"),ExpectedNative) ||
            !ReadStruct(*ExpectedNative,FOGNativeAbilityDefinition::StaticStruct(),&Expected,Error) || !(Expected==Out.Ability))
        { if (Error.IsEmpty()) Error=TEXT("The invented action differs from its exact native synthesis proof."); return false; }
    }
    if (Proof->HasField(TEXT("world_ability"))!=Out.bHasWorldAbility)
    { Error=TEXT("An invented technique cannot acquire or lose physical delivery outside its authored evolution."); return false; }
    if (Out.bHasWorldAbility)
    {
        const TSharedPtr<FJsonObject>* ExpectedWorld=nullptr;
        if (!Proof->TryGetObjectField(TEXT("world_ability"),ExpectedWorld) ||
            Write(*ExpectedWorld)!=Write(Compiled->GetObjectField(TEXT("world_ability"))))
        { Error=TEXT("The invented technique lost its original physical timing/delivery proof."); return false; }
    }
    Out.ReceiptId=ReceiptId; Out.bOwnerSelectable=Selectable && Operation->bAllowOwnerSelection;
    // ReadRetained proves mechanics, never a later current selection. ReadRecord
    // supplies the independent choice at the admitted observation boundary.
    Out.bSelected=false; AddReference(Out.Sources,Reference(UOGCharacterAdvancementDefinition::SystemId(),Advancement->DefinitionId));
    return true;
}
bool ReadRecordInternal(IOGWorldStore& Store,const FOGEntitySkillRecord& Skill,int64 Tick,
    FOGOptionalPackageHost* Host,FOGSynthesizedSkillProjection& Out,TSet<FString>& Stack,FString& Error)
{
    Out={}; TSharedPtr<FJsonObject> State;
    if (!DevelopmentObject(Skill.DevelopmentStateJson,State,Error)) return false;
    const TSharedPtr<FJsonObject>* Invention=nullptr;
    if (!State->TryGetObjectField(TEXT("skill_invention"),Invention))
    {
        if (State->HasField(TEXT("skill_invention"))) { Error=TEXT("The learned invention record is malformed."); return false; }
        return true;
    }
    bool Suspended=false; State->TryGetBoolField(TEXT("native_integration_suspended"),Suspended);
    if (Suspended || Skill.CurrentState==TEXT("lost") || Skill.CurrentState==TEXT("sealed")) return true;
    FString Required; FOGEntityId Receipt; bool Selected=false;
    if (!(*Invention)->TryGetStringField(TEXT("required_skill_state"),Required) || !Id(*Invention,TEXT("receipt_id"),Receipt) ||
        !(*Invention)->TryGetBoolField(TEXT("selected"),Selected)) return false;
    bool Current=false;
    if (!FOGCharacterProgressionService::ReadSkillStateAt(Store,Skill,FName(*Required),Tick,Current,Error)) return false;
    if (!Current) return true;
    FOGWorldEvent Event; TSharedPtr<FJsonObject> Expected;
    if (!InventionReceipt(Store,Skill.OwnerEntityId,Skill.SkillId,Receipt,Tick,Event,Expected,Error) || Write(Expected)!=Write(*Invention))
    { if (Error.IsEmpty()) Error=TEXT("The learned invention differs from its immutable original development receipt."); return false; }
    if (!ReadRetainedInternal(Store,Skill.OwnerEntityId,Skill.SkillId,Receipt,Tick,Host,Out,Stack,Error)) return false;
    const TSharedPtr<FJsonObject>* Selection=nullptr;
    if (State->TryGetObjectField(TEXT("native_selection"),Selection))
    {
        FOGEntityId SelectionId,LearningId; int64 SelectedAt=-1;
        if (!Id(*Selection,TEXT("selection_receipt_id"),SelectionId) || !Id(*Selection,TEXT("learning_receipt_id"),LearningId) || LearningId!=Receipt ||
            !Integer(*Selection,TEXT("world_tick"),SelectedAt,-1) || SelectedAt<Event.WorldTick || SelectedAt>Tick ||
            !(*Selection)->TryGetBoolField(TEXT("selected"),Selected))
        { Error=TEXT("The invented technique's selection has lost its separate learning/choice chronology."); return false; }
        bool Found=false; FOGWorldEvent Choice; TSharedPtr<FJsonObject> Payload; const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if (!Store.TryReadWorldEvent(SelectionId,Found,Choice,Error)) return false;
        if (!Found || Choice.EventType!=TEXT("character.skill_selection_changed") || Choice.PrimaryEntity!=Skill.OwnerEntityId ||
            Choice.WorldTick!=SelectedAt || !Choice.RelatedEntities.Contains(Receipt) || !Read(Choice.PayloadJson,Payload,Error) ||
            !Payload->TryGetArrayField(TEXT("selections"),Rows))
        { Error=TEXT("The invented technique has no actual owner-directed selection receipt."); return false; }
        const bool Recorded=Rows->ContainsByPredicate([&](const auto& Value)
        {
            auto Row=Value && Value->Type==EJson::Object?Value->AsObject():nullptr; FString Id; const TSharedPtr<FJsonObject>* Saved=nullptr;
            return Row && Row->TryGetStringField(TEXT("skill_id"),Id) && FOGContentId(Id)==Skill.SkillId &&
                Row->TryGetObjectField(TEXT("selection"),Saved) && Write(*Saved)==Write(*Selection);
        });
        if (!Recorded) { Error=TEXT("The invented skill choice differs from its actual selection outcome."); return false; }
    }
    else if (State->HasField(TEXT("native_selection"))) { Error=TEXT("The invented skill choice is malformed."); return false; }
    Out.bSelected=Selected; return true;
}
}

bool FOGCharacterSkillSynthesisService::IsSynthesisRecord(const FOGEntitySkillRecord& Skill)
{
    TSharedPtr<FJsonObject> State;
    return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Skill.DevelopmentStateJson),State) && State && State->HasField(TEXT("skill_invention"));
}
bool FOGCharacterSkillSynthesisService::ReadLearned(IOGWorldStore& Store,const FOGEntityId& Subject,const FOGContentId& SkillId,
    int64 Tick,FOGOptionalPackageHost* Host,FOGSynthesizedSkillProjection& Out,FString& Error)
{
    Out={}; TArray<FOGEntitySkillRecord> Skills;
    if (!Store.ListEntitySkills(Subject,Skills,Error)) return false;
    const auto* Skill=Skills.FindByPredicate([&](const auto& Row){return Row.SkillId==SkillId;});
    if (!Skill) return true;
    return ReadRecord(Store,*Skill,Tick,Host,Out,Error);
}
bool FOGCharacterSkillSynthesisService::ReadRecord(IOGWorldStore& Store,const FOGEntitySkillRecord& Skill,int64 Tick,
    FOGOptionalPackageHost* Host,FOGSynthesizedSkillProjection& Out,FString& Error)
{
    TSet<FString> Stack; return ReadRecordInternal(Store,Skill,Tick,Host,Out,Stack,Error);
}
bool FOGCharacterSkillSynthesisService::ReadRetained(IOGWorldStore& Store,const FOGEntityId& Subject,const FOGContentId& SkillId,
    const FOGEntityId& ReceiptId,int64 Tick,FOGOptionalPackageHost* Host,FOGSynthesizedSkillProjection& Out,FString& Error)
{
    TSet<FString> Stack; return ReadRetainedInternal(Store,Subject,SkillId,ReceiptId,Tick,Host,Out,Stack,Error);
}

bool FOGCharacterSkillSynthesisService::Qualify(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGCharacterAdvancementRequest& Request,const FOGCharacterAdvancementOperation& Operation,int64 Tick,
    bool& Qualified,TSharedPtr<FJsonObject>& Evidence,FString& Reason,FString& Error)
{
    Qualified=false; Evidence=MakeShared<FJsonObject>(); auto* Rule=Grammar(Operation.NativeDefinition.Id,Error); if (!Rule) return false;
    FOGSynthesizedSkillProjection Projection; TSharedPtr<FJsonObject> Compilation; TSet<FString> Stack;
    if (!Compile(Store,Host,Request,*Rule,Tick,nullptr,Projection,Compilation,Qualified,Reason,Stack,Error)) return false;
    if (!Qualified) return true;
    Evidence->SetStringField(TEXT("operation_id"),Operation.Id.ToString()); Evidence->SetStringField(TEXT("grammar_id"),Rule->DefinitionId.ToString());
    Evidence->SetStringField(TEXT("output_skill_id"),Projection.GetSkillId().ToString()); Evidence->SetObjectField(TEXT("compilation"),Compilation);
    return true;
}

bool FOGCharacterSkillSynthesisService::Apply(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGCharacterAdvancementRequest& Request,const FOGCharacterAdvancementOperation& Operation,const FOGEntityId& Qualification,
    const FOGEntityId& Receipt,int64 Tick,FOGContentId& OutSkillId,TSharedPtr<FJsonObject>& OutProof,FString& Error)
{
    OutSkillId={}; OutProof.Reset();
    if (!Store.IsWriteTransactionActive()) { Error=TEXT("Original ability invention belongs to the actual qualified development transaction."); return false; }
    auto* Rule=Grammar(Operation.NativeDefinition.Id,Error); if (!Rule) return false;
    FOGSynthesizedSkillProjection Result; TSharedPtr<FJsonObject> Proof; TSet<FString> Stack; bool Eligible=false; FString Reason;
    if (!Compile(Store,Host,Request,*Rule,Tick,nullptr,Result,Proof,Eligible,Reason,Stack,Error)) return false;
    if (!Eligible) { Error=Reason; return false; }
    bool Found=false; FOGWorldEvent QualifiedEvent; TSharedPtr<FJsonObject> QualifiedPayload;
    const TSharedPtr<FJsonObject>* Evidence=nullptr; const TArray<TSharedPtr<FJsonValue>>* Inventions=nullptr;
    if (!Store.TryReadWorldEvent(Qualification,Found,QualifiedEvent,Error)) return false;
    if (!Found || QualifiedEvent.EventType!=TEXT("character.advancement_qualified") || QualifiedEvent.PrimaryEntity!=Request.SubjectId ||
        QualifiedEvent.WorldTick!=Tick || !Read(QualifiedEvent.PayloadJson,QualifiedPayload,Error) ||
        !QualifiedPayload->TryGetObjectField(TEXT("qualification"),Evidence) || !(*Evidence)->TryGetArrayField(TEXT("skill_inventions"),Inventions))
    { Error=TEXT("Original invention requires its actual immutable input/experience qualification."); return false; }
    const bool Matches=Inventions->ContainsByPredicate([&](const auto& Value)
    {
        auto Row=Value && Value->Type==EJson::Object?Value->AsObject():nullptr; FString Id,Skill;
        const TSharedPtr<FJsonObject>* Compilation=nullptr;
        return Row && Row->TryGetStringField(TEXT("operation_id"),Id) && FOGContentId(Id)==Operation.Id &&
            Row->TryGetStringField(TEXT("output_skill_id"),Skill) && FOGContentId(Skill)==Result.GetSkillId() &&
            Row->TryGetObjectField(TEXT("compilation"),Compilation) && Write(*Compilation)==Write(Proof);
    });
    if (!Matches) { Error=TEXT("The actual synthesis inputs changed after their qualified observation."); return false; }
    Proof->SetStringField(TEXT("schema"),TEXT("noworld.skill_invention.v1")); Proof->SetStringField(TEXT("owner_id"),Request.SubjectId.ToString());
    Proof->SetStringField(TEXT("skill_id"),Result.GetSkillId().ToString()); Proof->SetStringField(TEXT("receipt_id"),Receipt.ToString());
    Proof->SetStringField(TEXT("qualification_receipt_id"),Qualification.ToString()); Proof->SetStringField(TEXT("source_event_id"),Request.SourceEventId.ToString());
    Proof->SetStringField(TEXT("grammar_id"),Rule->DefinitionId.ToString()); Proof->SetStringField(TEXT("advancement_definition_id"),Request.DefinitionId.ToString());
    Proof->SetStringField(TEXT("operation_id"),Operation.Id.ToString()); Proof->SetStringField(TEXT("required_skill_state"),Operation.ResultState.ToString());
    Proof->SetBoolField(TEXT("selected"),Operation.bSelectForKit); Proof->SetBoolField(TEXT("owner_selectable"),Operation.bAllowOwnerSelection);
    PutInteger(Proof,TEXT("world_tick"),Tick);
    TArray<FOGEntitySkillRecord> Existing;
    if (!Store.ListEntitySkills(Request.SubjectId,Existing,Error)) return false;
    const auto* Previous=Existing.FindByPredicate([&](const auto& Skill){return Skill.SkillId==Result.GetSkillId();});
    if (Previous && !IsSynthesisRecord(*Previous))
    { Error=TEXT("The generated original technique identity already belongs to a different learned source."); return false; }
    FOGEntitySkillRecord Skill=Previous?*Previous:FOGEntitySkillRecord(); Skill.OwnerEntityId=Request.SubjectId;
    Skill.SkillId=Result.GetSkillId(); Skill.CurrentState=Operation.ResultState; if (!Previous) Skill.LearnedWorldTick=Tick;
    TSharedPtr<FJsonObject> State;
    if (!MergeState(Skill.DevelopmentStateJson,Operation.StatePatchJson,State,Error)) return false;
    State->SetObjectField(TEXT("skill_invention"),Proof); State->RemoveField(TEXT("native_integration")); State->RemoveField(TEXT("native_selection"));
    State->SetBoolField(TEXT("native_integration_suspended"),false); RecordProvenance(State,Request.DefinitionId,Request.SourceEventId,Receipt,Tick);
    Skill.DevelopmentStateJson=Write(State);
    FOGSkillProvenanceRecord Provenance; Provenance.OwnerEntityId=Request.SubjectId; Provenance.SkillId=Skill.SkillId;
    Provenance.SourceKind=TEXT("original_skill_invention"); Provenance.SourceContentOrEntityId=Qualification.ToString(); Provenance.SourceWorldTick=Tick;
    if (!FOGCharacterProgressionService(Store,Host).LearnSkill(Skill,{Provenance},Error)) return false;
    OutSkillId=Skill.SkillId; OutProof=Proof; return true;
}
