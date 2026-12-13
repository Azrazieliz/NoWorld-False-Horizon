#include "Intelligence/OGIntelligenceLearnedTechniqueContext.h"
#include "Progression/OGCharacterAdvancementService.h"
#include "Progression/OGCharacterSkillSynthesisService.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatPassive.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGStrategicRuleExecution.h"
#include "Dom/JsonObject.h"
#include "JsonObjectConverter.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UnrealType.h"
#include "Misc/Base64.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
FString Json(const FObject& Value)
{ FString Text; FJsonSerializer::Serialize(Value.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
template<class T> bool NativeObject(const T& Value,FObject& Out)
{
    Out=MakeShared<FJsonObject>();
    const auto Exact=FJsonObjectConverter::CustomExportCallback::CreateLambda([](FProperty* Property,const void* Address)->TSharedPtr<FJsonValue>
    {
        if (const auto* Integer=CastField<FInt64Property>(Property))
            return MakeShared<FJsonValueString>(LexToString(Integer->GetPropertyValue(Address)));
        if (const auto* Integer=CastField<FUInt64Property>(Property))
            return MakeShared<FJsonValueString>(LexToString(Integer->GetPropertyValue(Address)));
        if (const auto* Struct=CastField<FStructProperty>(Property))
        {
            if (Struct->Struct==FOGLargeNumber::StaticStruct())
                return MakeShared<FJsonValueString>(static_cast<const FOGLargeNumber*>(Address)->ToExactString());
            if (Struct->Struct==FOGContentId::StaticStruct())
                return MakeShared<FJsonValueString>(static_cast<const FOGContentId*>(Address)->ToString());
            if (Struct->Struct==FOGEntityId::StaticStruct())
                return MakeShared<FJsonValueString>(static_cast<const FOGEntityId*>(Address)->ToString());
        }
        return nullptr;
    });
    return FJsonObjectConverter::UStructToJsonObject(T::StaticStruct(),&Value,Out.ToSharedRef(),0,0,&Exact);
}
template<class T> bool ProjectSnapshot(const FObject& Snapshot,int32 MaximumBytes,FObject& Out,FString& Error)
{
    FString Schema,Type,Encoded;
    if (!Snapshot || !Snapshot->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.exact_native_snapshot.v1") ||
        !Snapshot->TryGetStringField(TEXT("type"),Type) || Type!=T::StaticStruct()->GetName() ||
        !Snapshot->TryGetStringField(TEXT("bytes"),Encoded) || MaximumBytes<=0 ||
        Encoded.Len()>static_cast<int64>(MaximumBytes)*4/3+4)
    { Error=TEXT("The actual construction has no matching bounded typed native result."); return false; }
    TArray<uint8> Bytes;
    if (!FBase64::Decode(Encoded,Bytes) || Bytes.Num()>MaximumBytes)
    { Error=TEXT("The construction's exact native result exceeds its projection grant."); return false; }
    T Value; FMemoryReader Reader(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Reader,false);
    T::StaticStruct()->SerializeItem(Archive,&Value,nullptr);
    if (Archive.IsError() || Reader.Tell()!=Reader.TotalSize() || !NativeObject(Value,Out))
    { Error=TEXT("The real compiler result cannot be inspected as its exact native type."); return false; }
    return true;
}
}

bool FOGIntelligenceLearnedTechniqueContext::ProjectConstruction(const FObject& Compilation,int32 MaximumNativeBytes,
    FObject& Out,FString& Error)
{
    Out.Reset();
    if (!Compilation || MaximumNativeBytes<=0 || Compilation->HasField(TEXT("ability"))==Compilation->HasField(TEXT("passive")))
    { Error=TEXT("A construction inspection requires exactly one supported native output kind."); return false; }
    auto Result=MakeShared<FJsonObject>(); Result->SetStringField(TEXT("schema"),TEXT("noworld.native-construction-projection.v1"));
    Result->SetBoolField(TEXT("acquisition_granted"),false); Result->SetBoolField(TEXT("future_prediction"),false);
    const bool Passive=Compilation->HasField(TEXT("passive")); const FObject* Snapshot=nullptr; FObject Native;
    if (!Compilation->TryGetObjectField(Passive?TEXT("passive"):TEXT("ability"),Snapshot))
    { Error=TEXT("The compiler output must contain an exact typed native snapshot."); return false; }
    if (!(Passive?ProjectSnapshot<FOGNativePassiveSpecification>(*Snapshot,MaximumNativeBytes,Native,Error):
        ProjectSnapshot<FOGNativeAbilityDefinition>(*Snapshot,MaximumNativeBytes,Native,Error))) return false;
    Result->SetStringField(TEXT("native_kind"),Passive?TEXT("passive"):TEXT("ability")); Result->SetObjectField(TEXT("native"),Native);
    const TArray<TSharedPtr<FJsonValue>>* Reactions=nullptr;
    if (Compilation->HasField(TEXT("reaction_abilities")))
    {
        if (!Compilation->TryGetArrayField(TEXT("reaction_abilities"),Reactions))
        { Error=TEXT("Compiled reactions must be an array of typed native snapshots."); return false; }
        TArray<TSharedPtr<FJsonValue>> Values;
        for (const auto& Value:*Reactions)
        {
            FObject Reaction;
            if (!Value || Value->Type!=EJson::Object)
            { Error=TEXT("A compiled reaction is missing its typed native snapshot."); return false; }
            if (!ProjectSnapshot<FOGNativeAbilityDefinition>(Value->AsObject(),MaximumNativeBytes,Reaction,Error)) return false;
            Values.Add(MakeShared<FJsonValueObject>(Reaction));
            Result->SetArrayField(TEXT("reaction_abilities"),Values);
            FTCHARToUTF8 Bytes(*Json(Result));
            if (Bytes.Length()>MaximumNativeBytes) { Error=TEXT("The exact reaction construction exceeds its evidence grant."); return false; }
        }
    }
    if (Compilation->HasField(TEXT("world_ability")))
    {
        if (!Compilation->TryGetObjectField(TEXT("world_ability"),Snapshot))
        { Error=TEXT("The compiled World ability is missing its typed native snapshot."); return false; }
        FObject World;
        if (!ProjectSnapshot<FOGWorldAbilitySpecification>(*Snapshot,MaximumNativeBytes,World,Error)) return false;
        Result->SetObjectField(TEXT("world_ability"),World);
    }
    FTCHARToUTF8 Bytes(*Json(Result));
    if (Bytes.Length()>MaximumNativeBytes) { Error=TEXT("The exact native construction exceeds its evidence grant."); return false; }
    Out=MoveTemp(Result); return true;
}

bool FOGIntelligenceLearnedTechniqueContext::Project(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGEntityId& Perspective,int64 Tick,int32 MaximumExamined,int32 MaximumEvidenceBytes,FObject& Out,FString& Error)
{
    Out=MakeShared<FJsonObject>();
    if (!Perspective.IsValid() || Tick<0 || MaximumExamined<=0 || MaximumEvidenceBytes<=0)
    { Error=TEXT("Own-technique projection requires an actual perspective and explicit work/evidence grants."); return false; }
    bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Perspective,Found,Kind,State,Revision,Error)) return false;
    if (!Found || (Kind!=TEXT("ruler") && Kind!=TEXT("protagonist") && Kind!=TEXT("npc") && Kind!=TEXT("character_manifestation")))
    { Error=TEXT("Only a current independently existing character can inspect its own learned techniques."); return false; }
    if (Kind==TEXT("character_manifestation"))
    {
        FOGCharacterManifestationRecord Copy;
        if (!Store.TryReadCharacterManifestation(Perspective,Found,Copy,Error) || !Found ||
            !Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick>Tick ||
            !FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error))
        { if (Error.IsEmpty()) Error=TEXT("Learned technique context requires this independent copy's actual current existence."); return false; }
    }
    TArray<FOGEntitySkillRecord> Skills;
    if (!Store.ListEntitySkills(Perspective,Skills,Error)) return false;
    Skills.Sort([](const auto& A,const auto& B){return A.SkillId.ToString()<B.SkillId.ToString();});
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Library) { Error=TEXT("Learned technique context needs its actual installed native sources."); return false; }
    Out->SetStringField(TEXT("schema"),TEXT("noworld.own-learned-techniques.v1"));
    Out->SetStringField(TEXT("owner_id"),Perspective.ToString());
    Out->SetBoolField(TEXT("acquisition_granted"),false); Out->SetBoolField(TEXT("complete"),true);
    TArray<TSharedPtr<FJsonValue>> Entries; bool Complete=true; int32 Examined=0;
    for (const auto& Skill:Skills)
    {
        if (Examined>=MaximumExamined)
        { Complete=false; Out->SetStringField(TEXT("first_unexamined_skill"),Skill.SkillId.ToString()); break; }
        ++Examined;
        if (Skill.OwnerEntityId!=Perspective || Skill.LearnedWorldTick>Tick) continue;
        const bool Synthesized=FOGCharacterSkillSynthesisService::IsSynthesisRecord(Skill);
        auto Row=MakeShared<FJsonObject>(); FObject Native; FName Role; FOGEntityId Receipt;
        bool Selected=false,Selectable=false;
        if (Synthesized)
        {
            FOGSynthesizedSkillProjection Learned;
            if (!FOGCharacterSkillSynthesisService::ReadRecord(Store,Skill,Tick,Host,Learned,Error)) return false;
            if (!Learned.GetSkillId().IsValid()) continue;
            Role=Learned.Role; Receipt=Learned.ReceiptId; Selected=Learned.bSelected; Selectable=Learned.bOwnerSelectable;
            if (!(Learned.IsPassive()?NativeObject(Learned.Passive,Native):NativeObject(Learned.Ability,Native)))
            { Error=TEXT("An earned construction's exact native mechanics cannot be projected."); return false; }
            Row->SetStringField(TEXT("grammar_id"),Learned.Grammar.Id.ToString());
            Row->SetStringField(TEXT("display_name"),Learned.DisplayName.ToString()); Row->SetStringField(TEXT("description"),Learned.Description.ToString());
            TArray<TSharedPtr<FJsonValue>> Reactions;
            for (const auto& Ability:Learned.ReactionAbilities)
            {
                FObject Reaction; if (!NativeObject(Ability,Reaction)) return false;
                Reactions.Add(MakeShared<FJsonValueObject>(Reaction));
            }
            Row->SetArrayField(TEXT("reaction_abilities"),Reactions);
            if (Learned.bHasWorldAbility)
            { FObject World; if (!NativeObject(Learned.WorldAbility,World)) return false; Row->SetObjectField(TEXT("world_ability"),World); }
        }
        else
        {
            FOGNativeLearnedSkillIntegration Learned;
            if (!FOGCharacterAdvancementService::ReadNativeSkillIntegration(Store,Skill,Tick,Learned,Error)) return false;
            if (!Learned.Definition.Id.IsValid()) continue;
            Role=Learned.Role; Receipt=Learned.SourceReceiptId; Selected=Learned.bSelected; Selectable=Learned.bOwnerSelectable;
            auto* Source=Cast<UOGCharacterAdvancementDefinition>(
                Library->Resolve(UOGCharacterAdvancementDefinition::SystemId(),Learned.SourceDefinitionId));
            FObject Provenance; TUniquePtr<FOGDefinitionConsumerLease> RetainedSource;
            if (!Source || !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Source,Host,Provenance,Error,&RetainedSource))
            { if (Error.IsEmpty()) Error=TEXT("The technique does not retain its actual installed development source."); return false; }
            auto* Definition=Library->Resolve(Learned.Definition.System,Learned.Definition.Id);
            if (Role==TEXT("passive"))
            {
                const auto* Passive=Cast<UOGNativeCombatPassive>(Definition);
                const FOGDefinitionResolver Resolve=[&](FName System,const FOGContentId& Id)->UDataAsset*
                {return Library->Resolve(System,Id);};
                if (!Passive || Learned.Definition.System!=TEXT("passive") || !Passive->ValidateDefinition(Error) ||
                    !Passive->ValidateResolvedReferences(Resolve,Error) || !NativeObject(Passive->Specification,Native)) return false;
            }
            else
            {
                const auto* Ability=Cast<UOGNativeCombatAbility>(Definition);
                if (!Ability || Learned.Definition.System!=TEXT("ability") || !Ability->ValidateInstalled(Error) ||
                    !NativeObject(Ability->Definition,Native)) return false;
            }
            Row->SetStringField(TEXT("source_definition_id"),Learned.SourceDefinitionId.ToString());
            Row->SetStringField(TEXT("definition_system"),Learned.Definition.System.ToString());
            Row->SetStringField(TEXT("definition_id"),Learned.Definition.Id.ToString());
            Row->SetObjectField(TEXT("source_provenance"),Provenance);
        }
        Row->SetStringField(TEXT("skill_id"),Skill.SkillId.ToString()); Row->SetStringField(TEXT("owner_id"),Perspective.ToString());
        Row->SetStringField(TEXT("learned_state"),Skill.CurrentState.ToString()); Row->SetStringField(TEXT("role"),Role.ToString());
        Row->SetStringField(TEXT("learning_receipt_id"),Receipt.ToString()); Row->SetStringField(TEXT("learned_world_tick_exact"),LexToString(Skill.LearnedWorldTick));
        Row->SetBoolField(TEXT("synthesized"),Synthesized); Row->SetBoolField(TEXT("selected"),Selected);
        Row->SetBoolField(TEXT("owner_selectable"),Selectable); Row->SetObjectField(TEXT("native"),Native);
        Entries.Add(MakeShared<FJsonValueObject>(Row)); Out->SetArrayField(TEXT("entries"),Entries);
        FTCHARToUTF8 Bytes(*Json(Out));
        if (Bytes.Length()>MaximumEvidenceBytes)
        {
            Entries.Pop(); Complete=false; Out->SetArrayField(TEXT("entries"),Entries);
            Out->SetStringField(TEXT("first_unexamined_skill"),Skill.SkillId.ToString()); break;
        }
    }
    Out->SetArrayField(TEXT("entries"),Entries); Out->SetBoolField(TEXT("complete"),Complete);
    Out->SetNumberField(TEXT("examined"),Examined);
    FTCHARToUTF8 Bytes(*Json(Out));
    if (Bytes.Length()>MaximumEvidenceBytes)
    { Error=TEXT("The own-technique evidence grant cannot contain its bounded result envelope."); Out.Reset(); return false; }
    return true;
}
