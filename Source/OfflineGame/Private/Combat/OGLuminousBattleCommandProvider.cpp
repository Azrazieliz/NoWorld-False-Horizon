#include "OGLuminousBattleCommandProvider.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGLuminousCanonicalAuthorityBinding.h"
#include "OGLegacyLuminousCombatState.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Combat/OGApprovedLuminousSourceKit.h"
#include "Combat/OGLuminousAlterV1Projection.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FOGContentId Identity(TEXT("character:luminous_valentine.identity"));
const FOGContentId BaseVersion(TEXT("character:luminous_valentine.version_ln_base"));
const FOGContentId AlterVersion(TEXT("character:luminous_valentine.version_alter_v1"));

bool ReadNames(const FString& Text, bool Base, TArray<FString>& Actives, FString& Ultimate, FString& Field, FString& Error)
{
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Root) || !Root)
    { Error=TEXT("Approved combat labels are unavailable."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Root->TryGetArrayField(Base?TEXT("core_skills"):TEXT("actives"),Rows)) return false;
    for (const auto& Value:*Rows)
    {
        const auto Row=Value.IsValid()?Value->AsObject():nullptr; FString Name,Slot;
        if (!Row || !Row->TryGetStringField(TEXT("name"),Name) || Name.IsEmpty()) return false;
        if (Base && (!Row->TryGetStringField(TEXT("slot_type"),Slot) || Slot!=TEXT("active"))) continue;
        Actives.Add(Name);
    }
    const TSharedPtr<FJsonObject>* U=nullptr; const TSharedPtr<FJsonObject>* F=nullptr;
    if (Actives.Num()!=3 || !Root->TryGetObjectField(TEXT("ultimate"),U) ||
        !Root->TryGetObjectField(TEXT("world_fantasm"),F) ||
        !(*U)->TryGetStringField(TEXT("name"),Ultimate) ||
        !(*F)->TryGetStringField(TEXT("name"),Field)) return false;
    return true;
}

bool BuildLuminousCommands(const FOGCombatUnitState& Source,FOGNativeBattleCommandSet& Out,FString& Error,bool Base)
{
    static TMap<FOGContentId,FOGNativeBattleCommandSet> Cached;
    if (!Cached.Contains(Source.SkillSet.CurrentForm))
    {
        FOGNativeBattleCommandSet Set; FOGContentId Field; FString Original;
        if (Base)
        {
            FOGApprovedLuminousSourceKitView Kit;
            if (!FOGApprovedLuminousSourceKit::LoadBaseV6(Kit,Error)) return false;
            Set.ApprovedSkills=Kit.CoreSkills; Field=Kit.WorldFantasmId;
            Set.ResourceLabel=TEXT("Scarlet Reserve"); Set.ResourceCap=Kit.ScarletReserveMax;
            Set.ChargeCap=Kit.UltimateChargeCapPercent; Original=MoveTemp(Kit.AuthoritativeSourceJson);
        }
        else
        {
            FOGLuminousAlterV1Projection Kit;
            if (!FOGLuminousAlterV1Projection::LoadApprovedV1(Kit,Error)) return false;
            Set.ApprovedSkills=Kit.Skills; Field=Kit.WorldFantasmId;
            Set.ResourceLabel=TEXT("Red Tithe"); Set.ResourceCap=Kit.RedTitheMaximum;
            Set.ChargeCap=Kit.UltimateChargeCapPercent; Original=MoveTemp(Kit.AuthoritativeSourceJson);
        }
        TArray<FString> Names; FString Ultimate,Fantasm;
        if (!ReadNames(Original,Base,Names,Ultimate,Fantasm,Error))
        { if (Error.IsEmpty()) Error=TEXT("Exact approved ability names are unavailable."); return false; }
        auto Add=[&Set](FName Id,const FString& Label,const FString& Hint,int32 Slot,
            FOGContentId Skill,FName Branch=NAME_None,FName Mode=NAME_None,bool Field=false,bool Self=false)
        {
            FOGNativeBattleCommand C; C.Id=Id; C.Label=Label; C.Hint=Hint;
            C.ActiveSlot=Slot; C.SkillId=Skill; C.Branch=Branch; C.Mode=Mode;
            C.bFantasm=Field; C.bSelfTarget=Self;
            C.bPreparation=Mode==TEXT("covenant") || Mode==TEXT("revival_prepare");
            Set.Commands.Add(MoveTemp(C));
        };
        for (int32 I=0;I<3;++I)
            Add(FName(*FString::Printf(TEXT("active_%d"),I+1)),Names[I],
                !Base&&I==2?TEXT("Applies to this Manifestation."):TEXT("Select a primary target; field-wide effects expand automatically."),
                I,Set.ApprovedSkills.ActiveSkills[I],NAME_None,NAME_None,false,!Base&&I==2);
        if (Base)
        {
            Add(TEXT("covenant"),Names[2]+TEXT(" / Covenant"),TEXT("Prepare the approved covenant on one living ally."),
                2,Set.ApprovedSkills.ActiveSkills[2],NAME_None,TEXT("covenant"));
            Add(TEXT("ultimate_day"),Ultimate+TEXT(" / Day"),TEXT("The approved allied field restoration."),
                INDEX_NONE,Set.ApprovedSkills.UltimateSkill,TEXT("day"));
            Add(TEXT("revival_prepare"),Ultimate+TEXT(" / Prepare Revival"),TEXT("Prepare revival on one living ally before defeat."),
                INDEX_NONE,Set.ApprovedSkills.UltimateSkill,TEXT("day"),TEXT("revival_prepare"));
            Add(TEXT("ultimate_night"),Ultimate+TEXT(" / Night"),TEXT("The approved hostile field branch."),
                INDEX_NONE,Set.ApprovedSkills.UltimateSkill,TEXT("night"));
        }
        else
        {
            Add(TEXT("ultimate_ruin"),Ultimate+TEXT(" / Ruin"),TEXT("The approved hostile field branch."),
                INDEX_NONE,Set.ApprovedSkills.UltimateSkill,TEXT("ruin"));
            Add(TEXT("ultimate_harvest"),Ultimate+TEXT(" / Hollow Crown"),TEXT("Select one living enemy."),
                INDEX_NONE,Set.ApprovedSkills.UltimateSkill,TEXT("harvest"));
        }
        Add(TEXT("fantasm"),Fantasm,TEXT("Activate the authored World field with its actual resource and Authority requirements."),
            INDEX_NONE,Field,NAME_None,NAME_None,true,true);
        Cached.Add(Source.SkillSet.CurrentForm,MoveTemp(Set));
    }
    Out=Cached[Source.SkillSet.CurrentForm]; return true;
}
}

// All authored execution functions are bound here, independently of command
// presentation. Existing specialized storage/checkpoint compatibility is
// retained until its versioned migration, not duplicated in the new registry.
struct FOGLegacyLuminousCombatMechanism
{
    static FOGNativeCombatMechanism Make(bool bBase)
    {
        FOGNativeCombatMechanism M; M.Identity=Identity; M.Version=bBase?BaseVersion:AlterVersion;
        M.AuthorityId=FOGLuminousCanonicalAuthorityBinding::AuthorityId();
        const auto Version=M.Version;
        M.ValidateKit=[Version](const FOGResolvedSkillSet& Actual,FString& Error)
        {
            FOGResolvedSkillSet Expected;
            if (!UOGCharacterGameplayDefinition::ResolveInstalledKit(Identity,Version,Expected,Error)) return false;
            if (!FOGNativeCombatMechanisms::ContainsKit(Actual,Expected))
            { Error=TEXT("Exact installed native mechanism kit differs."); return false; }
            return true;
        };
        M.ClaimsSkill=[bBase](const FOGContentId& Skill)
        {
            FString Error;
            if (bBase)
            {
                FOGApprovedLuminousSourceKitView Kit;
                return FOGApprovedLuminousSourceKit::LoadBaseV6(Kit,Error) &&
                    (Kit.CoreSkills.ActiveSkills.Contains(Skill) || Kit.CoreSkills.PassiveSkills.Contains(Skill) ||
                     Kit.CoreSkills.IsUltimate(Skill) || Skill==Kit.WorldFantasmId);
            }
            FOGLuminousAlterV1Projection Kit;
            return FOGLuminousAlterV1Projection::LoadApprovedV1(Kit,Error) &&
                (Kit.Skills.ActiveSkills.Contains(Skill) || Kit.Skills.PassiveSkills.Contains(Skill) ||
                 Kit.Skills.IsUltimate(Skill) || Skill==Kit.WorldFantasmId);
        };
        M.SupportsAction=[bBase](const FOGCombatUnitState& Source,const FOGContentId& Skill,FString& Error)
        {
            FOGContentId Fantasm;
            if (bBase)
            {
                FOGApprovedLuminousSourceKitView Kit;
                if (!FOGApprovedLuminousSourceKit::LoadBaseV6(Kit,Error)) return false;
                Fantasm=Kit.WorldFantasmId;
            }
            else
            {
                FOGLuminousAlterV1Projection Kit;
                if (!FOGLuminousAlterV1Projection::LoadApprovedV1(Kit,Error)) return false;
                Fantasm=Kit.WorldFantasmId;
            }
            return Source.SkillSet.ActiveSkills.Contains(Skill) || Source.SkillSet.IsUltimate(Skill) || Skill==Fantasm;
        };
        M.Preflight=[](const FOGTurnBattle& Battle,const FOGResolvedCombatAction& Action,
            const FOGCombatUnitState& Source,FString& Error)
        { return Battle.PrevalidateLuminousActionWithoutSideEffects(Action,Source,Error); };
        M.Execute=[bBase](FOGTurnBattle& Battle,const FOGResolvedCombatAction& Action,
            FOGCombatUnitState& Source,FString& Error)
        {
            return bBase?Battle.ExecuteApprovedLuminousBaseAction(Action,Source,Error):
                Battle.ExecuteApprovedLuminousAlterAction(Action,Source,Error);
        };
        M.ExpandTargets=[](const FOGTurnBattle& Battle,const FOGResolvedCombatAction& Action,
            FOGResolvedCombatAction& Expanded,bool& Area,FString& Error)
        { return Battle.ExpandLuminousFieldTargets(Action,Expanded,Area,Error); };
        M.BeforeSchedule=[](FOGTurnBattle& B,const FOGResolvedCombatAction& A,FOGCombatUnitState& U,int64& D)
        { B.ApplyLuminousBeforeSchedule(A,U,D); };
        M.AfterOwnerAction=[](FOGTurnBattle& B,const FOGResolvedCombatAction& A,FOGCombatUnitState& U)
        { B.ApplyLuminousAfterOwnerAction(A,U); };
        M.ObserveAction=[](FOGTurnBattle& B,const FOGResolvedCombatAction& A,const FOGCombatUnitState& S,const FOGCombatUnitState& O)
        { B.ObserveLuminousAction(A,S,O); };
        M.ReadExactCommandResources=[](const FOGTurnBattle& B,const FOGEntityId& U,int32& R,int32& C,int64& A)
        { return B.ReadLuminousResourceProjection(U,R,C,A); };
        M.AssessTactics=[](const FOGTurnBattle& B,const FOGResolvedCombatAction& A,FOGNativeTacticalAssessment& Out,FString& Error)
        { return B.AssessLuminousTacticalAction(A,Out,Error); };
        return M;
    }
    static FOGNativeCombatAuthority MakeAuthority()
    {
        FOGNativeCombatAuthority A;
        A.Id=FOGLuminousCanonicalAuthorityBinding::AuthorityId();
        A.Version=2; A.MinimumReadableVersion=1;
        A.bLegacySingleProviderCheckpoint=true;
        A.CreateState=[](){ return TUniquePtr<FOGNativeCombatExtensionState>(new FOGLegacyLuminousCombatState()); };
        A.DecodeLegacyV2=[](FArchive& Archive,uint32 Required,FOGTurnBattle& Battle,FString& Error)
        { return FOGLegacyLuminousCombatState::DecodeLegacyV2(Archive,Required,Battle,Error); };
        A.Bind=[](FOGTurnBattle& Battle,IOGWorldStore& Store,const FOGEntityId& Ruler,FString& Error)
        { return FOGLuminousCanonicalAuthorityBinding::Bind(Battle,Store,Ruler,{},Error); };
        A.BarrierReceiptKey=TEXT("dawn_barrier_absorbed");
        A.ModifyIncomingDamage=[](FOGTurnBattle& B,const FOGEntityId& U,FOGLargeNumber& Amount,FOGLargeNumber& Absorbed,FString& Error)
        { return B.ApplyLuminousDamageModifiers(U,Amount,Absorbed,Error); };
        A.ModifyIncomingHealing=[](const FOGTurnBattle& B,const FOGEntityId& U,FOGLargeNumber& Amount)
        { B.ApplyLuminousHealingModifiers(U,Amount); };
        A.ProjectOffensiveStats=[](const FOGTurnBattle& B,const FOGEntityId& U,FOGCombatStats& Stats)
        { B.ApplyLuminousOffensiveModifiers(U,Stats); };
        A.OnDefeat=[](FOGTurnBattle& B,const FOGEntityId& U){ B.ResolveLuminousDefeat(U); };
        return A;
    }
};

bool RegisterLuminousBattleCommandProviders()
{
    if (!UOGCharacterGameplayDefinition::RegisterNativeKitProvider(Identity,BaseVersion,
        [](FOGResolvedSkillSet& Out,FString& Error)
        {
            FOGApprovedLuminousSourceKitView Kit;
            if (!FOGApprovedLuminousSourceKit::LoadBaseV6(Kit,Error)) return false;
            Out=Kit.CoreSkills;
            return Out.CurrentForm==Kit.VersionId && Out.ActiveSkills.Num()==3 &&
                Out.PassiveSkills.Num()==6 && Out.UltimateSkill.IsValid();
        },[](FOGCombatStats& Out,FString& Error)
        {
            FOGApprovedLuminousSourceKitView Kit;
            if (!FOGApprovedLuminousSourceKit::LoadBaseV6(Kit,Error)) return false;
            Out=Kit.RankOneHeroStats; return true;
        })) return false;
    if (!UOGCharacterGameplayDefinition::RegisterNativeKitProvider(Identity,AlterVersion,
        [](FOGResolvedSkillSet& Out,FString& Error)
        {
            FOGLuminousAlterV1Projection Kit;
            if (!FOGLuminousAlterV1Projection::LoadApprovedV1(Kit,Error)) return false;
            Out=Kit.Skills;
            return Out.CurrentForm==Kit.NativeVersionId && Out.ActiveSkills.Num()==3 &&
                Out.PassiveSkills.Num()==6 && Out.UltimateSkill.IsValid();
        },[](FOGCombatStats& Out,FString& Error)
        {
            FOGLuminousAlterV1Projection Kit;
            if (!FOGLuminousAlterV1Projection::LoadApprovedV1(Kit,Error)) return false;
            Out=Kit.HeroLevelOne; return true;
        }))
    {
        UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(Identity,BaseVersion);
        return false;
    }
    if (!FOGNativeBattleCommands::RegisterNativeProvider(Identity,BaseVersion,
        [](const FOGCombatUnitState& Source,FOGNativeBattleCommandSet& Out,FString& Error)
        { return BuildLuminousCommands(Source,Out,Error,true); }))
    {
        UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(Identity,BaseVersion);
        UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(Identity,AlterVersion);
        return false;
    }
    if (!FOGNativeBattleCommands::RegisterNativeProvider(Identity,AlterVersion,
        [](const FOGCombatUnitState& Source,FOGNativeBattleCommandSet& Out,FString& Error)
        { return BuildLuminousCommands(Source,Out,Error,false); }))
    {
        FOGNativeBattleCommands::UnregisterNativeProvider(Identity,BaseVersion);
        UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(Identity,BaseVersion);
        UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(Identity,AlterVersion);
        return false;
    }
    if (!FOGNativeCombatMechanisms::RegisterAuthority(FOGLegacyLuminousCombatMechanism::MakeAuthority()))
    {
        UnregisterLuminousBattleCommandProviders();
        return false;
    }
    if (!FOGNativeCombatMechanisms::Register(FOGLegacyLuminousCombatMechanism::Make(true)))
    {
        UnregisterLuminousBattleCommandProviders();
        return false;
    }
    if (!FOGNativeCombatMechanisms::Register(FOGLegacyLuminousCombatMechanism::Make(false)))
    {
        FOGNativeCombatMechanisms::Unregister(Identity,BaseVersion);
        UnregisterLuminousBattleCommandProviders();
        return false;
    }
    return true;
}

void UnregisterLuminousBattleCommandProviders()
{
    FOGNativeCombatMechanisms::Unregister(Identity,BaseVersion);
    FOGNativeCombatMechanisms::Unregister(Identity,AlterVersion);
    FOGNativeCombatMechanisms::UnregisterAuthority(FOGLuminousCanonicalAuthorityBinding::AuthorityId());
    FOGNativeBattleCommands::UnregisterNativeProvider(Identity,BaseVersion);
    FOGNativeBattleCommands::UnregisterNativeProvider(Identity,AlterVersion);
    UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(Identity,BaseVersion);
    UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(Identity,AlterVersion);
}
