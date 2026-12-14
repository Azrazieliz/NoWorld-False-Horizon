#include "Content/OGDefinitionLibrary.h"
#include "Runtime/OGOptionalPackageHost.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/AssetData.h"
#include "Characters/OGCharacterAppearanceDefinition.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatField.h"
#include "Effects/OGNativeCombatEffect.h"
#include "Interaction/OGInteractionDefinition.h"
#include "Animation/OGSharedMotionLibrary.h"
#include "Animation/OGSharedReferenceMotion.h"
#include "Runtime/OGAdaptiveScoreComponent.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "World/OGOwnedEquipmentService.h"
#include "Narrative/OGNarrativeService.h"
#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
FString Key(FName System,const FOGContentId& Id) { return System.ToString().ToLower()+TEXT("|")+Id.ToString(); }
bool Fail(FString& Error,const FString& Text) { Error=Text; return false; }
void Space(const FString& S,int32& I) { while (I<S.Len() && FChar::IsWhitespace(S[I])) ++I; }
bool SkipValue(const FString& S,int32& I)
{
    Space(S,I); if (I>=S.Len()) return false;
    bool String=false,Escape=false; int32 Depth=0;
    for (;I<S.Len();++I)
    {
        const TCHAR C=S[I];
        if (String) { if (Escape) Escape=false; else if (C=='\\') Escape=true; else if (C=='"') String=false; continue; }
        if (C=='"') { String=true; continue; }
        if (C=='[' || C=='{') { ++Depth; continue; }
        if (C==']' || C=='}') { if (!Depth) return true; if (--Depth==0) { ++I; return true; } continue; }
        if (C==',' && !Depth) return true;
    }
    return !String && Depth==0;
}
bool RawArrays(const FString& Json,const TArray<FString>& Fields,const TArray<FString>& MetadataFields,
    FString& Schema,TMap<FString,FString>& Arrays,TMap<FString,FString>& Metadata,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error)) return false;
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root ||
        !Root->TryGetStringField(TEXT("schema"),Schema)) return Fail(Error,TEXT("Definition catalog requires a schema."));
    for (const auto& Pair:Root->Values)
    {
        const FString FieldName(*Pair.Key);
        if (FieldName!=TEXT("schema") && !Fields.Contains(FieldName) && !MetadataFields.Contains(FieldName))
            return Fail(Error,FString(TEXT("Unknown catalog root field: "))+FieldName);
    }
    int32 I=0; Space(Json,I); if (I>=Json.Len() || Json[I++]!='{') return false;
    while (I<Json.Len())
    {
        Space(Json,I); if (I<Json.Len() && Json[I]=='}') break;
        if (I>=Json.Len() || Json[I]!='"') return false;
        const int32 Start=++I; while (I<Json.Len() && Json[I]!='"') { if (Json[I]=='\\') return Fail(Error,TEXT("Catalog root keys must use their literal schema names.")); ++I; }
        const FString Name=Json.Mid(Start,I-Start); ++I; Space(Json,I);
        if (I>=Json.Len() || Json[I++]!=':') return false;
        Space(Json,I); const int32 Begin=I; if (!SkipValue(Json,I)) return false;
        if (Fields.Contains(Name))
        {
            if (Json[Begin]!='[' || I<=Begin+1 || Json[I-1]!=']') return Fail(Error,TEXT("Catalog field must be an array: ")+Name);
            Arrays.Add(Name,Json.Mid(Begin+1,I-Begin-2).TrimStartAndEnd());
        }
        else if (MetadataFields.Contains(Name)) Metadata.Add(Name,Json.Mid(Begin,I-Begin).TrimStartAndEnd());
        Space(Json,I); if (I<Json.Len() && Json[I]==',') ++I; else break;
    }
    for (const auto& Field:Fields) if (!Arrays.Contains(Field)) return Fail(Error,TEXT("Missing catalog array: ")+Field);
    return true;
}
void CollectAssetReferences(UDataAsset* Asset,TArray<FOGDefinitionReference>& Out)
{
    if (const auto* D=Cast<UOGReusableDefinition>(Asset)) D->CollectRequiredDefinitions(Out);
    if (const auto* Ability=Cast<UOGNativeCombatAbility>(Asset))
    {
        TArray<FOGContentId> Ids; Ability->Definition.CollectMechanicalEffectReferences(Ids);
        for (const auto& Id:Ids)
        { FOGDefinitionReference Ref; Ref.System=TEXT("effect"); Ref.Id=Id; Out.Add(Ref); }
        TArray<FOGContentId> Fields; Ability->Definition.CollectFieldReferences(Fields);
        for (const auto& Id:Fields)
        { FOGDefinitionReference Ref; Ref.System=TEXT("combat_field"); Ref.Id=Id; Out.Add(Ref); }
    }
}
TSet<FString> ObservedFieldReferences(const FOGDefinitionAssetEntry& Entry,UDataAsset* Asset)
{
    // These native clauses only observe an already materialized field. They
    // still require versioned definitions and verified package residency, but
    // do not recursively construct the observed field or its rule sources.
    TArray<FOGContentId> Ids;
    if (const auto* Field=Cast<UOGNativeCombatFieldDefinition>(Asset))
        Field->Specification.CollectFieldReferences(Ids);
    if (const auto* Effect=Cast<UOGNativeCombatEffect>(Asset))
        for (const auto& Rule:Effect->Specification.Rules)
        { Rule.Condition.CollectFieldReferences(Ids); Rule.RedirectRecipientCondition.CollectFieldReferences(Ids); }
    TSet<FString> Out;
    for (const auto& Id:Ids) Out.Add(Key(TEXT("combat_field"),Id));
    // An explicitly authored structural dependency remains structural even
    // when another clause also observes that same definition.
    for (const auto& Ref:Entry.Dependencies) Out.Remove(Key(Ref.System,Ref.Id));
    if (const auto* Reusable=Cast<UOGReusableDefinition>(Asset))
        for (const auto& Ref:Reusable->Dependencies) Out.Remove(Key(Ref.System,Ref.Id));
    return Out;
}
bool ValidateAsset(const FOGDefinitionAssetEntry& E,UDataAsset* A,FString& Error)
{
    if (!A || A->HasAnyFlags(RF_Transient|RF_ClassDefaultObject) || !A->GetPathName().StartsWith(TEXT("/Game/")) ||
        A->GetPathName()!=E.Asset.ToSoftObjectPath().ToString()) return Fail(Error,TEXT("Definition asset is missing, redirected or not installed."));
    if (const auto* Catalog=Cast<UOGGate12CharacterVisualCatalog>(A))
        return (E.System==TEXT("character_visual") && Catalog->Entries.Num()==1 &&
            Catalog->Entries[0].IdentityId.IsValid() && Catalog->Entries[0].VersionId==E.Id) ||
            Fail(Error,TEXT("Character visual bundle must declare a single exact Identity/Version entry."));
    if (const auto* D=Cast<UOGCharacterAppearanceDefinition>(A))
        return (E.System==TEXT("appearance") && E.Id==D->VersionId && D->ValidateContract(Error)) || Fail(Error,Error.IsEmpty()?TEXT("Appearance definition key mismatch."):Error);
    if (const auto* D=Cast<UOGNativeCombatAbility>(A))
        return (E.System==TEXT("ability") && E.Id==D->Definition.SkillId && D->ValidateInstalled(Error)) || Fail(Error,Error.IsEmpty()?TEXT("Ability definition key mismatch."):Error);
    if (const auto* D=Cast<UOGInteractionDefinition>(A))
    { FOGInteractionActionGraph Graph; return (E.System==TEXT("interaction") && E.Id==D->GraphId && D->BuildGraph(Graph,Error)) || Fail(Error,Error.IsEmpty()?TEXT("Interaction definition key mismatch."):Error); }
    if (const auto* D=Cast<UOGNativeTurnPolicy>(A))
        return (E.System==TEXT("agent") && D->Validate(Error)) || Fail(Error,Error.IsEmpty()?TEXT("Turn policy definition key mismatch."):Error);
    if (const auto* D=Cast<UOGAdaptiveScoreDefinition>(A))
        return (E.System==TEXT("score") && D->Validate(Error)) || Fail(Error,Error.IsEmpty()?TEXT("Score definition key mismatch."):Error);
    if (const auto* Motion=Cast<UOGSharedMotionLibrary>(A))
        return (E.System==TEXT("motion") && Motion->ValidateLibrary(Error)) || Fail(Error,Error.IsEmpty()?TEXT("Motion definition key mismatch."):Error);
    if (const auto* D=Cast<UOGReusableDefinition>(A))
        return (D->System==E.System && D->DefinitionId==E.Id && D->ValidateDefinition(Error)) || Fail(Error,Error.IsEmpty()?TEXT("Reusable definition key mismatch."):Error);
    return Fail(Error,TEXT("Definition type must implement the reusable definition contract."));
}
}
bool UOGReusableDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    Error.Reset();
    if (System.IsNone() || !DefinitionId.IsValid()) return Fail(Error,TEXT("Definition requires a system and stable ID."));
    for (const auto& Ref:Dependencies)
        if (Ref.System.IsNone() || !Ref.Id.IsValid() || Ref.MinimumVersion<1) return Fail(Error,TEXT("Invalid definition dependency."));
    return true;
}
UOGDefinitionLibrary* UOGDefinitionLibrary::Get()
{ return GEngine?GEngine->GetEngineSubsystem<UOGDefinitionLibrary>():nullptr; }
void UOGDefinitionLibrary::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection); FString Error;
    RegisterCatalogSystem(TEXT("development"),TEXT("NoWorld/Progression/DevelopmentCatalog.json"),
        TEXT("{\"schema\":\"noworld.character_development.v1\",\"offers\":[]}"),{TEXT("offers")},
        [](const FString& J,FString& E){TArray<FOGCharacterDevelopmentDefinition> D;return FOGCharacterDevelopmentCatalog::Parse(J,D,E);},Error);
    RegisterCatalogSystem(TEXT("equipment"),TEXT("NoWorld/Equipment/EquipmentCatalog.json"),
        TEXT("{\"schema\":\"noworld.equipment.v1\",\"slots\":[],\"items\":[],\"rules\":[]}"),{TEXT("slots"),TEXT("items"),TEXT("rules")},
        [](const FString& J,FString& E){FOGEquipmentCatalog D;return FOGEquipmentCatalog::Parse(J,D,E);},Error);
    RegisterCatalogSystem(TEXT("narrative"),TEXT("NoWorld/Narrative/NarrativeCatalog.json"),
        TEXT("{\"schema\":\"noworld.narrative.v1\",\"quests\":[],\"dialogues\":[]}"),{TEXT("quests"),TEXT("dialogues")},
        [](const FString& J,FString& E){FOGNarrativeCatalog D;return FOGNarrativeCatalog::Parse(J,D,E);},Error);
    // Reuse the actual original calibration contract; no invented Skeleton fallback.
    FString SourceText; TSharedPtr<FJsonObject> SourceRoot;
    const FString SourcePath=TEXT("NoWorld/Animation/SharedSource/SharedReferenceLibrary.json");
    if (FFileHelper::LoadFileToString(SourceText,*(FPaths::ProjectContentDir()/SourcePath)) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(SourceText),SourceRoot) && SourceRoot)
    {
        FString Schema,Basis,Skeleton;
        if (SourceRoot->TryGetStringField(TEXT("schema"),Schema) &&
            SourceRoot->TryGetStringField(TEXT("calibration_basis"),Basis) &&
            SourceRoot->TryGetStringField(TEXT("calibration_skeleton"),Skeleton))
        {
            auto Empty=MakeShared<FJsonObject>(); Empty->SetStringField(TEXT("schema"),Schema);
            Empty->SetStringField(TEXT("calibration_basis"),Basis); Empty->SetStringField(TEXT("calibration_skeleton"),Skeleton);
            Empty->SetArrayField(TEXT("clips"),{}); Empty->SetArrayField(TEXT("routes"),{});
            FString EmptyJson; FJsonSerializer::Serialize(Empty,TJsonWriterFactory<>::Create(&EmptyJson));
            if (!RegisterCatalogSystem(TEXT("source_motion"),SourcePath,EmptyJson,{TEXT("clips"),TEXT("routes")},
                [](const FString& Json,FString& Failure){return FOGSharedReferenceLibrary::ValidateManifestJson(Json,Failure,true);},
                Error,{TEXT("calibration_basis"),TEXT("calibration_skeleton"),TEXT("coverage")}))
                UE_LOG(LogTemp,Error,TEXT("Original shared source catalog admission failed: %s"),*Error);
        }
    }

}
void UOGDefinitionLibrary::Deinitialize()
{
    OnDefinitionsChanged.Clear(); Entries.Reset(); CatalogFragments.Reset(); RetainedAssets.Reset(); ActiveBundles.Reset();
    CatalogAdapters.Reset(); Installed.Reset(); Super::Deinitialize();
}
bool UOGDefinitionLibrary::ValidateUnambiguousJson(const FString& Json,FString& Error)
{
    struct FFrame { bool Object=false; TSet<FString> Keys; };
    TArray<FFrame> Stack; auto Reader=TJsonReaderFactory<>::Create(Json); EJsonNotation Token;
    while (Reader->ReadNext(Token))
    {
        if (Token==EJsonNotation::Error) return Fail(Error,Reader->GetErrorMessage());
        if (Token==EJsonNotation::ObjectEnd || Token==EJsonNotation::ArrayEnd)
        { if (Stack.IsEmpty()) return Fail(Error,TEXT("Invalid definition JSON nesting.")); Stack.Pop(); continue; }
        if (!Stack.IsEmpty() && Stack.Last().Object)
        {
            const FString Name=Reader->GetIdentifier();
            if (Stack.Last().Keys.Contains(Name)) return Fail(Error,TEXT("Duplicate definition JSON key: ")+Name);
            Stack.Last().Keys.Add(Name);
        }
        if (Token==EJsonNotation::ObjectStart || Token==EJsonNotation::ArrayStart)
        { FFrame F; F.Object=Token==EJsonNotation::ObjectStart; Stack.Add(MoveTemp(F)); }
    }
    return Stack.IsEmpty() && Reader->GetErrorMessage().IsEmpty();
}

bool UOGDefinitionLibrary::RegisterCatalogSystem(FName System,const FString& Path,const FString& Empty,
    const TArray<FString>& Arrays,FOGDefinitionCatalogValidator Validator,FString& Error,const TArray<FString>& Metadata)
{
    if (System.IsNone() || Path.Contains(TEXT("..")) || Path.Contains(TEXT(":")) || FPaths::IsRelative(Path)==false ||
        Arrays.IsEmpty() || !Validator || CatalogAdapters.Contains(System)) return Fail(Error,TEXT("Invalid or duplicate catalog adapter."));
    TSet<FString> SeenFields;
    TArray<FString> Fields=Arrays; Fields.Append(Metadata);
    for (const auto& Field:Fields)
    {
        if (Field.IsEmpty() || Field==TEXT("schema") || SeenFields.Contains(Field))
            return Fail(Error,TEXT("Catalog array fields must be distinct literal schema names."));
        for (TCHAR C:Field) if (!FChar::IsAlnum(C) && C!='_')
            return Fail(Error,TEXT("Catalog array fields require literal alphanumeric/underscore names."));
        SeenFields.Add(Field);
    }
    if (!Validator(Empty,Error)) return false;
    FCatalogAdapter A; A.BasePath=Path; A.EmptyJson=Empty; A.Arrays=Arrays; A.Metadata=Metadata; A.Validate=MoveTemp(Validator);
    CatalogAdapters.Add(System,MoveTemp(A)); return true;
}
bool UOGDefinitionLibrary::MergeCatalogDocuments(const FString& Base,const TArray<FString>& Fragments,
    const TArray<FString>& Fields,FString& Out,FString& Error,const TArray<FString>& MetadataFields)
{
    Out.Reset(); Error.Reset(); TMap<FString,FString> Combined,Metadata; FString Schema;
    if (!RawArrays(Base,Fields,MetadataFields,Schema,Combined,Metadata,Error)) return false;
    for (const auto& Fragment:Fragments)
    {
        TMap<FString,FString> More,OtherMetadata; FString Other;
        if (!RawArrays(Fragment,Fields,MetadataFields,Other,More,OtherMetadata,Error)) return false;
        for (const auto& Pair:OtherMetadata)
            if (!Metadata.Contains(Pair.Key) || Metadata[Pair.Key]!=Pair.Value)
                return Fail(Error,TEXT("A source catalog fragment cannot replace its calibration/provenance metadata."));
        if (Other!=Schema) return Fail(Error,TEXT("Catalog schema mismatch."));
        for (const auto& Field:Fields) if (!More[Field].IsEmpty())
        { if (!Combined[Field].IsEmpty()) Combined[Field]+=TEXT(","); Combined[Field]+=More[Field]; }
    }
    // Array payloads stay verbatim: int64 amounts and large-number text never round-trip through doubles.
    FString Prefix; const auto Writer=TJsonWriterFactory<>::Create(&Prefix);
    Writer->WriteObjectStart(); Writer->WriteValue(TEXT("schema"),Schema); Writer->WriteObjectEnd(); Writer->Close();
    Prefix.TrimEndInline(); Prefix.RemoveAt(Prefix.Len()-1);
    Out=MoveTemp(Prefix);
    for (const auto& Field:MetadataFields) if (const auto* Raw=Metadata.Find(Field)) Out+=TEXT(",\"")+Field+TEXT("\":")+*Raw;
    for (const auto& Field:Fields) Out+=TEXT(",\"")+Field+TEXT("\":[")+Combined[Field]+TEXT("]");
    Out+=TEXT("}"); return true;
}
bool UOGDefinitionLibrary::BuildCandidate(const TArray<FInstalledBundle>& Bundles,
    TMap<FString,FResolvedEntry>& OutEntries,TMap<FName,TArray<FString>>& OutCatalogs,TArray<UDataAsset*>& OutAssets,FString& Error) const
{
    OutEntries.Reset(); OutCatalogs.Reset(); OutAssets.Reset(); Error.Reset();
    TMap<FOGContentId,const FInstalledBundle*> ById;
    for (const auto& Snapshot:Bundles)
    {
        const auto* B=&Snapshot;
        if (!B->BundleId.IsValid() || B->Version<1 || ById.Contains(B->BundleId))
            return Fail(Error,TEXT("Invalid, duplicate or noninstalled definition bundle."));
        ById.Add(B->BundleId,B);
    }
    TSet<FOGContentId> Done,Visiting;
    TFunction<bool(const FInstalledBundle*)> Visit=[&](const FInstalledBundle* B)
    {
        if (Done.Contains(B->BundleId)) return true;
        if (Visiting.Contains(B->BundleId)) return Fail(Error,TEXT("Definition bundle dependency cycle."));
        Visiting.Add(B->BundleId); TSet<FOGContentId> Seen;
        for (const auto& D:B->Dependencies)
        {
            const FInstalledBundle* const* Found=ById.Find(D.BundleId);
            if (!D.BundleId.IsValid() || D.MinimumVersion<1 || Seen.Contains(D.BundleId) ||
                !Found || (*Found)->Version<D.MinimumVersion) return Fail(Error,TEXT("Missing, duplicate or outdated bundle dependency."));
            Seen.Add(D.BundleId); if (!Visit(*Found)) return false;
        }
        Visiting.Remove(B->BundleId); Done.Add(B->BundleId); return true;
    };
    for (const auto& B:Bundles) if (!Visit(&B)) return false;
    const auto CanReference=[](const FInstalledBundle& From,const FInstalledBundle& To)
    {
        return !To.PackageOwner.IsValid() || From.PackageOwner==To.PackageOwner ||
            (From.PackageOwner.IsValid() && From.AllowedPackageOwners.Contains(To.PackageOwner));
    };
    for (const auto& B:Bundles)
        for (const auto& D:B.Dependencies)
            if (!CanReference(B,*ById.FindChecked(D.BundleId)))
                return Fail(Error,TEXT("Bundle dependency has no verified package dependency lease."));
    TMap<FString,const FInstalledBundle*> DefinitionOwners;
    for (const auto& B:Bundles)
    {
        for (const auto& E:B.Assets)
        {
            const FString K=Key(E.System,E.Id);
            if (E.System.IsNone() || !E.Id.IsValid() || E.Version<1 || OutEntries.Contains(K))
                return Fail(Error,TEXT("Duplicate or invalid shared definition: ")+K);
            auto* A=E.Asset.LoadSynchronous();
            if (!ValidateAsset(E,A,Error)) return false;
            FResolvedEntry R; R.Entry=E; R.Asset=A; R.PackageOwner=B.PackageOwner;
            R.BundleId=B.BundleId; R.BundleVersion=B.Version;
            R.References=E.Dependencies; CollectAssetReferences(A,R.References);
            TArray<FString> RefDescriptors;
            auto AddField=[](FString& Out,const FString& Value){Out+=LexToString(Value.Len())+TEXT(":")+Value;};
            for (const auto& Ref:R.References)
            {
                FString Encoded;
                AddField(Encoded,Key(Ref.System,Ref.Id)); AddField(Encoded,LexToString(Ref.MinimumVersion));
                RefDescriptors.AddUnique(Encoded);
            }
            RefDescriptors.Sort();
            AddField(R.SourceDescriptor,TEXT("noworld.definition_source.v1"));
            AddField(R.SourceDescriptor,K); AddField(R.SourceDescriptor,LexToString(E.Version));
            AddField(R.SourceDescriptor,R.BundleId.ToString()); AddField(R.SourceDescriptor,LexToString(R.BundleVersion));
            AddField(R.SourceDescriptor,R.PackageOwner.ToString()); AddField(R.SourceDescriptor,FSoftObjectPath(A).ToString());
            if (const auto* Definition=Cast<UOGReusableDefinition>(A))
            {
                FName Variant;
                if (const auto* Base=Definition->GetPinnedEditionBase(Variant))
                {
                    AddField(R.SourceDescriptor,TEXT("presentation_supplement.v1"));
                    AddField(R.SourceDescriptor,Key(Base->System,Base->Id));
                    AddField(R.SourceDescriptor,LexToString(Base->MinimumVersion));
                    AddField(R.SourceDescriptor,Variant.ToString().ToLower());
                }
            }
            for (const auto& Descriptor:RefDescriptors) AddField(R.SourceDescriptor,Descriptor);
            TArray<FString> Observed=ObservedFieldReferences(E,A).Array(); Observed.Sort();
            for (const auto& Observation:Observed)
            { AddField(R.SourceDescriptor,TEXT("native_field_observation")); AddField(R.SourceDescriptor,Observation); }
            OutEntries.Add(K,R); OutAssets.AddUnique(A);
            DefinitionOwners.Add(K,&B);
        }
        for (const auto& C:B.Catalogs)
        { if (!CatalogAdapters.Contains(C.System)) return Fail(Error,TEXT("No registered catalog adapter: ")+C.System.ToString()); OutCatalogs.FindOrAdd(C.System).Add(C.Json); }
    }
    TSet<FString> PresentationVariants;
    for (const auto& Pair:OutEntries)
    {
        const auto& Refs=Pair.Value.References;
        if (const auto* Definition=Cast<UOGReusableDefinition>(Pair.Value.Asset))
        {
            FName Variant;
            if (const auto* Base=Definition->GetPinnedEditionBase(Variant))
            {
                const FString Parent=Key(Base->System,Base->Id);
                const auto* Target=OutEntries.Find(Parent);
                const FString Slot=Parent+TEXT("|")+Variant.ToString().ToLower();
                if (Variant.IsNone() || (Base->System!=TEXT("native_presentation") && Base->System!=TEXT("narrative_presentation")) ||
                    Base->System!=Definition->System || !Base->Id.IsValid() || Base->MinimumVersion<1 ||
                    !Target || Target->Entry.Version!=Base->MinimumVersion ||
                    !Pair.Value.PackageOwner.IsValid() || !Target->PackageOwner.IsValid() ||
                    Pair.Value.PackageOwner==Target->PackageOwner || PresentationVariants.Contains(Slot) ||
                    !Refs.ContainsByPredicate([&](const auto& R) { return R.System==Base->System &&
                        R.Id==Base->Id && R.MinimumVersion==Base->MinimumVersion; }))
                    return Fail(Error,TEXT("A presentation supplement requires one exact independently admitted standard edition."));
                PresentationVariants.Add(Slot);
            }
        }
        for (const auto& Ref:Refs)
        {
            const auto* Target=OutEntries.Find(Key(Ref.System,Ref.Id));
            if (Ref.System.IsNone() || !Ref.Id.IsValid() || Ref.MinimumVersion<1 || !Target || Target->Entry.Version<Ref.MinimumVersion)
                return Fail(Error,TEXT("Missing or outdated definition dependency for ")+Pair.Key);
            FName Variant;
            if (const auto* Required=Cast<UOGReusableDefinition>(Target->Asset); Required && Required->GetPinnedEditionBase(Variant))
                return Fail(Error,TEXT("Optional presentation cannot become a required or chained definition: ")+Pair.Key);
            if (!CanReference(*DefinitionOwners.FindChecked(Pair.Key),*DefinitionOwners.FindChecked(Key(Ref.System,Ref.Id))))
                return Fail(Error,TEXT("Definition dependency has no verified package dependency lease: ")+Pair.Key);
        }
    }
    // A Version may publish visual and appearance projections independently,
    // but simultaneously admitted projections must describe the same Identity.
    for (const auto& Pair:OutEntries)
    {
        if (Pair.Value.Entry.System!=TEXT("appearance")) continue;
        const auto* Visual=OutEntries.Find(Key(TEXT("character_visual"),Pair.Value.Entry.Id));
        if (!Visual) continue;
        const auto* Appearance=Cast<UOGCharacterAppearanceDefinition>(Pair.Value.Asset);
        const auto* Catalog=Cast<UOGGate12CharacterVisualCatalog>(Visual->Asset);
        if (!Appearance || !Catalog || Catalog->Entries.Num()!=1 ||
            Catalog->Entries[0].IdentityId!=Appearance->IdentityId)
            return Fail(Error,TEXT("Visual and appearance projections disagree on canonical Identity: ")+Pair.Value.Entry.Id.ToString());
    }
    // Reject construction dependency cycles independently of bundle ordering.
    // Native field observations above remain in full required-source closure.
    TMap<FString,int32> Pending; TMap<FString,TArray<FString>> Dependents; TArray<FString> Ready;
    for (const auto& Pair:OutEntries)
    {
        const auto& Refs=Pair.Value.References;
        const auto Observed=ObservedFieldReferences(Pair.Value.Entry,Pair.Value.Asset);
        TSet<FString> Unique;
        for (const auto& Ref:Refs)
        { const FString Target=Key(Ref.System,Ref.Id); if (!Observed.Contains(Target)) Unique.Add(Target); }
        Pending.Add(Pair.Key,Unique.Num());
        for (const auto& Target:Unique) Dependents.FindOrAdd(Target).Add(Pair.Key);
        if (Unique.IsEmpty()) Ready.Add(Pair.Key);
    }
    for (int32 I=0;I<Ready.Num();++I)
        if (const auto* Children=Dependents.Find(Ready[I]))
            for (const auto& Child:*Children) if (--Pending.FindChecked(Child)==0) Ready.Add(Child);
    if (Ready.Num()!=OutEntries.Num()) return Fail(Error,TEXT("Shared definition dependency cycle."));
    const FOGDefinitionResolver Resolve=[&OutEntries](FName System,const FOGContentId& Id)->UDataAsset*
    { const auto* Entry=OutEntries.Find(Key(System,Id)); return Entry?Entry->Asset:nullptr; };
    for (const auto& Pair:OutEntries)
        if (const auto* D=Cast<UOGReusableDefinition>(Pair.Value.Asset); D && !D->ValidateResolvedReferences(Resolve,Error)) return false;
    for (const auto& Pair:OutEntries)
        if (const auto* Ability=Cast<UOGNativeCombatAbility>(Pair.Value.Asset))
        {
            TArray<FOGContentId> Ids; Ability->Definition.CollectMechanicalEffectReferences(Ids);
            for (const auto& Id:Ids)
                if (!Cast<UOGNativeCombatEffect>(Resolve(TEXT("effect"),Id)))
                    return Fail(Error,TEXT("Shared ability effect reference has the wrong native definition class."));
            TArray<FOGContentId> Fields; Ability->Definition.CollectFieldReferences(Fields);
            for (const auto& Id:Fields)
                if (!Cast<UOGNativeCombatFieldDefinition>(Resolve(TEXT("combat_field"),Id)))
                    return Fail(Error,TEXT("Shared ability field reference has the wrong native definition class."));
        }
    TArray<UOGSharedMotionLibrary*> MotionLibraries;
    for (const auto& Pair:OutEntries)
        if (auto* Motion=Cast<UOGSharedMotionLibrary>(Pair.Value.Asset)) MotionLibraries.Add(Motion);
    TArray<FOGSharedMotionEntry> SharedMotions;
    if (!FOGSharedMotionResolver::ComposeLibraries(*FOGSharedMotionResolver::GetBuiltInLibrary(),MotionLibraries,SharedMotions,Error)) return false;
    for (const auto& Pair:OutCatalogs)
    {
        const auto& A=CatalogAdapters[Pair.Key]; FString Base,Merged;
        if (!FFileHelper::LoadFileToString(Base,*(FPaths::ProjectContentDir()/A.BasePath))) Base=A.EmptyJson;
        if (!MergeCatalogDocuments(Base,Pair.Value,A.Arrays,Merged,Error,A.Metadata) || !A.Validate(Merged,Error)) return false;
        if (Pair.Key==TEXT("source_motion"))
        {
            // The merged schema validates all IDs/roles. Additionally retain the
            // publishing package of each original clip and prove every cross-
            // fragment semantic route has a declared package dependency.
            TMap<FName,FOGContentId> ClipOwners;
            struct FRouteSource { FName Clip; const FInstalledBundle* Bundle=nullptr; };
            TArray<FRouteSource> Routes;
            const auto Collect=[&](const FString& Json,const FInstalledBundle* Bundle)
            {
                TSharedPtr<FJsonObject> Root; const TArray<TSharedPtr<FJsonValue>>* Clips=nullptr;
                const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root ||
                    !Root->TryGetArrayField(TEXT("clips"),Clips) || !Root->TryGetArrayField(TEXT("routes"),Rows)) return false;
                for (const auto& V:*Clips)
                {
                    const auto O=V.IsValid()?V->AsObject():nullptr; FString Id;
                    if (!O || !O->TryGetStringField(TEXT("id"),Id) || Id.IsEmpty()) return false;
                    const FName Key(*Id);
                    if (ClipOwners.Contains(Key)) return false;
                    ClipOwners.Add(Key,Bundle?Bundle->PackageOwner:FOGContentId());
                }
                for (const auto& V:*Rows)
                {
                    const auto O=V.IsValid()?V->AsObject():nullptr; FString Id;
                    if (!O || !O->TryGetStringField(TEXT("clip"),Id) || Id.IsEmpty()) return false;
                    FRouteSource Route; Route.Clip=FName(*Id); Route.Bundle=Bundle; Routes.Add(Route);
                }
                return true;
            };
            if (!Collect(Base,nullptr)) return Fail(Error,TEXT("Invalid base source-motion provenance."));
            for (const auto& Bundle:Bundles)
                for (const auto& Fragment:Bundle.Catalogs)
                    if (Fragment.System==Pair.Key && !Collect(Fragment.Json,&Bundle))
                        return Fail(Error,TEXT("Invalid package source-motion provenance."));
            for (const auto& Route:Routes)
            {
                const auto* Owner=ClipOwners.Find(Route.Clip);
                if (!Owner || (Owner->IsValid() && (!Route.Bundle ||
                    (Route.Bundle->PackageOwner!=*Owner && !Route.Bundle->AllowedPackageOwners.Contains(*Owner)))))
                    return Fail(Error,TEXT("Original motion route references a clip outside its verified package closure."));
            }
        }
    }
    return true;
}
bool UOGDefinitionLibrary::Publish(const TArray<FInstalledBundle>& Input,FString& Error)
{
    if (!IsInGameThread() || bPublishing) return Fail(Error,TEXT("Definition publication requires a nonreentrant game-thread transaction."));
    TGuardValue<bool> Publishing(bPublishing,true);
    auto Bundles=Input; Bundles.Sort([](const FInstalledBundle& A,const FInstalledBundle& B){return A.BundleId.Value<B.BundleId.Value;});
    TMap<FString,FResolvedEntry> Candidate; TMap<FName,TArray<FString>> Catalogs; TArray<UDataAsset*> Assets;
    if (!BuildCandidate(Bundles,Candidate,Catalogs,Assets,Error)) return false;
    // Even embedded definitions are immutable while a live consumer owns them.
    // Unrelated bundles can still publish; dependency closures cannot be rebound.
    for (const auto& Pin:ActiveDefinitionConsumers)
    {
        const auto* Before=Entries.Find(Pin.Key); const auto* After=Candidate.Find(Pin.Key);
        if (Pin.Value<=0 || !Before || !After || Before->Asset!=After->Asset ||
            Before->SourceDescriptor!=After->SourceDescriptor)
            return Fail(Error,TEXT("A live definition consumer retains the exact source: ")+Pin.Key);
    }
    ActiveBundles.Reset(); RetainedAssets.Reset();
    for (const auto& B:Bundles) ActiveBundles.Add(B.Source);
    Installed=Bundles;
    for (auto* A:Assets) RetainedAssets.Add(A);
    Entries=MoveTemp(Candidate); CatalogFragments=MoveTemp(Catalogs); ++Revision;
    OnDefinitionsChanged.Broadcast(Revision); return true;
}
bool UOGDefinitionLibrary::ValidateProductionBundles(const TArray<FOGDefinitionProductionBundle>& Sources,
    TMap<FString,FString>& DefinitionSources,FString& Error,
    TMap<FString,TArray<FOGDefinitionReference>>* RequiredReferences,
    TMap<FString,TArray<FOGDefinitionReference>>* ObservedReferences) const
{
    DefinitionSources.Reset();
    if (RequiredReferences) RequiredReferences->Reset();
    if (ObservedReferences) ObservedReferences->Reset();
    if (!IsInGameThread() || bPublishing || Sources.IsEmpty())
        return Fail(Error,TEXT("Native production validation requires an explicit nonreentrant source collection."));
    TArray<FInstalledBundle> Candidates;
    for (const auto& Source:Sources)
    {
        auto* Bundle=Source.Bundle;
        if (!Bundle || Bundle->HasAnyFlags(RF_Transient|RF_ClassDefaultObject) || !Bundle->GetPathName().StartsWith(TEXT("/Game/")))
            return Fail(Error,TEXT("Production must provide real native bundle assets at their actual output paths."));
        FInstalledBundle Candidate; Candidate.BundleId=Bundle->BundleId; Candidate.PackageOwner=Source.PackageOwner;
        Candidate.Version=Bundle->Version; Candidate.Source=Bundle; Candidate.Dependencies=Bundle->Dependencies;
        Candidate.Assets=Bundle->Assets; Candidate.Catalogs=Bundle->Catalogs;
        for (const auto& Owner:Source.AllowedPackageOwners)
        {
            if (!Owner.IsValid()) return Fail(Error,TEXT("Production package dependencies require exact declared owners."));
            Candidate.AllowedPackageOwners.Add(Owner);
        }
        Candidates.Add(MoveTemp(Candidate));
    }
    TMap<FString,FResolvedEntry> EntriesCandidate; TMap<FName,TArray<FString>> CatalogsCandidate; TArray<UDataAsset*> AssetsCandidate;
    if (!BuildCandidate(Candidates,EntriesCandidate,CatalogsCandidate,AssetsCandidate,Error)) return false;
    for (const auto& Entry:EntriesCandidate)
    {
        DefinitionSources.Add(Entry.Key,Entry.Value.SourceDescriptor);
        const auto Observed=ObservedFieldReferences(Entry.Value.Entry,Entry.Value.Asset);
        TArray<FOGDefinitionReference> Construction,Observations;
        for (const auto& Reference:Entry.Value.References)
            (Observed.Contains(Key(Reference.System,Reference.Id))?Observations:Construction).Add(Reference);
        if (RequiredReferences) RequiredReferences->Add(Entry.Key,MoveTemp(Construction));
        if (ObservedReferences) ObservedReferences->Add(Entry.Key,MoveTemp(Observations));
    }
    return true;
}
bool UOGDefinitionLibrary::InstallBundle(UOGDefinitionBundle* Bundle,FString& Error)
{
    if (!IsInGameThread() || bPublishing || !Bundle || !Bundle->BundleId.IsValid() || Bundle->Version<1 ||
        Bundle->HasAnyFlags(RF_Transient|RF_ClassDefaultObject) || !Bundle->GetPathName().StartsWith(TEXT("/Game/")) ||
        IsOptionalBundlePath(Bundle->GetPathName()))
        return Fail(Error,TEXT("A definition bundle must be an installed asset, published on the game thread without reentry."));
    auto Candidate=Installed;
    const int32 Existing=Candidate.IndexOfByPredicate([&](const auto& B){return B.BundleId==Bundle->BundleId;});
    if (Existing!=INDEX_NONE)
    {
        const auto& Previous=Candidate[Existing];
        if (Previous.PackageOwner.IsValid()) return Fail(Error,TEXT("Package-owned definitions require host admission."));
        if (Previous.Source==Bundle && Previous.Version==Bundle->Version) { Error.Reset(); return true; }
        if (Bundle->Version<=Previous.Version) return Fail(Error,TEXT("Definition bundle updates require a newer version."));
        Candidate.RemoveAt(Existing);
    }
    FInstalledBundle Snapshot; Snapshot.BundleId=Bundle->BundleId; Snapshot.Version=Bundle->Version;
    Snapshot.Source=Bundle; Snapshot.Dependencies=Bundle->Dependencies; Snapshot.Assets=Bundle->Assets; Snapshot.Catalogs=Bundle->Catalogs;
    Candidate.Add(MoveTemp(Snapshot)); return Publish(Candidate,Error);
}
bool UOGDefinitionLibrary::RemoveBundle(const FOGContentId& Id,FString& Error)
{
    auto Candidate=Installed;
    if (Candidate.ContainsByPredicate([&](const auto& B){return B.BundleId==Id && B.PackageOwner.IsValid();}))
        return Fail(Error,TEXT("Package-owned definitions require host withdrawal."));
    if (!Candidate.RemoveAll([&](const auto& B){return B.BundleId==Id;}))
        return Fail(Error,TEXT("Definition bundle is not installed."));
    return Publish(Candidate,Error);
}
bool UOGDefinitionLibrary::IsOptionalBundlePath(const FString& Path)
{
    return Path.StartsWith(TEXT("/Game/NoWorld/Packages/"),ESearchCase::IgnoreCase);
}
bool UOGDefinitionLibrary::InstallPackageBundles(const FOGContentId& PackageId,
    const TArray<FOGContentId>& AllowedPackages,const TArray<UOGDefinitionBundle*>& Bundles,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bPublishing || !PackageId.IsValid())
        return Fail(Error,TEXT("Invalid package definition admission transaction."));
    if (Bundles.IsEmpty()) return true;
    EnsureDiscovered();
    auto Candidate=Installed;
    if (Candidate.ContainsByPredicate([&](const auto& B){return B.PackageOwner==PackageId;}))
        return Fail(Error,TEXT("Withdraw the previous package publication before readmission."));
    TSet<FOGContentId> Seen;
    for (auto* Bundle:Bundles)
    {
        if (!Bundle || Bundle->HasAnyFlags(RF_Transient|RF_ClassDefaultObject) ||
            !Bundle->BundleId.IsValid() || Bundle->Version<1 || !IsOptionalBundlePath(Bundle->GetPathName()) ||
            Seen.Contains(Bundle->BundleId) ||
            Candidate.ContainsByPredicate([&](const auto& B){return B.BundleId==Bundle->BundleId;}))
            return Fail(Error,TEXT("Invalid, colliding or non-package definition bundle."));
        Seen.Add(Bundle->BundleId);
        FInstalledBundle B; B.BundleId=Bundle->BundleId; B.PackageOwner=PackageId;
        for (const auto& Id:AllowedPackages) if (Id.IsValid() && Id!=PackageId) B.AllowedPackageOwners.Add(Id);
        B.Version=Bundle->Version; B.Source=Bundle; B.Dependencies=Bundle->Dependencies;
        B.Assets=Bundle->Assets; B.Catalogs=Bundle->Catalogs; Candidate.Add(MoveTemp(B));
    }
    return Publish(Candidate,Error);
}
bool UOGDefinitionLibrary::RemovePackageBundles(const FOGContentId& PackageId,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bPublishing || !PackageId.IsValid())
        return Fail(Error,TEXT("Invalid package definition withdrawal transaction."));
    auto Candidate=Installed;
    if (!Candidate.RemoveAll([&](const auto& B){return B.PackageOwner==PackageId;})) return true;
    return Publish(Candidate,Error);
}
void UOGDefinitionLibrary::RefreshDiscovery()
{
    if (!IsInGameThread() || bPublishing || bDiscovering) return;
    bDiscovered=false; EnsureDiscovered();
}
void UOGDefinitionLibrary::EnsureDiscovered()
{
    if (bDiscovered || bDiscovering || bPublishing || !IsInGameThread()) return;
    TGuardValue<bool> Discovering(bDiscovering,true);
    auto& Registry=FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    if (Registry.IsLoadingAssets()) return;
    bDiscovered=true;
    FARFilter Filter; Filter.PackagePaths.Add(TEXT("/Game/NoWorld/Definitions")); Filter.bRecursivePaths=true;
    Filter.ClassPaths.Add(UOGDefinitionBundle::StaticClass()->GetClassPathName()); Filter.bRecursiveClasses=true;
    TArray<FAssetData> Assets; Registry.GetAssets(Filter,Assets);
    Assets.Sort([](const FAssetData& A,const FAssetData& B){return A.GetSoftObjectPath().ToString()<B.GetSoftObjectPath().ToString();});
    TArray<UOGDefinitionBundle*> Pending; for (const auto& A:Assets) if (auto* B=Cast<UOGDefinitionBundle>(A.GetAsset())) Pending.Add(B);
    // Install a complete discovery set first, so cross-bundle definition references
    // do not require redundant authoring of load-order dependencies.
    auto Complete=Installed;
    for (auto* B:Pending)
    {
        const int32 Index=Complete.IndexOfByPredicate([&](const auto& Old){return Old.BundleId==B->BundleId;});
        if (Index!=INDEX_NONE && (Complete[Index].PackageOwner.IsValid() || Complete[Index].Version>=B->Version)) continue;
        if (Index!=INDEX_NONE) Complete.RemoveAt(Index);
        FInstalledBundle Snapshot; Snapshot.BundleId=B->BundleId; Snapshot.Version=B->Version; Snapshot.Source=B;
        Snapshot.Dependencies=B->Dependencies; Snapshot.Assets=B->Assets; Snapshot.Catalogs=B->Catalogs;
        Complete.Add(MoveTemp(Snapshot));
    }
    if (Complete.Num()!=Installed.Num() || Complete.ContainsByPredicate([&](const auto& B)
        { return !Installed.ContainsByPredicate([&](const auto& Old){return Old.BundleId==B.BundleId && Old.Version==B.Version;}); }))
    {
        FString BatchError;
        if (Publish(Complete,BatchError)) return;
    }
    bool Progress=true;
    while (Progress && !Pending.IsEmpty())
    {
        Progress=false;
        for (int32 I=Pending.Num()-1;I>=0;--I)
        {
            auto* B=Pending[I]; bool Ready=true;
            for (const auto& D:B->Dependencies)
                if (!Installed.ContainsByPredicate([&D](const auto& A){return A.BundleId==D.BundleId && A.Version>=D.MinimumVersion;})) { Ready=false; break; }
            if (!Ready) continue;
            FString Error; if (!InstallBundle(B,Error)) UE_LOG(LogTemp,Error,TEXT("Definition bundle %s: %s"),*B->BundleId.ToString(),*Error);
            Pending.RemoveAt(I); Progress=true;
        }
    }
    for (auto* B:Pending) UE_LOG(LogTemp,Error,TEXT("Unresolved definition dependencies for %s"),*B->BundleId.ToString());
}
UDataAsset* UOGDefinitionLibrary::Resolve(FName System,const FOGContentId& Id)
{
    EnsureDiscovered(); const auto* Found=Entries.Find(Key(System,Id)); return Found?Found->Asset:nullptr;
}
FOGDefinitionConsumerLease::~FOGDefinitionConsumerLease()
{
    DirectBaseAsset.Reset();
    if (auto* Library=DefinitionLibrary.Get()) Library->ReleaseDefinitionKeys(DefinitionKeys);
    DefinitionKeys.Reset();
    if (!Lease.IsValid()) return;
    FString Error;
    if (!Host || !Host->Release(Lease,Error))
        UE_LOG(LogTemp,Error,TEXT("Definition consumer lease release failed: %s"),*Error);
}
bool FOGDefinitionConsumerLease::ValidateResidency(FString& Error) const
{
    Error.Reset();
    if (!IsInGameThread()) return Fail(Error,TEXT("Definition source residency requires the game thread."));
    if (!Owner.IsValid() && !Lease.IsValid()) return true; // Embedded definition or catalog.
    if (!Host || !Lease.IsValid()) return Fail(Error,TEXT("Native definition residency has no live lease."));
    return Host->ValidateLeaseResidency(Lease,Error);
}

bool FOGDefinitionConsumerLease::ValidateAsset(const FSoftObjectPath& Path,FString& Error) const
{
    Error.Reset();
    if (!IsInGameThread() || !Path.IsValid())
        return Fail(Error,TEXT("Definition assets require valid game-thread object identities."));
    // Native compiled classes cannot be supplied by a content-only container.
    if (Path.GetLongPackageName().StartsWith(TEXT("/Script/"),ESearchCase::IgnoreCase)) return true;
    if (Host) return Host->ValidateAssetAccess(Lease,Path,Error);
    if (Lease.IsValid() || UOGDefinitionLibrary::IsOptionalBundlePath(Path.GetLongPackageName()))
        return Fail(Error,TEXT("Optional definition asset has no native ownership authority."));
    return true;
}
bool FOGDefinitionConsumerLease::ValidateContentFile(const FString& Path,bool bRequireOwned,FString& Error) const
{
    Error.Reset();
    if (!IsInGameThread()) return Fail(Error,TEXT("Content file consumers require the game thread."));
    if (Host) return Host->ValidateContentFileAccess(Lease,Path,bRequireOwned,Error);
    if (bRequireOwned || Owner.IsValid()) return Fail(Error,TEXT("External source file has no native ownership authority."));
    FString Full=FPaths::ConvertRelativePathToFull(Path);
    FPaths::NormalizeFilename(Full);
    if (!FPaths::CollapseRelativeDirectories(Full) || !FPaths::IsUnderDirectory(Full,FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir())))
        return Fail(Error,TEXT("Base source file must remain within project Content."));
    return true;
}
TUniquePtr<FOGDefinitionConsumerLease> FOGDefinitionConsumerLease::ForCatalogSource(
    FOGOptionalPackageHost* Host,const FOGContentId& Owner,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread()) { Error=TEXT("Catalog consumers require game-thread ownership."); return nullptr; }
    TUniquePtr<FOGDefinitionConsumerLease> Result(new FOGDefinitionConsumerLease(Host));
    Result->Owner=Owner;
    if (Owner.IsValid())
    {
        if (!Host) { Error=TEXT("Package-owned catalog requires its native host."); return nullptr; }
        if (!Host->AcquirePublishedConsumer(Owner,Result->Lease,Error)) return nullptr;
    }
    return Result;
}
bool FOGDefinitionConsumerLease::DescribeClosure(TArray<FOGContentPackageRecord>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!Owner.IsValid()) return true; // Embedded definition, no independent package revision.
    if (!Host || !Lease.IsValid()) return Fail(Error,TEXT("Definition source lease is unavailable."));
    return Host->DescribeLease(Lease,Out,Error);
}
TUniquePtr<FOGDefinitionConsumerLease> FOGDefinitionConsumerLease::Duplicate(FString& Error) const
{
    Error.Reset();
    if (!IsInGameThread()) { Error=TEXT("Definition consumers require game-thread ownership."); return nullptr; }
    TUniquePtr<FOGDefinitionConsumerLease> Result(new FOGDefinitionConsumerLease(Host));
    Result->Owner=Owner;
    if (Owner.IsValid() && (!Host || !Host->AcquirePublishedConsumer(Owner,Result->Lease,Error))) return nullptr;
    if (!DefinitionKeys.IsEmpty())
    {
        auto* Library=DefinitionLibrary.Get();
        if (!Library || !Library->RetainDefinitionKeys(DefinitionKeys,Error))
        { if (Error.IsEmpty()) Error=TEXT("Published definition closure is no longer available."); return nullptr; }
        Result->DefinitionLibrary=Library; Result->DefinitionKeys=DefinitionKeys;
    }
    Result->DefinitionSources=DefinitionSources;
    Result->DirectBaseAsset.Reset(DirectBaseAsset.Get());
    return Result;
}
TUniquePtr<FOGDefinitionConsumerLease> FOGDefinitionConsumerLease::ForBase(
    FOGOptionalPackageHost* Host,const FSoftObjectPath& Path,FString& Error)
{
    TUniquePtr<FOGDefinitionConsumerLease> Result(new FOGDefinitionConsumerLease(Host));
    if (!Result->ValidateAsset(Path,Error)) return nullptr;
    Result->DefinitionSources.Add(TEXT("noworld.embedded_asset.v1:")+Path.ToString());
    return Result;
}
TUniquePtr<FOGDefinitionConsumerLease> UOGDefinitionLibrary::AcquireConsumer(FName System,
    const FOGContentId& Id,UDataAsset* Expected,FOGOptionalPackageHost* Host,FString& Error,
    bool bAllowUnregisteredBase)
{
    return AcquireConsumerInternal(System,Id,Expected,Host,Error,bAllowUnregisteredBase,false);
}
TUniquePtr<FOGDefinitionConsumerLease> UOGDefinitionLibrary::AcquireConsumerInternal(FName System,
    const FOGContentId& Id,UDataAsset* Expected,FOGOptionalPackageHost* Host,FString& Error,
    bool bAllowUnregisteredBase,bool bActionTransaction,const TArray<FString>* AliasKeys)
{
    Error.Reset();
    if (!IsInGameThread() || bPublishing || !IsValid(Expected) || !Id.IsValid() || System.IsNone() ||
        (bActionTransaction && (!bDiscovered || bDiscovering)))
    { Error=TEXT("Definition consumers require a stable published identity."); return nullptr; }
    if (!bActionTransaction) EnsureDiscovered();
    const FString EntryKey=Key(System,Id);
    const auto* Found=Entries.Find(EntryKey);
    if (!Found)
    {
        if (bAllowUnregisteredBase)
        {
            auto Base=FOGDefinitionConsumerLease::ForBase(Host,FSoftObjectPath(Expected),Error);
            if (Base) Base->DirectBaseAsset.Reset(Expected);
            return Base;
        }
        Error=TEXT("Definition consumer identity is not published."); return nullptr;
    }
    if (Found->Asset!=Expected)
    { Error=TEXT("Definition consumer cannot substitute a different object for its published identity."); return nullptr; }
    const FOGContentId Owner=Found->PackageOwner;
    TUniquePtr<FOGDefinitionConsumerLease> Result(new FOGDefinitionConsumerLease(Host));
    if (Owner.IsValid())
    {
        if (!Host) { Error=TEXT("Package-owned definition requires its runtime host."); return nullptr; }
        if (!Host->AcquirePublishedConsumerInternal(Owner,Result->Lease,Error,bActionTransaction)) return nullptr;
        Result->Owner=Owner;
        // Reconfirm the exact published identity, not merely the package lease.
        Found=Entries.Find(EntryKey);
        if (!Found || Found->Asset!=Expected || Found->PackageOwner!=Owner)
        { Error=TEXT("Published definition changed while acquiring its closure."); return nullptr; }
    }
    if (!Result->ValidateAsset(FSoftObjectPath(Expected),Error) || !RetainDefinitionClosure(AliasKeys?*AliasKeys:TArray<FString>{EntryKey},*Result,Error)) return nullptr;
    return Result;
}
TUniquePtr<FOGDefinitionConsumerLease> UOGDefinitionLibrary::AcquireAssetConsumer(
    UDataAsset* Expected,FOGOptionalPackageHost* Host,FString& Error,bool bAllowUnregisteredBase)
{
    Error.Reset();
    if (!IsInGameThread() || bPublishing || !IsValid(Expected))
    { Error=TEXT("Asset consumers require stable published definitions."); return nullptr; }
    EnsureDiscovered();
    const FResolvedEntry* Found=nullptr;
    TArray<FString> AliasKeys;
    for (const auto& Pair:Entries)
        if (Pair.Value.Asset==Expected)
        {
            if (Found && Found->PackageOwner!=Pair.Value.PackageOwner)
            { Error=TEXT("Ambiguous published asset ownership."); return nullptr; }
            Found=&Pair.Value; AliasKeys.Add(Pair.Key);
        }
    if (!Found)
    {
        if (bAllowUnregisteredBase)
        {
            auto Base=FOGDefinitionConsumerLease::ForBase(Host,FSoftObjectPath(Expected),Error);
            if (Base) Base->DirectBaseAsset.Reset(Expected);
            return Base;
        }
        Error=TEXT("Asset consumer requires an exact published definition."); return nullptr;
    }
    AliasKeys.Sort();
    Found=Entries.Find(AliasKeys[0]);
    const FName System=Found->Entry.System;
    const FOGContentId Id=Found->Entry.Id;
    return AcquireConsumerInternal(System,Id,Expected,Host,Error,false,false,&AliasKeys);
}

bool UOGDefinitionLibrary::RetainDefinitionKeys(const TArray<FString>& Keys,FString& Error)
{
    if (!IsInGameThread() || bPublishing)
        return Fail(Error,TEXT("Definition source retention requires stable publication."));
    for (const auto& K:Keys)
        if (!Entries.Contains(K) || ActiveDefinitionConsumers.FindRef(K)==MAX_int32)
            return Fail(Error,TEXT("Cannot retain the exact published definition source: ")+K);
    for (const auto& K:Keys) ++ActiveDefinitionConsumers.FindOrAdd(K);
    return true;
}
void UOGDefinitionLibrary::ReleaseDefinitionKeys(const TArray<FString>& Keys)
{
    for (const auto& K:Keys)
        if (auto* Count=ActiveDefinitionConsumers.Find(K))
        {
            if (--*Count==0) ActiveDefinitionConsumers.Remove(K);
        }
}
bool UOGDefinitionLibrary::RetainDefinitionClosure(const TArray<FString>& Roots,FOGDefinitionConsumerLease& Consumer,FString& Error)
{
    TArray<FString> Work=Roots,Keys,Descriptors;
    TSet<FString> Seen;
    for (int32 I=0;I<Work.Num();++I)
    {
        const FString K=Work[I];
        if (Seen.Contains(K)) continue;
        Seen.Add(K);
        const auto* Entry=Entries.Find(K);
        if (!Entry || !IsValid(Entry->Asset) || Entry->SourceDescriptor.IsEmpty())
            return Fail(Error,TEXT("Definition dependency disappeared during retention: ")+K);
        if (!Consumer.ValidateAsset(FSoftObjectPath(Entry->Asset),Error)) return false;
        Keys.Add(K); Descriptors.Add(Entry->SourceDescriptor);
        for (const auto& Ref:Entry->References)
        {
            const FString Dep=Key(Ref.System,Ref.Id);
            const auto* Target=Entries.Find(Dep);
            if (!Target || Target->Entry.Version<Ref.MinimumVersion)
                return Fail(Error,TEXT("Definition dependency is missing or outdated: ")+Dep);
            if (!Seen.Contains(Dep)) Work.Add(Dep);
        }
    }
    Keys.Sort(); Descriptors.Sort();
    if (!RetainDefinitionKeys(Keys,Error)) return false;
    Consumer.DefinitionLibrary=this;
    Consumer.DefinitionKeys=MoveTemp(Keys); Consumer.DefinitionSources=MoveTemp(Descriptors);
    return true;
}

void UOGDefinitionLibrary::List(FName System,UClass* Class,TArray<UDataAsset*>& Out)
{
    EnsureDiscovered(); Out.Reset(); TArray<FString> Keys; Entries.GetKeys(Keys); Keys.Sort();
    for (const auto& K:Keys) { const auto& E=Entries[K]; if (E.Entry.System==System && (!Class || E.Asset->IsA(Class))) Out.Add(E.Asset); }
}
void UOGDefinitionLibrary::ListPublishedCatalogFragments(FName System,TArray<FOGPublishedCatalogFragment>& Out)
{
    EnsureDiscovered(); Out.Reset();
    for (const auto& Bundle:Installed)
        for (const auto& Fragment:Bundle.Catalogs)
            if (Fragment.System==System)
            {
                FOGPublishedCatalogFragment Source; Source.Owner=Bundle.PackageOwner; Source.Json=Fragment.Json;
                Out.Add(MoveTemp(Source));
            }
}
bool UOGDefinitionLibrary::LoadCatalog(FName System,const FString& Base,FString& Out,FString& Error,bool bAllowDiscovery)
{
    auto* Library=Get();
    if (!Library)
    {
        if (!bAllowDiscovery) return Fail(Error,TEXT("Published catalog authority is unavailable."));
        Out=Base; Error.Reset(); return true;
    }
    if (bAllowDiscovery) Library->EnsureDiscovered();
    else if (!IsInGameThread() || !Library->bDiscovered || Library->bDiscovering || Library->bPublishing)
        return Fail(Error,TEXT("Catalog read requires stable published definitions."));
    const auto* Adapter=Library->CatalogAdapters.Find(System);
    if (!Adapter) return Fail(Error,TEXT("No catalog adapter registered."));
    const auto* More=Library->CatalogFragments.Find(System);
    return MergeCatalogDocuments(Base.IsEmpty()?Adapter->EmptyJson:Base,More?*More:TArray<FString>(),Adapter->Arrays,Out,Error,Adapter->Metadata);
}
