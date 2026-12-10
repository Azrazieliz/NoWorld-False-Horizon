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
    if (!Library) return true; // Compiled/legacy executors may have no asset registry.
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> Candidate;
    TSet<UDataAsset*> Seen;
    auto PinAsset=[&](UDataAsset* Asset)
    {
        if (!Asset || Seen.Contains(Asset)) return true;
        auto Lease=Library->AcquireAssetConsumer(Asset,OptionalPackageHost.Get(),Error);
        if (!Lease) return false;
        Seen.Add(Asset); Candidate.Add(MoveTemp(Lease)); return true;
    };
    auto Pin=[&](FName System,const FOGContentId& Id)
    {
        return !Id.IsValid() || PinAsset(Library->Resolve(System,Id));
    };
    const auto& State=Battle.GetState();
    if (!Pin(TEXT("encounter"),State.EncounterDefinitionId)) return false;
    for (const auto& Id:State.RulerCommandSlots)
        if (!Pin(UOGRulerTurnCommand::SystemId(),Id)) return false;
    for (const auto& Unit:State.Units)
    {
        // Character-specific compiled mechanisms retain their installed source identity.
        // A generic kit and all declared content dependencies remain pinned even if its actor is destroyed.
        if (!Pin(TEXT("character"),Unit.SkillSet.CurrentForm)) return false;
        if (WorldStore)
        {
            bool Found=false; FName Kind; FString Json; int64 Revision=0;
            if (!WorldStore->TryReadEntity(Unit.UnitEntityId,Found,Kind,Json,Revision,Error)) return false;
            if (Found)
            {
                TSharedPtr<FJsonObject> Entity;
                if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Entity) && Entity)
                {
                    FString Id;
                    if (Entity->TryGetStringField(TEXT("system_binding_id"),Id) &&
                        !Pin(TEXT("binding"),FOGContentId(Id))) return false;
                    if (Entity->TryGetStringField(TEXT("combat_reward_definition_id"),Id) &&
                        !Pin(TEXT("combat_reward"),FOGContentId(Id))) return false;
                }
            }
        }
    }
    for (const auto& Pair:Battle.NativePassiveRules)
        if (!Pin(TEXT("passive"),Pair.Value.PassiveSkillId)) return false;
    for (const auto& Pair:Battle.NativeResourceSpecifications)
        if (!Pin(TEXT("combat_resource"),Pair.Value.ResourceId)) return false;
    for (const auto& Pair:Battle.NativeEffectDefinitions)
        if (!Pin(TEXT("effect"),Pair.Key)) return false;
    for (const auto& Pair:Battle.NativeAbilities)
    {
        auto* Asset=Cast<UOGNativeCombatAbility>(Library->Resolve(TEXT("ability"),Pair.Value.SkillId));
        if (Asset && !(Asset->Definition==Pair.Value))
        { Error=TEXT("Published native ability differs from the accepted encounter definition."); return false; }
        if (!PinAsset(Asset)) return false;
    }
    TArray<UDataAsset*> WorldDefinitions;
    Library->List(TEXT("world_ability"),UOGWorldAbilityDefinition::StaticClass(),WorldDefinitions);
    for (auto* Asset:WorldDefinitions)
    {
        const auto* Definition=CastChecked<UOGWorldAbilityDefinition>(Asset);
        const auto* Accepted=Battle.WorldAbilities.Find(Definition->Specification.SkillId);
        if (Accepted && FOGWorldAbilitySpecification::StaticStruct()->CompareScriptStruct(
            Accepted,&Definition->Specification,0) && !PinAsset(Asset)) return false;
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

void UOGGameCoreSubsystem::ReleaseCompletedEncounterDefinitions()
{
    if (!OwnedLuminousTurnBattle || OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Completed)
        ActiveEncounterDefinitionConsumers.Reset();
}
