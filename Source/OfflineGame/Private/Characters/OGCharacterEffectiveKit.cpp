#include "Characters/OGCharacterEffectiveKit.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Progression/OGCharacterAdvancementService.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGPersonalWorldSynthesis.h"
#include "World/OGEquipmentGameplayService.h"
#include "World/OGEquipmentDevelopmentService.h"
#include "World/OGPhysicalItemStack.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatPassive.h"
#include "Combat/OGCombatResourceDefinition.h"
#include "Dom/JsonObject.h"
#include "JsonObjectConverter.h"
#include "Misc/Base64.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool Contains(const FOGResolvedSkillSet& Kit,const FOGContentId& Skill)
{ return Kit.ActiveSkills.Contains(Skill) || Kit.PassiveSkills.Contains(Skill) || Kit.IsUltimate(Skill); }
struct FPending
{
    FName Role,SourceSystem=TEXT("character_advancement"); FOGDefinitionReference Skill; FOGContentId Replace,Source; FOGEntityId Item;
    TArray<FOGDefinitionReference> Resources;
    int32 SynthesisIndex=INDEX_NONE;
};
FString Json(const TSharedPtr<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
FOGEntityId EntityField(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key)
{ FString Text; FGuid Guid; return Object->TryGetStringField(Key,Text) && FGuid::Parse(Text,Guid)?FOGEntityId(Guid):FOGEntityId(); }
bool WriteSnapshot(const TSharedPtr<FJsonObject>& Object,const TCHAR* Field,UScriptStruct* Type,const void* Value,FString& Error)
{
    TArray<uint8> Bytes; FMemoryWriter Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    Type->SerializeItem(Archive,const_cast<void*>(Value),nullptr);
    if (Archive.IsError()) { Error=TEXT("The exact admitted skill/equipment witness could not be retained."); return false; }
    Object->SetStringField(Field,FBase64::Encode(Bytes)); return true;
}
bool ReadSnapshot(const TSharedPtr<FJsonObject>& Object,const TCHAR* Field,UScriptStruct* Type,void* Value,FString& Error)
{
    FString Encoded; TArray<uint8> Bytes;
    if (!Object->TryGetStringField(Field,Encoded) || !FBase64::Decode(Encoded,Bytes))
    { Error=TEXT("An exact admitted skill/equipment witness is missing or malformed."); return false; }
    FMemoryReader Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    Type->SerializeItem(Archive,Value,nullptr);
    if (Archive.IsError() || Memory.Tell()!=Memory.TotalSize())
    { Error=TEXT("An exact admitted skill/equipment witness has an unsupported payload."); return false; }
    return true;
}
bool Grant(FOGCharacterEffectiveKitProjection& Out,const FOGContentId& Identity,FName Role,
    const FOGDefinitionReference& Ref,const FOGContentId& Replace,FString& Error,
    const FOGSynthesizedSkillProjection* Synthesized=nullptr)
{
    auto* Library=UOGDefinitionLibrary::Get(); const auto* Mechanism=FOGNativeCombatMechanisms::Find(Identity,Out.Skills.CurrentForm);
    if (Role!=TEXT("active") && Role!=TEXT("passive") && Role!=TEXT("ultimate"))
    { Error=TEXT("An integrated native skill requires its exact authored kit role."); return false; }
    if (Mechanism && (!Mechanism->ClaimsSkill || Mechanism->Claims(Ref.Id) || (!Replace.IsEmpty() && Mechanism->Claims(Replace))))
    { Error=TEXT("An earned integration cannot replace or borrow exclusive native mechanism authority."); return false; }
    if (Synthesized)
    {
        if (Synthesized->Role!=Role || Ref.System!=(Synthesized->IsPassive()?TEXT("passive"):TEXT("ability")) ||
            Ref.Id!=Synthesized->GetSkillId() || (Library && Library->Resolve(Ref.System,Ref.Id)))
        { if (Error.IsEmpty()) Error=TEXT("An invented technique lacks its exact derived authority or collides with an installed skill."); return false; }
        if (Synthesized->IsPassive())
        {
            FOGCombatUnitState Source; Source.IdentityId=Identity; Source.SkillSet=Out.Skills;
            Source.SkillSet.PassiveSkills.AddUnique(Ref.Id);
            if (!Synthesized->Passive.Validate(Error) || !Synthesized->Passive.MatchesSource(Source))
            { if (Error.IsEmpty()) Error=TEXT("The invented passive does not match this individual's actual native scope."); return false; }
            for (const auto& Ability:Synthesized->ReactionAbilities)
                if (!Ability.Validate(Error) || !Ability.MatchesSource(Identity,Out.Skills.CurrentForm))
                { if (Error.IsEmpty()) Error=TEXT("An invented passive reaction cannot borrow another Identity or Version's executor."); return false; }
        }
        else if (!Synthesized->Ability.Validate(Error) || !Synthesized->Ability.MatchesSource(Identity,Out.Skills.CurrentForm))
        { if (Error.IsEmpty()) Error=TEXT("An invented action does not match this individual's actual native scope."); return false; }
    }
    else if (Role==TEXT("passive"))
    {
        const auto* Passive=Library?Cast<UOGNativeCombatPassive>(Library->Resolve(Ref.System,Ref.Id)):nullptr;
        FOGCombatUnitState Source; Source.IdentityId=Identity; Source.SkillSet=Out.Skills;
        Source.SkillSet.PassiveSkills.AddUnique(Ref.Id);
        if (Ref.System!=TEXT("passive") || !Passive || !Passive->ValidateDefinition(Error) || !Passive->Specification.MatchesSource(Source))
        { if (Error.IsEmpty()) Error=TEXT("Selected passive lacks its installed compatible execution source."); return false; }
    }
    else
    {
        const auto* Ability=Library?Cast<UOGNativeCombatAbility>(Library->Resolve(Ref.System,Ref.Id)):nullptr;
        if (Ref.System!=TEXT("ability") || !Ability || !Ability->ValidateInstalled(Error) ||
            !Ability->Definition.MatchesSource(Identity,Out.Skills.CurrentForm))
        { if (Error.IsEmpty()) Error=TEXT("Selected technique lacks its installed compatible execution source."); return false; }
    }
    if (!Replace.IsEmpty() && Replace!=Ref.Id && !Contains(Out.Skills,Ref.Id))
    {
        bool SameRole=Role==TEXT("active")?Out.Skills.ActiveSkills.Contains(Replace):
            Role==TEXT("passive")?Out.Skills.PassiveSkills.Contains(Replace):Out.Skills.IsUltimate(Replace);
        if (!SameRole) { Error=TEXT("Selected synthesis does not match the skill it replaces in this character's current kit."); return false; }
        Out.Skills.ActiveSkills.Remove(Replace); Out.Skills.PassiveSkills.Remove(Replace);
        auto Ultimates=Out.Skills.GetUltimateSkills(); Ultimates.Remove(Replace);
        Out.Skills.UltimateSkills=Ultimates; Out.Skills.UltimateSkill=Ultimates.IsEmpty()?FOGContentId():Ultimates[0];
    }
    if (Contains(Out.Skills,Ref.Id))
    {
        const bool SameRole=Role==TEXT("active")?Out.Skills.ActiveSkills.Contains(Ref.Id):
            Role==TEXT("passive")?Out.Skills.PassiveSkills.Contains(Ref.Id):Out.Skills.IsUltimate(Ref.Id);
        if (!SameRole) { Error=TEXT("A skill cannot occupy conflicting native kit roles."); return false; }
    }
    else if (Role==TEXT("active")) Out.Skills.ActiveSkills.Add(Ref.Id);
    else if (Role==TEXT("passive")) Out.Skills.PassiveSkills.Add(Ref.Id);
    else { auto Ultimates=Out.Skills.GetUltimateSkills(); Ultimates.Add(Ref.Id);
        Out.Skills.UltimateSkills=Ultimates; Out.Skills.UltimateSkill=Ultimates[0]; }
    if (!Synthesized) Out.Sources.Add(Ref);
    return true;
}
bool Compose(const FOGContentId& Identity,TArray<FPending> Pending,FOGCharacterEffectiveKitProjection& Out,FString& Error)
{
    while (!Pending.IsEmpty())
    {
        bool Progress=false;
        for (int32 Index=0;Index<Pending.Num();)
        {
            const auto P=Pending[Index];
            if (!P.Replace.IsEmpty() && P.Replace!=P.Skill.Id && !Contains(Out.Skills,P.Replace) && !Contains(Out.Skills,P.Skill.Id)) { ++Index; continue; }
            const bool IndependentlyGranted=Contains(Out.Skills,P.Skill.Id) && !Out.EquipmentSources.Contains(P.Skill.Id);
            const auto* Derived=Out.Synthesized.IsValidIndex(P.SynthesisIndex)?&Out.Synthesized[P.SynthesisIndex]:nullptr;
            if (!Grant(Out,Identity,P.Role,P.Skill,P.Replace,Error,Derived)) return false;
            FOGDefinitionReference Source; Source.System=P.Item.IsValid()?FName(TEXT("equipment_behavior")):P.SourceSystem;
            Source.Id=P.Source; Out.Sources.Add(Source); Out.Resources.Append(P.Resources);
            if (P.Item.IsValid() && !IndependentlyGranted) Out.EquipmentSources.FindOrAdd(P.Skill.Id).AddUnique(P.Item);
            else if (!P.Item.IsValid()) Out.EquipmentSources.Remove(P.Skill.Id);
            Pending.RemoveAt(Index); Progress=true;
        }
        if (!Progress) { Error=TEXT("Selected skill integrations contain a cycle, unavailable predecessor or conflicting replacement."); return false; }
    }
    if (Out.Skills.HasDuplicateSkills()) { Error=TEXT("Effective character kit contains conflicting skill roles."); return false; }
    if (const auto* Mechanism=FOGNativeCombatMechanisms::Find(Identity,Out.Skills.CurrentForm))
        if (!Mechanism->ValidateKit(Out.Skills,Error)) return false;
    return true;
}
FPending Learned(const FOGNativeLearnedSkillIntegration& Integration)
{
    FPending P; P.Role=Integration.Role; P.Skill=Integration.Definition; P.Replace=Integration.ReplacesSkillId;
    P.Source=Integration.SourceDefinitionId; P.SourceSystem=Integration.SourceDefinitionSystem; P.Resources=Integration.Resources; return P;
}
FPending Equipped(const FOGEquipmentFunctionGrant& Function)
{
    FPending P; P.Role=Function.Function.Role==EOGEquipmentSkillRole::Passive?TEXT("passive"):
        Function.Function.Role==EOGEquipmentSkillRole::Ultimate?TEXT("ultimate"):TEXT("active");
    P.Skill=Function.Function.Skill; P.Replace=Function.Function.ReplacesSkillId; P.Source=Function.BehaviorId;
    P.Item=Function.ItemId; P.Resources=Function.Function.Resources; return P;
}
FPending Invented(FOGSynthesizedSkillProjection Projection,FOGCharacterEffectiveKitProjection& Out)
{
    FPending P; P.Role=Projection.Role; P.Skill.System=Projection.IsPassive()?TEXT("passive"):TEXT("ability"); P.Skill.Id=Projection.GetSkillId();
    P.Replace=Projection.ReplacesSkillId;
    P.Source=Projection.Grammar.Id; P.SourceSystem=Projection.Grammar.System; P.Resources=Projection.Resources;
    Out.Sources.Append(Projection.Sources); Out.Sources.Add(Projection.Grammar);
    P.SynthesisIndex=Out.Synthesized.Add(MoveTemp(Projection)); return P;
}
TSharedPtr<FJsonObject> SynthesisProof(const FOGSynthesizedSkillProjection& Projection)
{
    auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("skill_id"),Projection.GetSkillId().ToString());
    Row->SetStringField(TEXT("receipt_id"),Projection.ReceiptId.ToString());
    auto Command=MakeShared<FJsonObject>(); Command->SetStringField(TEXT("role"),Projection.Role.ToString());
    Command->SetStringField(TEXT("label"),Projection.DisplayName.ToString());
    Command->SetStringField(TEXT("hint"),Projection.Description.ToString());
    if (!Projection.IsPassive())
    {
        Command->SetStringField(TEXT("motion"),Projection.Ability.MotionSemantic.ToString());
        Command->SetNumberField(TEXT("targets"),static_cast<int32>(Projection.Ability.Targets));
    }
    Row->SetObjectField(TEXT("command"),Command); return Row;
}
}

bool FOGCharacterEffectiveKit::Resolve(IOGWorldStore& Store,const FOGEntityId& Entity,const FOGContentId& Identity,
    const FOGContentId& Version,int64 Tick,FOGOptionalPackageHost* Host,FOGCharacterEffectiveKitProjection& Out,FString& Error)
{
    Out={};
    if (!Entity.IsValid() || Tick<0) { Error=TEXT("Effective kit requires an exact body and canonical observation tick."); return false; }
    FOGFoundationCharacterPhysicalProjection Physical; FOGFoundationCharacterContext Context; Context.EntityId=Entity;
    if (!FOGFoundationCharacterRuntime(Store,Host).ProjectPhysicalState(Context,Physical,Error)) return false;
    if (Physical.bHasManifestation && (Physical.Manifestation.ManifestationId!=Entity || Physical.Manifestation.IdentityId!=Identity || Physical.Manifestation.ActiveVersionId!=Version ||
        !Physical.Manifestation.IsLiveLifecycle() || Physical.Manifestation.AcquisitionWorldTick<0 || Physical.Manifestation.AcquisitionWorldTick>Tick))
    { Error=TEXT("Effective kit requires the character's actual current independent Manifestation."); return false; }
    if (Physical.bHasManifestation && !FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Physical.Manifestation,Tick,Error)) return false;
    if (!UOGCharacterGameplayDefinition::ResolveInstalledKit(Identity,Version,Out.Skills,Error)) return false;
    Physical.Skills.Sort([](const auto& A,const auto& B){return A.SkillId.ToString()<B.SkillId.ToString();});
    TArray<FPending> Pending;
    auto Authority=MakeShared<FJsonObject>(); Authority->SetStringField(TEXT("schema"),TEXT("noworld.effective_kit.v1"));
    Authority->SetStringField(TEXT("entity_id"),Entity.ToString()); Authority->SetStringField(TEXT("identity_id"),Identity.ToString());
    Authority->SetStringField(TEXT("version_id"),Version.ToString()); Authority->SetStringField(TEXT("world_tick_exact"),LexToString(Tick));
    TArray<TSharedPtr<FJsonValue>> LearnedSources,EquipmentSources,PersonalSources,SynthesisSources;
    for (const auto& Skill:Physical.Skills)
    {
        if (FOGCharacterSkillSynthesisService::IsSynthesisRecord(Skill))
        {
            FOGSynthesizedSkillProjection Projection;
            if (!FOGCharacterSkillSynthesisService::ReadRecord(Store,Skill,Tick,Host,Projection,Error)) return false;
            if (!Projection.bSelected) continue;
            auto Proof=SynthesisProof(Projection);
            if (!WriteSnapshot(Proof,TEXT("record_base64"),FOGEntitySkillRecord::StaticStruct(),&Skill,Error)) return false;
            SynthesisSources.Add(MakeShared<FJsonValueObject>(Proof));
            Pending.Add(Invented(MoveTemp(Projection),Out)); continue;
        }
        FOGNativeLearnedSkillIntegration Integration;
        if (!FOGCharacterAdvancementService::ReadNativeSkillIntegration(Store,Skill,Tick,Integration,Error)) return false;
        if (!Integration.bSelected) continue;
        Pending.Add(Learned(Integration));
        auto Record=MakeShared<FJsonObject>();
        if (!WriteSnapshot(Record,TEXT("record_base64"),FOGEntitySkillRecord::StaticStruct(),&Skill,Error)) return false;
        LearnedSources.Add(MakeShared<FJsonValueObject>(Record));
    }
    TArray<FOGNativeLearnedSkillIntegration> Personal; TArray<FName> PersonalCapabilities;
    if (!FOGPersonalWorldSynthesisService::ReadIntegrations(Store,Entity,Tick,Personal,PersonalCapabilities,Error)) return false;
    TSet<FOGEntityId> PersonalReceipts;
    for (const auto& Integration:Personal)
    {
        if (!Integration.bSelected) continue;
        Pending.Add(Learned(Integration));
        if (!PersonalReceipts.Contains(Integration.SourceReceiptId))
        { PersonalSources.Add(MakeShared<FJsonValueString>(Integration.SourceReceiptId.ToString())); PersonalReceipts.Add(Integration.SourceReceiptId); }
    }
    TArray<FOGEquipmentFunctionGrant> Equipment;
    if (!FOGEquipmentGameplayService(Store,Host).ResolveFunctions(Physical,Tick,Equipment,Error)) return false;
    Equipment.Sort([](const auto& A,const auto& B)
    { const FString AK=A.BehaviorId.ToString()+A.Function.FunctionId.ToString()+A.ItemId.ToString();
      const FString BK=B.BehaviorId.ToString()+B.Function.FunctionId.ToString()+B.ItemId.ToString(); return AK<BK; });
    for (const auto& Function:Equipment)
    {
        Pending.Add(Equipped(Function));
        Out.Sources.Append(Function.DevelopmentSources);
        auto Record=MakeShared<FJsonObject>(); Record->SetStringField(TEXT("item_id"),Function.ItemId.ToString());
        Record->SetStringField(TEXT("behavior_id"),Function.BehaviorId.ToString());
        bool Found=false; FOGItemInstanceRecord Item; FOGEquipmentDevelopmentProjection Development;
        if (!Store.TryReadItemInstance(Function.ItemId,Found,Item,Error) || !Found ||
            !FOGEquipmentDevelopmentService::Read(Store,Item,Tick,Development,Error,Host)) return false;
        Record->SetStringField(TEXT("object_id"),Development.ObjectId.ToString());
        Record->SetStringField(TEXT("model_development_receipt_id"),Development.ReceiptId.IsValid()?Development.ReceiptId.ToString():TEXT(""));
        Out.Sources.Append(Development.Sources);
        if (Function.DevelopmentReceiptId.IsValid())
            Record->SetStringField(TEXT("development_receipt_id"),Function.DevelopmentReceiptId.ToString());
        if (!WriteSnapshot(Record,TEXT("function_base64"),FOGEquipmentFunction::StaticStruct(),&Function.Function,Error)) return false;
        EquipmentSources.Add(MakeShared<FJsonValueObject>(Record));
    }
    // Resolve real authored synthesis chains, independent of content load order.
    // A cycle or two incompatible replacements cannot silently pick a winner.
    Authority->SetArrayField(TEXT("learned_sources"),LearnedSources); Authority->SetArrayField(TEXT("equipment_sources"),EquipmentSources);
    Authority->SetArrayField(TEXT("personal_world_sources"),PersonalSources);
    Authority->SetArrayField(TEXT("synthesis_sources"),SynthesisSources);
    Out.AuthorityJson=Json(Authority);
    return Compose(Identity,MoveTemp(Pending),Out,Error);
}

bool FOGCharacterEffectiveKit::ReadRetained(IOGWorldStore& Store,const FOGCombatUnitState& Unit,int64 Tick,
    FOGOptionalPackageHost* Host,FOGCharacterEffectiveKitProjection& Out,FString& Error)
{
    if (Unit.EffectiveKitAuthorityJson.IsEmpty())
    {
        if (!Resolve(Store,Unit.UnitEntityId,Unit.IdentityId,Unit.SkillSet.CurrentForm,Tick,Host,Out,Error)) return false;
        return FOGNativeCombatMechanisms::MatchesKit(Out.Skills,Unit.SkillSet);
    }
    Out={}; TSharedPtr<FJsonObject> Proof; FString Schema,Identity,Version,Exact; int64 Observed=-1;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Unit.EffectiveKitAuthorityJson),Proof) || !Proof ||
        !Proof->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.effective_kit.v1") ||
        EntityField(Proof,TEXT("entity_id"))!=Unit.UnitEntityId || !Proof->TryGetStringField(TEXT("identity_id"),Identity) ||
        FOGContentId(Identity)!=Unit.IdentityId || !Proof->TryGetStringField(TEXT("version_id"),Version) || FOGContentId(Version)!=Unit.SkillSet.CurrentForm ||
        !Proof->TryGetStringField(TEXT("world_tick_exact"),Exact) || !LexTryParseString(Observed,*Exact) || Exact!=LexToString(Observed) || Observed<0 || Observed>Tick)
    { Error=TEXT("Retained effective kit has lost its exact admission identity or chronology."); return false; }
    if (!UOGCharacterGameplayDefinition::ResolveInstalledKit(Unit.IdentityId,Unit.SkillSet.CurrentForm,Out.Skills,Error)) return false;
    const TArray<TSharedPtr<FJsonValue>> *Skills=nullptr,*Equipment=nullptr;
    if (!Proof->TryGetArrayField(TEXT("learned_sources"),Skills) || !Proof->TryGetArrayField(TEXT("equipment_sources"),Equipment)) return false;
    TArray<FPending> Pending;
    const TArray<TSharedPtr<FJsonValue>>* Syntheses=nullptr;
    if (Proof->TryGetArrayField(TEXT("synthesis_sources"),Syntheses))
    {
        TSet<FOGContentId> Seen;
        for (const auto& Value:*Syntheses)
        {
            FString Id; const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
            if (!Row || !Row->TryGetStringField(TEXT("skill_id"),Id) || !FOGContentId(Id).IsValid() || Seen.Contains(FOGContentId(Id)))
            { Error=TEXT("Retained invention grants have missing or repeated skill identities."); return false; }
            FOGSynthesizedSkillProjection Projection;
            FOGEntitySkillRecord Skill;
            if (!ReadSnapshot(Row,TEXT("record_base64"),FOGEntitySkillRecord::StaticStruct(),&Skill,Error) ||
                Skill.OwnerEntityId!=Unit.UnitEntityId || Skill.SkillId!=FOGContentId(Id) ||
                !FOGCharacterSkillSynthesisService::ReadRecord(Store,Skill,Observed,Host,Projection,Error) || !Projection.bSelected ||
                Projection.ReceiptId!=EntityField(Row,TEXT("receipt_id")))
            { if (Error.IsEmpty()) Error=TEXT("Retained invention has lost its original learning or selected-grant receipt."); return false; }
            // Validate mechanical command routing. Localized display strings
            // are presentation and cannot invalidate a genuine admission.
            const TSharedPtr<FJsonObject>* Command=nullptr; FString A,B;
            const auto Expected=SynthesisProof(Projection);
            const TSharedPtr<FJsonObject>* ExpectedCommand=nullptr;
            if (!Row->TryGetObjectField(TEXT("command"),Command) || !Expected->TryGetObjectField(TEXT("command"),ExpectedCommand)) return false;
            for (const TCHAR* Field:{TEXT("role"),TEXT("motion")})
            {
                if (Projection.IsPassive() && FCString::Strcmp(Field,TEXT("motion"))==0) continue;
                if (!(*Command)->TryGetStringField(Field,A) || !(*ExpectedCommand)->TryGetStringField(Field,B) || A!=B)
                { Error=TEXT("Retained invention command metadata differs from its original grammar."); return false; }
            }
            if (Projection.IsPassive())
            {
                if ((*Command)->HasField(TEXT("motion")) || (*Command)->HasField(TEXT("targets")))
                { Error=TEXT("A retained invented passive cannot claim a directly selected action command."); return false; }
            }
            else
            {
                double Targets=-1;
                if (!(*Command)->TryGetNumberField(TEXT("targets"),Targets) || Targets!=static_cast<int32>(Projection.Ability.Targets)) return false;
            }
            Seen.Add(FOGContentId(Id)); Pending.Add(Invented(MoveTemp(Projection),Out));
        }
    }
    for (const auto& Value:*Skills)
    {
        FOGEntitySkillRecord Skill; FOGNativeLearnedSkillIntegration Integration;
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        if (!Row || !(Row->HasField(TEXT("record_base64"))?
            ReadSnapshot(Row,TEXT("record_base64"),FOGEntitySkillRecord::StaticStruct(),&Skill,Error):
            FJsonObjectConverter::JsonObjectToUStruct(Row.ToSharedRef(),FOGEntitySkillRecord::StaticStruct(),&Skill,0,0)) ||
            Skill.OwnerEntityId!=Unit.UnitEntityId || !FOGCharacterAdvancementService::ReadNativeSkillIntegration(Store,Skill,Observed,Integration,Error) || !Integration.bSelected)
        { if (Error.IsEmpty()) Error=TEXT("Retained learned integration lacks its original causal learning proof."); return false; }
        Pending.Add(Learned(Integration));
    }
    const TArray<TSharedPtr<FJsonValue>>* PersonalReceipts=nullptr;
    if (Proof->TryGetArrayField(TEXT("personal_world_sources"),PersonalReceipts))
        for (const auto& Value:*PersonalReceipts)
        {
            FString Text; FGuid Guid;
            if (!Value || !Value->TryGetString(Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid()) return false;
            TArray<FOGNativeLearnedSkillIntegration> Personal; TArray<FName> Capabilities;
            if (!FOGPersonalWorldSynthesisService::ReadReceiptIntegrations(Store,Unit.UnitEntityId,FOGEntityId(Guid),Observed,Personal,Capabilities,Error)) return false;
            for (const auto& Integration:Personal) if (Integration.bSelected) Pending.Add(Learned(Integration));
        }
    auto* Library=UOGDefinitionLibrary::Get();
    for (const auto& Value:*Equipment)
    {
        if (!Value || Value->Type!=EJson::Object) return false;
        auto Row=Value->AsObject(); FString Behavior; const TSharedPtr<FJsonObject>* FunctionJson=nullptr;
        FOGEquipmentFunctionGrant Function; Function.ItemId=EntityField(Row,TEXT("item_id"));
        if (!Row->TryGetStringField(TEXT("behavior_id"),Behavior)) return false;
        if (Row->HasField(TEXT("function_base64")))
        { if (!ReadSnapshot(Row,TEXT("function_base64"),FOGEquipmentFunction::StaticStruct(),&Function.Function,Error)) return false; }
        else if (!Row->TryGetObjectField(TEXT("function"),FunctionJson) ||
            !FJsonObjectConverter::JsonObjectToUStruct((*FunctionJson).ToSharedRef(),FOGEquipmentFunction::StaticStruct(),&Function.Function,0,0)) return false;
        Function.BehaviorId=FOGContentId(Behavior);
        const auto* Definition=Library?Cast<UOGEquipmentBehaviorDefinition>(Library->Resolve(TEXT("equipment_behavior"),Function.BehaviorId)):nullptr;
        bool Found=false; FOGItemInstanceRecord Item;
        if (!Definition || !Definition->ValidateDefinition(Error) || !Store.TryReadItemInstance(Function.ItemId,Found,Item,Error) ||
            !Found || Item.CreatedWorldTick>Observed ||
            !Definition->Functions.ContainsByPredicate([&](const auto& F)
                {return FOGEquipmentFunction::StaticStruct()->CompareScriptStruct(&F,&Function.Function,0);}))
        { if (Error.IsEmpty()) Error=TEXT("Retained equipment grant differs from its original item or executable definition."); return false; }
        const bool HasModelWitness=Row->HasField(TEXT("object_id")) || Row->HasField(TEXT("model_development_receipt_id"));
        FOGEntityId ModelReceipt; FString SavedModel,ModelReceiptText;
        if (HasModelWitness)
        {
            FGuid Guid;
            if (!Row->TryGetStringField(TEXT("object_id"),SavedModel) || !FOGContentId(SavedModel).IsValid() ||
                !Row->TryGetStringField(TEXT("model_development_receipt_id"),ModelReceiptText) ||
                (!ModelReceiptText.IsEmpty() && (!FGuid::Parse(ModelReceiptText,Guid) || !Guid.IsValid())))
            { Error=TEXT("The retained equipment model has a malformed exact development witness."); return false; }
            ModelReceipt=FOGEntityId(Guid);
        }
        FOGContentId AdmittedModel; TArray<FOGDefinitionReference> ModelSources;
        if (!FOGEquipmentDevelopmentService::ReadModelAtAdmission(Store,Item,Observed,Tick,HasModelWitness?&ModelReceipt:nullptr,
            AdmittedModel,ModelSources,Error,Host)) return false;
        if (AdmittedModel!=Definition->ObjectId || (HasModelWitness && FOGContentId(SavedModel)!=AdmittedModel))
        { Error=TEXT("The retained equipment function does not belong to the exact item model admitted at that time."); return false; }
        Out.Sources.Append(ModelSources);
        Function.DevelopmentReceiptId=EntityField(Row,TEXT("development_receipt_id"));
        if (Function.DevelopmentReceiptId.IsValid())
        {
            if (!FOGEquipmentDevelopmentService::ReadBehaviorAtReceipt(Store,Function.ItemId,Function.BehaviorId,
                Function.DevelopmentReceiptId,Observed,Function.DevelopmentSources,Error,Host)) return false;
            Out.Sources.Append(Function.DevelopmentSources);
        }
        else if (Definition->bRequiresDevelopmentGrant)
        { Error=TEXT("Retained evolved equipment function lacks its exact item development receipt."); return false; }
        Pending.Add(Equipped(Function));
    }
    if (!Compose(Unit.IdentityId,MoveTemp(Pending),Out,Error) || !FOGNativeCombatMechanisms::MatchesKit(Out.Skills,Unit.SkillSet))
    { if (Error.IsEmpty()) Error=TEXT("Retained effective kit differs from its exact admitted grants."); return false; }
    Out.AuthorityJson=Unit.EffectiveKitAuthorityJson; return true;
}

bool FOGCharacterEffectiveKit::Matches(IOGWorldStore& Store,const FOGCombatUnitState& Unit,int64 Tick,
    FOGOptionalPackageHost* Host,FString& Error)
{
    FOGCharacterEffectiveKitProjection Current;
    if (!Resolve(Store,Unit.UnitEntityId,Unit.IdentityId,Unit.SkillSet.CurrentForm,Tick,Host,Current,Error)) return false;
    if (!FOGNativeCombatMechanisms::MatchesKit(Unit.SkillSet,Current.Skills))
    { Error=TEXT("The encounter kit differs from its current installed, learned and physical equipment authority."); return false; }
    return true;
}

bool FOGCharacterEffectiveKit::CanExecute(IOGWorldStore& Store,const FOGCombatUnitState& Unit,const FOGContentId& Skill,
    int64 Tick,FOGOptionalPackageHost* Host,bool& Allowed,FString& Error)
{
    Allowed=false; FOGCharacterEffectiveKitProjection Current;
    if (!Resolve(Store,Unit.UnitEntityId,Unit.IdentityId,Unit.SkillSet.CurrentForm,Tick,Host,Current,Error)) return false;
    if (!Contains(Current.Skills,Skill)) return true;
    if (const auto* Items=Current.EquipmentSources.Find(Skill))
    {
        bool AtLeastOne=false;
        for (const auto& ItemId:*Items)
        {
            bool Found=false,Available=false; FOGItemInstanceRecord Item; FString Reason;
            if (!Store.TryReadItemInstance(ItemId,Found,Item,Error) || !Found ||
                !FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,Reason,Error)) return false;
            AtLeastOne|=Available;
        }
        if (!AtLeastOne) return true;
    }
    Allowed=true; return true;
}
