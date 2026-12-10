#include "Characters/OGCharacterGameplayDefinition.h"
#include "Content/OGSystemBindingComponent.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGNativeCombatPassive.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "Combat/OGCombatResourceDefinition.h"
#include "Combat/OGNativeCombatAbility.h"
UOGCharacterGameplayDefinition::UOGCharacterGameplayDefinition() { System=TEXT("character"); }
bool UOGCharacterGameplayDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("character") || !IdentityId.IsValid() || Skills.CurrentForm!=DefinitionId ||
        Skills.HasDuplicateSkills() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        IdentityId.Value.StartsWith(TEXT("diagnostic:")) || DefinitionId.Value.StartsWith(TEXT("diagnostic:")))
    { Error=TEXT("A character kit requires exact sourced Identity/Version and distinct skills."); return false; }
    TArray<FOGContentId> All=Skills.ActiveSkills; All.Append(Skills.PassiveSkills);
    All.Append(Skills.GetUltimateSkills());
    for (const auto& Skill:All)
        if (!Skill.IsValid() || Skill.Value.StartsWith(TEXT("diagnostic:")))
        { Error=TEXT("Invalid skill in shared character definition."); return false; }
    if (!TurnPolicy.Id.IsEmpty() && (TurnPolicy.System!=TEXT("agent") || !TurnPolicy.Id.IsValid() || TurnPolicy.MinimumVersion<1))
    { Error=TEXT("Character turn policy requires a valid shared agent reference."); return false; }
    if (!SystemBinding.Id.IsEmpty() && (SystemBinding.System!=TEXT("binding") || !SystemBinding.Id.IsValid() || SystemBinding.MinimumVersion<1))
    { Error=TEXT("Character body composition requires an exact shared binding reference."); return false; }
    if (EncounterActionDelay<0 || (EncounterActionDelay>0 &&
        (EncounterBaseStats.MaxHp.GetSign()<=0 || EncounterBaseStats.Attack.GetSign()<0 ||
         EncounterBaseStats.Defense.GetSign()<0 || EncounterBaseStats.Speed<=0)))
    { Error=TEXT("World encounter statistics require a sourced health, speed and action delay."); return false; }
    TSet<FOGContentId> Resources;
    for (const auto& Ref:BattleResources)
    {
        if (Ref.System!=TEXT("combat_resource") || !Ref.Id.IsValid() || Ref.MinimumVersion<1 || Resources.Contains(Ref.Id))
        { Error=TEXT("Character resources must uniquely reference shared combat resource definitions."); return false; }
        Resources.Add(Ref.Id);
    }
    return true;
}
const UOGCharacterGameplayDefinition* UOGCharacterGameplayDefinition::Find(
    const FOGContentId& Identity,const FOGContentId& Version,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Definition=Library?Cast<UOGCharacterGameplayDefinition>(Library->Resolve(TEXT("character"),Version)):nullptr;
    if (!Definition || Definition->IdentityId!=Identity || !Definition->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("No exact shared character kit is installed for this Identity/Version."); return nullptr; }
    return Definition;
}
bool UOGCharacterGameplayDefinition::MatchesKit(const FOGResolvedSkillSet& Kit) const
{
    if (Kit.CurrentForm!=Skills.CurrentForm || Kit.ActiveSkills.Num()!=Skills.ActiveSkills.Num() ||
        Kit.PassiveSkills.Num()!=Skills.PassiveSkills.Num() || !Kit.HasSameUltimates(Skills) ||
        Kit.HasDuplicateSkills()) return false;
    for (const auto& Skill:Skills.ActiveSkills) if (!Kit.ActiveSkills.Contains(Skill)) return false;
    for (const auto& Skill:Skills.PassiveSkills) if (!Kit.PassiveSkills.Contains(Skill)) return false;
    return true;
}

void UOGCharacterGameplayDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out); Out.Append(BattleResources);
    if (TurnPolicy.Id.IsValid()) Out.Add(TurnPolicy);
    if (SystemBinding.Id.IsValid()) Out.Add(SystemBinding);
    // Only the exclusive skills of a compiled mechanism belong to it.
    // Additional authored abilities/passives retain normal dependency admission.
    TArray<FOGContentId> Commands=Skills.ActiveSkills;
    Commands.Append(Skills.GetUltimateSkills());
    for (const auto& Skill:Skills.PassiveSkills)
        if (!FOGNativeCombatMechanisms::FindForSkill(IdentityId,DefinitionId,Skill))
        { FOGDefinitionReference R; R.System=TEXT("passive"); R.Id=Skill; Out.Add(R); }
    for (const auto& Skill:Commands)
        if (!FOGNativeCombatMechanisms::FindForSkill(IdentityId,DefinitionId,Skill))
        { FOGDefinitionReference R; R.System=TEXT("ability"); R.Id=Skill; Out.Add(R); }
}
bool UOGCharacterGameplayDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (SystemBinding.Id.IsValid() && !Cast<UOGSystemBindingDefinition>(Resolve(SystemBinding.System,SystemBinding.Id)))
    { Error=TEXT("Character composition must resolve to its shared native binding class."); return false; }
    if (TurnPolicy.Id.IsValid())
    {
        const auto* Policy=Cast<UOGNativeTurnPolicy>(Resolve(TurnPolicy.System,TurnPolicy.Id));
        if (!Policy || !Policy->MatchesSource(IdentityId,DefinitionId))
        { Error=TEXT("Character turn policy does not accept this source kit."); return false; }
        for (const auto& Rule:Policy->Rules)
            if (!Skills.ActiveSkills.Contains(Rule.SkillId) && !Skills.IsUltimate(Rule.SkillId))
            { Error=TEXT("Shared AI policy references an ability outside this character's actual kit."); return false; }
    }
    TSet<FOGContentId> ResourceIds;
    for (const auto& Ref:BattleResources)
    {
        if (!Cast<UOGCombatResourceDefinition>(Resolve(Ref.System,Ref.Id)))
        { Error=TEXT("Character resource must resolve to the native resource definition class."); return false; }
        ResourceIds.Add(Ref.Id);
    }
    if (const auto* Mechanism=FOGNativeCombatMechanisms::Find(IdentityId,DefinitionId))
        if (!Mechanism->ValidateKit(Skills,Error)) return false;
    TArray<FOGContentId> Commands=Skills.ActiveSkills;
    Commands.Append(Skills.GetUltimateSkills());
    FOGCombatUnitState Source; Source.IdentityId=IdentityId; Source.SkillSet=Skills;
    for (const auto& Skill:Skills.PassiveSkills)
    {
        if (FOGNativeCombatMechanisms::FindForSkill(Source,Skill)) continue;
        const auto* Passive=Cast<UOGNativeCombatPassive>(Resolve(TEXT("passive"),Skill));
        if (!Passive || !Passive->Specification.MatchesSource(Source))
        { Error=TEXT("Every generic passive must resolve to its compatible shared native definition."); return false; }
        for (const auto& Rule:Passive->Specification.Triggers)
            for (const auto& Action:Rule.Trigger.ActionIds)
            {
                const auto* M=FOGNativeCombatMechanisms::FindForSkill(Source,Action);
                if (Rule.SpecializedActionIds.Contains(Action))
                {
                    if (!M || !M->AdmitsReaction(Action))
                    { Error=TEXT("Specialized reaction lacks its exact registered adapter."); return false; }
                    continue;
                }
                if (M)
                { Error=TEXT("Shared passive reaction cannot borrow an exclusive native action without its own executor contract."); return false; }
                Commands.AddUnique(Action);
            }
    }
    for (const auto& Skill:Commands)
    {
        if (FOGNativeCombatMechanisms::FindForSkill(Source,Skill)) continue;
        const auto* Ability=Cast<UOGNativeCombatAbility>(Resolve(TEXT("ability"),Skill));
        if (!Ability || !Ability->Definition.MatchesSource(IdentityId,DefinitionId))
        { Error=TEXT("A character command must resolve to a compatible installed shared skill."); return false; }
        for (const auto* Rows:{&Ability->Definition.ResourceCosts,&Ability->Definition.ResourceChanges})
            for (const auto& Row:*Rows) if (!ResourceIds.Contains(Row.ResourceId))
            { Error=TEXT("A kit skill refers to a battle resource not declared by this character."); return false; }
    }
    return true;
}


namespace
{
struct FOGRegisteredNativeKit
{
    FOGContentId Identity;
    FOGNativeCharacterKitProvider Resolve;
    FOGNativeCharacterBaseStatsProvider ResolveStats;
};
TMap<FOGContentId,FOGRegisteredNativeKit>& NativeCharacterKits()
{
    static TMap<FOGContentId,FOGRegisteredNativeKit> Kits;
    return Kits;
}
}

bool UOGCharacterGameplayDefinition::RegisterNativeKitProvider(const FOGContentId& Identity,
    const FOGContentId& Version,FOGNativeCharacterKitProvider Provider,FOGNativeCharacterBaseStatsProvider StatsProvider)
{
    if (!Identity.IsValid() || !Version.IsValid() || !Provider || NativeCharacterKits().Contains(Version)) return false;
    FOGRegisteredNativeKit Entry; Entry.Identity=Identity; Entry.Resolve=MoveTemp(Provider);
    Entry.ResolveStats=MoveTemp(StatsProvider);
    NativeCharacterKits().Add(Version,MoveTemp(Entry));
    return true;
}

bool UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(const FOGContentId& Identity,const FOGContentId& Version)
{
    const auto* Entry=NativeCharacterKits().Find(Version);
    return Entry && Entry->Identity==Identity && NativeCharacterKits().Remove(Version)==1;
}

bool UOGCharacterGameplayDefinition::ResolveInstalledKit(const FOGContentId& Identity,const FOGContentId& Version,
    FOGResolvedSkillSet& OutSkills,FString& Error)
{
    OutSkills=FOGResolvedSkillSet(); Error.Reset();
    if (const auto* Entry=NativeCharacterKits().Find(Version))
    {
        if (Entry->Identity!=Identity)
        { Error=TEXT("Native kit source does not match the requested Identity/Version."); return false; }
        FOGResolvedSkillSet Candidate;
        if (!Entry->Resolve(Candidate,Error) || Candidate.CurrentForm!=Version || Candidate.HasDuplicateSkills())
        { if (Error.IsEmpty()) Error=TEXT("Registered native kit source failed validation."); return false; }
        TArray<FOGContentId> All=Candidate.ActiveSkills;
        All.Append(Candidate.PassiveSkills); All.Append(Candidate.GetUltimateSkills());
        for (const auto& Skill:All)
            if (!Skill.IsValid() || Skill.Value.StartsWith(TEXT("diagnostic:")))
            { Error=TEXT("Native kit source contains an invalid gameplay skill."); return false; }
        // A composed Version, when actually published, owns the complete
        // authored kit. The native provider remains the required subset and
        // does not generate or grant additional skills by itself.
        if (const auto* Mechanism=FOGNativeCombatMechanisms::Find(Identity,Version);
            Mechanism && Mechanism->ClaimsSkill)
        {
            if (auto* Library=UOGDefinitionLibrary::Get(); Library && Library->Resolve(TEXT("character"),Version))
            {
                const auto* Definition=Find(Identity,Version,Error);
                if (!Definition || !FOGNativeCombatMechanisms::ContainsKit(Definition->Skills,Candidate) ||
                    !Mechanism->ValidateKit(Definition->Skills,Error))
                { if (Error.IsEmpty()) Error=TEXT("Published composition does not preserve the required native kit."); return false; }
                OutSkills=Definition->Skills; return true;
            }
            if (!Mechanism->ValidateKit(Candidate,Error)) return false;
        }
        OutSkills=MoveTemp(Candidate); return true;
    }
    const auto* Definition=Find(Identity,Version,Error);
    if (!Definition) return false;
    OutSkills=Definition->Skills; return true;
}

bool UOGCharacterGameplayDefinition::ResolveInstalledBaseStats(const FOGContentId& Identity,const FOGContentId& Version,
    FOGCombatStats& OutStats,FString& Error)
{
    OutStats=FOGCombatStats(); Error.Reset();
    FOGCombatStats Candidate;
    if (auto* Library=UOGDefinitionLibrary::Get(); Library && Library->Resolve(TEXT("character"),Version))
    {
        const auto* Definition=Find(Identity,Version,Error);
        if (!Definition) return false;
        Candidate=Definition->EncounterBaseStats;
    }
    else
    {
        const auto* Entry=NativeCharacterKits().Find(Version);
        if (!Entry || Entry->Identity!=Identity || !Entry->ResolveStats)
        { Error=TEXT("Exact installed character base statistics are unavailable."); return false; }
        if (!Entry->ResolveStats(Candidate,Error)) return false;
    }
    if (!Candidate.MaxHp.HasValidExactEncoding() || Candidate.MaxHp.GetSign()<=0 ||
        !Candidate.Attack.HasValidExactEncoding() || !Candidate.Defense.HasValidExactEncoding())
    { Error=TEXT("Installed character has no valid exact base health/statistics."); return false; }
    OutStats=MoveTemp(Candidate); return true;
}
