#include "Runtime/OGEarnedKitBoundaryPreparation.h"
#include "Characters/OGCharacterEffectiveKit.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGCombatResourceDefinition.h"
#include "Combat/OGNativeCombatPassive.h"
#include "Combat/OGWorldAbilityDefinition.h"
#include "Effects/OGNativeCombatEffect.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
FString Json(const TSharedPtr<FJsonObject>& Value)
{ FString Text; FJsonSerializer::Serialize(Value.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool MeaningfulAuthority(const FString& Text,FString& Out,FString& Error)
{
    Out.Reset(); if (Text.IsEmpty()) return true;
    TSharedPtr<FJsonObject> Object;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) || !Object)
    { Error=TEXT("The existing encounter kit has no structured source admission proof."); return false; }
    Object->RemoveField(TEXT("world_tick_exact")); Out=Json(Object); return true;
}
void SortIds(TArray<FOGContentId>& Ids)
{ Ids.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();}); }
bool SelectedAction(const FOGResolvedSkillSet& Kit,const FOGContentId& Skill)
{ return Kit.ActiveSkills.Contains(Skill) || Kit.IsUltimate(Skill); }

struct FSources
{
    UOGDefinitionLibrary* Library=nullptr;
    FOGOptionalPackageHost* Host=nullptr;
    TSet<FString> Pinned;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> Consumers;

    bool Pin(FName System,const FOGContentId& Id,UDataAsset* Asset,FString& Error)
    {
        const FString Key=System.ToString()+TEXT("|")+Id.ToString();
        if (Pinned.Contains(Key)) return true;
        if (!Library || !Asset || !Id.IsValid())
        { Error=TEXT("An earned encounter grant requires an actual installed source: ")+Key; return false; }
        auto Lease=Library->AcquireConsumer(System,Id,Asset,Host,Error);
        if (!Lease) return false;
        Pinned.Add(Key); Consumers.Add(MoveTemp(Lease)); return true;
    }
    bool Pin(const FOGDefinitionReference& Ref,FString& Error)
    { return Pin(Ref.System,Ref.Id,Library?Library->Resolve(Ref.System,Ref.Id):nullptr,Error); }
};

bool MechanicalClosure(FSources& Sources,TArray<FOGContentId> Effects,TArray<FOGContentId> Fields,
    FOGNativeEarnedKitAdmission& Out,FString& Error)
{
    TMap<FOGContentId,const UOGNativeCombatEffect*> EffectAssets;
    TMap<FOGContentId,const UOGNativeCombatFieldDefinition*> FieldAssets;
    const FOGDefinitionResolver Resolve=[&](FName System,const FOGContentId& Id)->UDataAsset*
    {return Sources.Library?Sources.Library->Resolve(System,Id):nullptr;};
    const auto Follow=[&](const UOGReusableDefinition& Definition)
    {
        TArray<FOGDefinitionReference> Required; Definition.CollectRequiredDefinitions(Required);
        for (const auto& Ref:Required)
            if (Ref.System==TEXT("effect")) Effects.AddUnique(Ref.Id);
            else if (Ref.System==UOGNativeCombatFieldDefinition::SystemId()) Fields.AddUnique(Ref.Id);
    };
    int32 EffectIndex=0,FieldIndex=0;
    while (EffectIndex<Effects.Num() || FieldIndex<Fields.Num())
    {
        while (EffectIndex<Effects.Num())
        {
            const auto Id=Effects[EffectIndex++]; if (EffectAssets.Contains(Id)) continue;
            const auto* Asset=Cast<UOGNativeCombatEffect>(Resolve(TEXT("effect"),Id));
            if (!Asset || !Asset->ValidateDefinition(Error) || !Asset->ValidateResolvedReferences(Resolve,Error))
            { if (Error.IsEmpty()) Error=TEXT("An earned technique lacks its installed native effect definition: ")+Id.ToString(); return false; }
            EffectAssets.Add(Id,Asset); Follow(*Asset);
        }
        while (FieldIndex<Fields.Num())
        {
            const auto Id=Fields[FieldIndex++]; if (FieldAssets.Contains(Id)) continue;
            const auto* Asset=Cast<UOGNativeCombatFieldDefinition>(Resolve(UOGNativeCombatFieldDefinition::SystemId(),Id));
            if (!Asset || !Asset->ValidateDefinition(Error) || !Asset->ValidateResolvedReferences(Resolve,Error))
            { if (Error.IsEmpty()) Error=TEXT("An earned technique lacks its installed native field definition: ")+Id.ToString(); return false; }
            FieldAssets.Add(Id,Asset); Follow(*Asset);
        }
    }
    TArray<FOGContentId> EffectKeys,FieldKeys; EffectAssets.GetKeys(EffectKeys); FieldAssets.GetKeys(FieldKeys);
    SortIds(EffectKeys); SortIds(FieldKeys);
    for (const auto& Id:EffectKeys)
    {
        const auto* Asset=EffectAssets.FindChecked(Id);
        if (!Sources.Pin(TEXT("effect"),Id,const_cast<UOGNativeCombatEffect*>(Asset),Error)) return false;
        Out.Effects.Add(Asset->Specification);
    }
    for (const auto& Id:FieldKeys)
    {
        const auto* Asset=FieldAssets.FindChecked(Id);
        if (!Sources.Pin(UOGNativeCombatFieldDefinition::SystemId(),Id,const_cast<UOGNativeCombatFieldDefinition*>(Asset),Error)) return false;
        Out.Fields.Add(Asset->Specification);
    }
    return true;
}

bool Materialize(const FOGCombatUnitState& Before,const FOGCharacterEffectiveKitProjection& Effective,
    FSources& Sources,FOGNativeEarnedKitAdmission& Out,bool& Ready,FString& Deferred,FString& Error)
{
    Out={}; Ready=false; Deferred.Reset();
    Out.OwnerUnitId=Before.UnitEntityId; Out.ExpectedSkills=Before.SkillSet; Out.ExpectedAuthorityJson=Before.EffectiveKitAuthorityJson;
    Out.Skills=Effective.Skills; Out.AuthorityJson=Effective.AuthorityJson;
    auto Unit=Before; Unit.SkillSet=Effective.Skills; Unit.EffectiveKitAuthorityJson=Effective.AuthorityJson;
    TMap<FOGContentId,FOGCombatResourceSpecification> Resources;
    for (const auto& Ref:Effective.Resources)
    {
        const auto* Asset=Sources.Library?Cast<UOGCombatResourceDefinition>(Sources.Library->Resolve(Ref.System,Ref.Id)):nullptr;
        if (Ref.System!=TEXT("combat_resource") || !Asset || !Asset->ValidateDefinition(Error))
        { if (Error.IsEmpty()) Error=TEXT("The earned kit requires its exact installed combat resource definition."); return false; }
        const auto& Spec=Asset->Specification;
        const auto* Existing=Before.BattleResources.FindByPredicate([&](const auto& Value){return Value.ResourceId==Spec.ResourceId;});
        if (Existing && !Existing->MatchesSpecification(Spec))
        { Error=TEXT("An earned kit cannot replace the specification of an already retained battle meter."); return false; }
        if (!Existing && !Spec.bHasEarnedAdmissionValue)
        { Deferred=TEXT("The newly earned kit awaits authored encounter-acquisition terms for resource ")+Spec.ResourceId.ToString()+TEXT("."); return true; }
        if (const auto* Previous=Resources.Find(Spec.ResourceId); Previous && !(*Previous==Spec))
        { Error=TEXT("The earned kit contains conflicting definitions for one actual battle resource."); return false; }
        Resources.Add(Spec.ResourceId,Spec);
    }
    TArray<FOGContentId> ResourceIds; Resources.GetKeys(ResourceIds); SortIds(ResourceIds);
    for (const auto& Id:ResourceIds) Out.Resources.Add(Resources.FindChecked(Id));
    for (const auto& Ref:Effective.Sources) if (!Sources.Pin(Ref,Error)) return false;
    for (const auto& Ref:Effective.Resources) if (!Sources.Pin(Ref,Error)) return false;

    TArray<FOGContentId> Skills=Unit.SkillSet.ActiveSkills; Skills.Append(Unit.SkillSet.GetUltimateSkills());
    TArray<FOGContentId> Effects,Fields;
    TSet<FOGContentId> RequiredReactionSkills;
    auto PassiveSkills=Unit.SkillSet.PassiveSkills; SortIds(PassiveSkills);
    for (const auto& Skill:PassiveSkills)
    {
        if (FOGNativeCombatMechanisms::FindForSkill(Unit,Skill)) continue;
        const auto* Specification=Effective.FindSynthesizedPassive(Skill);
        if (!Specification)
        {
            const auto* Asset=Sources.Library?Cast<UOGNativeCombatPassive>(Sources.Library->Resolve(TEXT("passive"),Skill)):nullptr;
            if (!Asset || !Asset->ValidateDefinition(Error) ||
                !Sources.Pin(TEXT("passive"),Skill,const_cast<UOGNativeCombatPassive*>(Asset),Error))
            { if (Error.IsEmpty()) Error=TEXT("An earned passive has no compatible installed native source."); return false; }
            Specification=&Asset->Specification;
        }
        if (!Specification->Validate(Error) || !Specification->MatchesSource(Unit))
        { if (Error.IsEmpty()) Error=TEXT("An earned passive differs from its actual source-compatible grant."); return false; }
        FOGNativePassiveBinding Binding; Binding.OwnerUnitId=Unit.UnitEntityId; Binding.Specification=*Specification;
        Out.Passives.Add(MoveTemp(Binding));
        TArray<FOGDefinitionReference> PassiveReferences; Specification->CollectRequiredDefinitions(PassiveReferences);
        for (const auto& Ref:PassiveReferences)
            if (Ref.System==TEXT("effect")) Effects.AddUnique(Ref.Id);
            else if (Ref.System==UOGNativeCombatFieldDefinition::SystemId()) Fields.AddUnique(Ref.Id);
        for (const auto& Trigger:Specification->Triggers)
        {
            for (const auto& Action:Trigger.Trigger.ActionIds)
            {
                if (Trigger.SpecializedActionIds.Contains(Action))
                {
                    const auto* Mechanism=FOGNativeCombatMechanisms::FindForSkill(Unit,Action);
                    if (!Mechanism || !Mechanism->AdmitsReaction(Action))
                    { Error=TEXT("The earned passive's specialized reaction has no existing source-compatible native executor."); return false; }
                    continue;
                }
                Skills.AddUnique(Action); RequiredReactionSkills.Add(Action);
            }
        }
    }
    SortIds(Skills); TSet<FOGContentId> SeenSkills;
    for (const auto& Skill:Skills)
    {
        if (SeenSkills.Contains(Skill) || FOGNativeCombatMechanisms::FindForSkill(Unit,Skill)) continue;
        SeenSkills.Add(Skill);
        if (const auto* Invented=Effective.FindSynthesizedAbility(Skill))
        {
            if (!Invented->Validate(Error) || !Invented->MatchesSource(Unit.IdentityId,Unit.SkillSet.CurrentForm)) return false;
            Out.Abilities.Add(*Invented);
            Invented->CollectMechanicalEffectReferences(Effects); Invented->CollectFieldReferences(Fields);
            const auto* Output=Effective.Synthesized.FindByPredicate([&](const auto& Value){return !Value.IsPassive() && Value.GetSkillId()==Skill;});
            if (Output && Output->bHasWorldAbility) Out.WorldAbilities.Add(Skill,Output->WorldAbility);
            continue;
        }
        const auto* Asset=Sources.Library?Cast<UOGNativeCombatAbility>(Sources.Library->Resolve(TEXT("ability"),Skill)):nullptr;
        // Previously admitted direct native assets retain their existing exact
        // path/lease in the owning encounter. This operation adds no replacement.
        if (!Asset && SelectedAction(Before.SkillSet,Skill) && !RequiredReactionSkills.Contains(Skill)) continue;
        if (!Asset || !Asset->ValidateInstalled(Error) || !Asset->Definition.MatchesSource(Unit.IdentityId,Unit.SkillSet.CurrentForm) ||
            !Sources.Pin(TEXT("ability"),Skill,const_cast<UOGNativeCombatAbility*>(Asset),Error))
        { if (Error.IsEmpty()) Error=TEXT("A newly earned action has no actual compatible native ability definition."); return false; }
        Out.Abilities.Add(Asset->Definition);
        Asset->Definition.CollectMechanicalEffectReferences(Effects); Asset->Definition.CollectFieldReferences(Fields);
    }
    TArray<UDataAsset*> WorldAssets;
    if (Sources.Library) Sources.Library->List(TEXT("world_ability"),UOGWorldAbilityDefinition::StaticClass(),WorldAssets);
    WorldAssets.Sort([](const UDataAsset& A,const UDataAsset& B)
    {return CastChecked<UOGWorldAbilityDefinition>(&A)->DefinitionId.ToString()<CastChecked<UOGWorldAbilityDefinition>(&B)->DefinitionId.ToString();});
    for (auto* Value:WorldAssets)
    {
        const auto* Asset=CastChecked<UOGWorldAbilityDefinition>(Value);
        if (!SeenSkills.Contains(Asset->Specification.SkillId) || !Asset->Specification.Matches(Unit) ||
            FOGNativeCombatMechanisms::FindForSkill(Unit,Asset->Specification.SkillId)) continue;
        if (Effective.Synthesized.ContainsByPredicate([&](const auto& Derived){return Derived.GetSkillId()==Asset->Specification.SkillId;}))
        { Error=TEXT("A synthesized skill cannot borrow a globally installed World output definition."); return false; }
        if (!Asset->ValidateDefinition(Error) || !Sources.Pin(TEXT("world_ability"),Asset->DefinitionId,
            const_cast<UOGWorldAbilityDefinition*>(Asset),Error)) return false;
        Out.WorldAbilities.Add(Asset->DefinitionId,Asset->Specification);
    }
    if (!MechanicalClosure(Sources,MoveTemp(Effects),MoveTemp(Fields),Out,Error)) return false;
    Ready=true; return true;
}
}

bool FOGEarnedKitBoundaryPreparation::MaterializeVersion(IOGWorldStore& Store,const FOGCombatUnitState& Before,
    const FOGContentId& Version,int64 Tick,FOGOptionalPackageHost* Host,
    FOGNativeEarnedKitAdmission& Out,TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Leases,FString& Error)
{
    // The existing earned-kit resolver must see the actual provisional
    // manifestation and its relocated equipment. Do not discover packages
    // inside this transaction or accept a caller-constructed effective kit.
    auto* Registry=UOGDefinitionLibrary::Get();
    if (!IsInGameThread() || !Registry || !Store.IsWriteTransactionActive() ||
        Version==Before.SkillSet.CurrentForm || !Version.IsValid() || Tick<0)
    { Error=TEXT("A Version needs its owning transaction and already installed kit sources."); return false; }
    const auto Revision=Registry->GetRevision();
    FOGCharacterEffectiveKitProjection Effective;
    if (!FOGCharacterEffectiveKit::Resolve(Store,Before.UnitEntityId,Before.IdentityId,Version,Tick,Host,Effective,Error)) return false;
    const auto* Kit=Cast<UOGCharacterGameplayDefinition>(Registry->Resolve(TEXT("character"),Version));
    if (!Kit || Kit->IdentityId!=Before.IdentityId || Kit->DefinitionId!=Version || !Kit->ValidateDefinition(Error))
    { Error=TEXT("This acquired Version no longer owns its original installed character definition."); return false; }
    // Include the base Version's meters as well as additions from equipment
    // and earned skills. Unlike a battle opening, only explicit late amounts
    // can initialize a meter that was not previously held by this body.
    Effective.Resources.Append(Kit->BattleResources);
    FSources Sources; Sources.Library=Registry; Sources.Host=Host;
    bool Ready=false; FString Deferred;
    if (!Materialize(Before,Effective,Sources,Out,Ready,Deferred,Error)) return false;
    if (!Ready || Out.Skills.CurrentForm!=Version || Registry!=UOGDefinitionLibrary::Get() || Registry->GetRevision()!=Revision)
    { Error=Deferred.IsEmpty()?TEXT("The Version's exact installed kit changed during preparation."):Deferred; return false; }
    Leases=MoveTemp(Sources.Consumers);
    return true;
}

bool FOGEarnedKitBoundaryPreparation::Prepare(IOGWorldStore& Store,const FOGTurnBattle& Committed,
    const FOGEntityId& LastReceipt,int64 Tick,FOGOptionalPackageHost* Host,
    FOGPreparedEarnedKitBoundary& Out,FString& Error)
{
    Out=FOGPreparedEarnedKitBoundary(); Error.Reset();
    if (!IsInGameThread() || !Store.IsOpen() || Store.IsWriteTransactionActive() || Tick<0 || !LastReceipt.IsValid() ||
        Committed.GetState().Status!=EOGTurnBattleStatus::Running)
    { Error=TEXT("Earned kit sources must be prepared from the settled running encounter before its next owning write transaction."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); if (Library) Library->EnsureDiscovered();
    if (!Store.TryGetCanonicalReadStamp(Out.ReadStamp))
    { Error=TEXT("The current World cannot establish a committed earned-kit source observation."); return false; }
    Out.Origin=&Store; Out.DefinitionRevision=Library?Library->GetRevision():-1; Out.WorldTick=Tick;
    Out.ReceiptId=LastReceipt; Out.ExpectedState=Committed.GetState(); Out.LogSequence=Committed.GetLog().GetNextSequence();
    bool Found=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(LastReceipt,Found,Receipt,Error) || !Found || Receipt.WorldTick>Tick)
    { if (Error.IsEmpty()) Error=TEXT("Earned-kit preparation requires its actual previous committed encounter receipt."); return false; }
    for (const auto& Unit:Committed.GetState().Units)
    {
        if (Unit.EffectiveKitAuthorityJson.IsEmpty())
        {
            Out.DeferredReasons.Add(Unit.UnitEntityId,TEXT("This older encounter has no original earned-kit admission witness to preserve; new grants wait for an encounter with that canonical source proof."));
            continue;
        }
        FOGCharacterEffectiveKitProjection Effective;
        if (!FOGCharacterEffectiveKit::Resolve(Store,Unit.UnitEntityId,Unit.IdentityId,Unit.SkillSet.CurrentForm,Tick,Host,Effective,Error)) return false;
        FString Before,After;
        if (!MeaningfulAuthority(Unit.EffectiveKitAuthorityJson,Before,Error) || !MeaningfulAuthority(Effective.AuthorityJson,After,Error)) return false;
        if (FOGNativeCombatMechanisms::MatchesKit(Unit.SkillSet,Effective.Skills) && Before==After) continue;
        FString Boundary;
        if (!Committed.CanApplyEarnedKitAdmission(Unit.UnitEntityId,Boundary))
        { Out.DeferredReasons.Add(Unit.UnitEntityId,Boundary); Out.BoundaryDeferredOwners.Add(Unit.UnitEntityId); continue; }
        FSources Sources; Sources.Library=Library; Sources.Host=Host;
        FOGNativeEarnedKitAdmission Admission; bool Ready=false; FString Deferred;
        if (!Materialize(Unit,Effective,Sources,Admission,Ready,Deferred,Error)) return false;
        if (!Ready) { Out.DeferredReasons.Add(Unit.UnitEntityId,Deferred); continue; }
        Out.Admissions.Add(MoveTemp(Admission));
        for (auto& Consumer:Sources.Consumers) Out.SourceConsumers.Add(MoveTemp(Consumer));
    }
    FOGCanonicalReadStamp After;
    if (!Store.TryGetCanonicalReadStamp(After) || After!=Out.ReadStamp ||
        (Library?Library->GetRevision():-1)!=Out.DefinitionRevision)
    { Error=TEXT("Canonical kit evidence or published definitions changed during source preparation."); return false; }
    Out.bPrepared=true; return true;
}

bool FOGEarnedKitBoundaryPreparation::ValidateTransaction(const IOGWorldStore& Store,const FOGTurnBattle& Committed,
    const FOGEntityId& LastReceipt,int64 Tick,const FOGPreparedEarnedKitBoundary& Prepared,FString& Error)
{
    FOGCanonicalReadStamp Current; const auto* Library=UOGDefinitionLibrary::Get();
    if (!Prepared.bPrepared || Prepared.Origin!=&Store || !Store.IsWriteTransactionActive() ||
        !Store.TryGetActiveTransactionReadStamp(Current) || Current.TransactionDepth!=1 ||
        Current.DatabaseEpoch!=Prepared.ReadStamp.DatabaseEpoch || Current.LocalChanges!=Prepared.ReadStamp.LocalChanges ||
        Current.DataVersion!=Prepared.ReadStamp.DataVersion || Tick!=Prepared.WorldTick || LastReceipt!=Prepared.ReceiptId ||
        (Library?Library->GetRevision():-1)!=Prepared.DefinitionRevision ||
        Committed.GetLog().GetNextSequence()!=Prepared.LogSequence ||
        !FOGTurnBattleState::StaticStruct()->CompareScriptStruct(&Committed.GetState(),&Prepared.ExpectedState,0))
    { Error=TEXT("The earned-kit boundary no longer matches its prepared canonical state, source revisions and settled encounter."); return false; }
    for (const auto& Consumer:Prepared.SourceConsumers)
        if (!Consumer || !Consumer->ValidateResidency(Error)) return false;
    return true;
}
