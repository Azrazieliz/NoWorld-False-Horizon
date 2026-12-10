#include "Runtime/OGGameCoreSubsystem.h"
#include "Content/OGDefinitionLibrary.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Characters/OGCharacterConstitution.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Combat/OGNativeCombatPassive.h"
#include "Combat/OGCombatResourceDefinition.h"
#include "Effects/OGNativeCombatEffect.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

FOGCombatSourceCapabilityResolver UOGGameCoreSubsystem::MakeCanonicalCombatCapabilityResolver()
{
    const TWeakObjectPtr<UOGGameCoreSubsystem> Owner(this);
    const IOGWorldStore* Expected=WorldStore.Get();
    return [Owner,Expected](const FOGCombatUnitState& Unit,const TArray<FName>& Requirements,bool& Allowed,FString& Error)
    {
        Allowed=false; Error.Reset();
        auto* Core=Owner.Get();
        auto* Store=Core?Core->GetWorldStore():nullptr;
        if (!IsInGameThread() || !Core || !Core->IsCoreReady() || !Store || Store!=Expected ||
            !Store->IsOpen() || (Store->IsWriteTransactionActive() &&
                (!Core->bSubmittingNativeAction || !Core->bEvaluatingCanonicalCombatTransaction)))
        { Error=TEXT("Combat constitution requires the current canonical World or its owned action transaction."); return false; }
        bool HasCopy=false; FOGCharacterManifestationRecord Copy;
        if (!Store->TryReadCharacterManifestation(Unit.UnitEntityId,HasCopy,Copy,Error)) return false;
        if (HasCopy && (Copy.IdentityId!=Unit.IdentityId || Copy.ActiveVersionId!=Unit.SkillSet.CurrentForm ||
            Copy.LifecycleState!=TEXT("active")))
        { Error=TEXT("Combat source no longer matches its canonical Manifestation identity/version."); return false; }
        FOGFoundationCharacterContext Context; Context.EntityId=Unit.UnitEntityId;
        FOGCommittedCharacterConstitution Resolved;
        const bool bRead=Store->IsWriteTransactionActive()
            ? FOGCharacterConstitutionQuery::ResolveInActionTransaction(*Store,Context,Core->GetOptionalPackageHost(),Resolved,Error)
            : FOGCharacterConstitutionQuery::ResolveCommitted(*Store,Context,Core->GetOptionalPackageHost(),Resolved,Error);
        if (!bRead) return false;
        if (!Resolved.bHasConstitution) return true;
        for (FName Capability:Requirements)
            if (!Resolved.Projection.Capabilities.Contains(Capability)) return true;
        Allowed=true; return true;
    };
}

bool UOGGameCoreSubsystem::PinEncounterDefinitions(const FOGTurnBattle& Battle,
    TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Out,FString& Error)
{
    Out.Reset(); Error.Reset();
    auto* Library=UOGDefinitionLibrary::Get();
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> Candidate;
    TSet<FString> Seen;
    auto Resolve=[&](FName System,const FOGContentId& Id)->UDataAsset*
    { return Library?Library->Resolve(System,Id):nullptr; };
    auto PinAsset=[&](FName System,const FOGContentId& Id,UDataAsset* Asset,bool bDirect=false)
    {
        if (!Id.IsValid() || !Asset)
        { Error=TEXT("Missing accepted encounter definition: ")+System.ToString()+TEXT("/")+Id.ToString(); return false; }
        const FString Key=System.ToString()+TEXT("|")+Id.ToString()+TEXT("|")+FSoftObjectPath(Asset).ToString();
        if (Seen.Contains(Key)) return true;
        auto Lease=Library?Library->AcquireConsumer(System,Id,Asset,OptionalPackageHost.Get(),Error,bDirect):
            (bDirect?FOGDefinitionConsumerLease::ForBase(OptionalPackageHost.Get(),FSoftObjectPath(Asset),Error):nullptr);
        if (!Lease)
        { if (Error.IsEmpty()) Error=TEXT("No definition ownership authority for: ")+Key; return false; }
        Seen.Add(Key); Candidate.Add(MoveTemp(Lease)); return true;
    };
    auto PinDeclared=[&](FName System,const FOGContentId& Id)
    {
        return Id.IsEmpty() || PinAsset(System,Id,Resolve(System,Id));
    };
    const auto& State=Battle.GetState();
    if (!PinDeclared(TEXT("encounter"),State.EncounterDefinitionId)) return false;
    for (const auto& Id:State.RulerCommandSlots)
        if (!PinDeclared(UOGRulerTurnCommand::SystemId(),Id)) return false;
    for (const auto& Unit:State.Units)
    {
        // Registered character kits must retain their exact dependency closure.
        // Native compiled and procedural resolvers may have no registered kit;
        // those are not silently converted into a fabricated data definition.
        if (auto* Kit=Resolve(TEXT("character"),Unit.SkillSet.CurrentForm))
            if (!PinAsset(TEXT("character"),Unit.SkillSet.CurrentForm,Kit)) return false;
        if (WorldStore)
        {
            bool Found=false; FName Kind; FString Json; int64 Revision=0;
            if (!WorldStore->TryReadEntity(Unit.UnitEntityId,Found,Kind,Json,Revision,Error)) return false;
            if (Found)
            {
                TSharedPtr<FJsonObject> Entity;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Entity) || !Entity)
                { Error=TEXT("Encounter participant definition references are malformed."); return false; }
                auto PinField=[&](const TCHAR* Field,FName System)
                {
                    if (!Entity->HasField(Field)) return true;
                    FString Id;
                    if (!Entity->TryGetStringField(Field,Id))
                    { Error=TEXT("Malformed canonical definition reference: ")+FString(Field); return false; }
                    return PinDeclared(System,FOGContentId(Id));
                };
                if (!PinField(TEXT("system_binding_id"),TEXT("binding")) ||
                    !PinField(TEXT("combat_reward_definition_id"),TEXT("combat_reward"))) return false;
            }
        }
    }
    for (const auto& Pair:Battle.NativePassiveRules)
    {
        const auto& Accepted=Pair.Value;
        auto* Asset=Cast<UOGNativeCombatPassive>(Resolve(TEXT("passive"),Accepted.PassiveSkillId));
        const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Accepted.OwnerUnitId;});
        if (!Asset || !Unit || !Asset->Specification.MatchesSource(*Unit) ||
            !Asset->Specification.Triggers.ContainsByPredicate([&](const auto& Rule)
                { return FOGNativePassiveTrigger::StaticStruct()->CompareScriptStruct(&Rule,&Accepted.Rule,0); }))
        { Error=TEXT("Accepted native passive no longer matches its installed authored rule."); return false; }
        if (!PinAsset(TEXT("passive"),Accepted.PassiveSkillId,Asset)) return false;
    }
    for (const auto& Pair:Battle.NativeResourceSpecifications)
    {
        auto* Asset=Cast<UOGCombatResourceDefinition>(Resolve(TEXT("combat_resource"),Pair.Value.ResourceId));
        if (!Asset || !(Asset->Specification==Pair.Value))
        { Error=TEXT("Accepted battle resource no longer matches its installed definition."); return false; }
        if (!PinAsset(TEXT("combat_resource"),Pair.Value.ResourceId,Asset)) return false;
    }
    for (const auto& Pair:Battle.NativeEffectDefinitions)
    {
        auto* Asset=Cast<UOGNativeCombatEffect>(Resolve(TEXT("effect"),Pair.Key));
        if (!Asset || !(Asset->Specification==Pair.Value))
        { Error=TEXT("Accepted effect no longer matches its installed definition."); return false; }
        if (!PinAsset(TEXT("effect"),Pair.Key,Asset)) return false;
    }
    for (const auto& Pair:Battle.NativeAbilities)
    {
        auto* Asset=Cast<UOGNativeCombatAbility>(Resolve(TEXT("ability"),Pair.Value.SkillId));
        const auto* Direct=Battle.NativeAbilityAssetPaths.Find(Pair.Key);
        bool bDirect=false;
        if (Direct)
        {
            const FSoftObjectPath Path(*Direct);
            if (Asset && FSoftObjectPath(Asset)!=Path)
            { Error=TEXT("An admitted ability source cannot be replaced by another asset."); return false; }
            if (!Asset)
            {
                // Older direct authored base assets are supported only by their
                // retained exact object path, never by loading an optional package as base.
                auto Proof=FOGDefinitionConsumerLease::ForBase(OptionalPackageHost.Get(),Path,Error);
                if (!Proof) return false;
                Asset=Cast<UOGNativeCombatAbility>(Path.TryLoad());
                bDirect=true;
            }
        }
        if (!Asset || !Asset->ValidateInstalled(Error) || !(Asset->Definition==Pair.Value))
        { if (Error.IsEmpty()) Error=TEXT("Accepted native ability source is missing or changed; encounter preserved."); return false; }
        if (!PinAsset(TEXT("ability"),Pair.Value.SkillId,Asset,bDirect)) return false;
    }
    for (const auto& Pair:Battle.WorldAbilities)
    {
        auto* Asset=Cast<UOGWorldAbilityDefinition>(Resolve(TEXT("world_ability"),Pair.Key));
        if (!Asset || !FOGWorldAbilitySpecification::StaticStruct()->CompareScriptStruct(
                &Pair.Value,&Asset->Specification,0))
        { Error=TEXT("Accepted World ability no longer matches its exact installed timing and geometry."); return false; }
        if (!PinAsset(TEXT("world_ability"),Pair.Key,Asset)) return false;
    }
    Out=MoveTemp(Candidate); return true;
}

bool UOGGameCoreSubsystem::EncodeEncounterDefinitionClosure(
    const TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Consumers,FString& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    TMap<FString,FOGContentPackageRecord> Packages;
    for (const auto& Consumer:Consumers)
    {
        TArray<FOGContentPackageRecord> Closure;
        if (!Consumer || !Consumer->DescribeClosure(Closure,Error)) return false;
        for (const auto& P:Closure)
        {
            const FString Key=P.PackageId.ToString();
            if (const auto* Existing=Packages.Find(Key))
            {
                if (Existing->Version!=P.Version || Existing->ContentHash!=P.ContentHash ||
                    Existing->ManifestJson!=P.ManifestJson)
                { Error=TEXT("Encounter consumers disagree on exact content provenance."); return false; }
            }
            else Packages.Add(Key,P);
        }
    }
    TArray<FString> Keys; Packages.GetKeys(Keys); Keys.Sort();
    auto Field=[&Out](const FString& Value){Out+=LexToString(Value.Len())+TEXT(":")+Value;};
    Field(TEXT("noworld.encounter_definition_closure.v1"));
    for (const auto& Key:Keys)
    {
        const auto& P=Packages.FindChecked(Key);
        Field(Key); Field(LexToString(P.Version)); Field(P.ContentHash); Field(P.ManifestJson);
    }
    // Installation paths are deliberately not identity: verified relocation is compatible.
    return true;
}

bool UOGGameCoreSubsystem::EncodeEncounterDefinitionSources(
    const TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Consumers,FString& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    TSet<FString> Unique;
    for (const auto& Consumer:Consumers)
    {
        if (!Consumer) { Error=TEXT("Encounter definition source lease is absent."); return false; }
        for (const auto& Source:Consumer->GetDefinitionSources()) Unique.Add(Source);
    }
    TArray<FString> Ordered=Unique.Array(); Ordered.Sort();
    auto Field=[&Out](const FString& Value){Out+=LexToString(Value.Len())+TEXT(":")+Value;};
    Field(TEXT("noworld.encounter_definition_sources.v1"));
    for (const auto& Source:Ordered) Field(Source);
    return true;
}

void UOGGameCoreSubsystem::ReleaseCompletedEncounterDefinitions()
{
    if (!OwnedLuminousTurnBattle || OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Completed)
        ActiveEncounterDefinitionConsumers.Reset();
}
