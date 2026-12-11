#include "World/OGInventoryEquipmentService.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGRankService.h"
#include "Progression/OGHigherOrderProgressionService.h"
#include "Combat/OGCombatVitalityService.h"
#include "World/OGItemDurabilityState.h"
#include "World/OGPhysicalItemStack.h"

#include "Content/OGDefinitionLibrary.h"
#include "Objects/OGObjectActionDefinition.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
const FName DevelopmentEvent(TEXT("character.development_applied"));
const TCHAR* CompletedKey = TEXT("completed_development");
const TCHAR* GrantsKey = TEXT("development_stat_grants");

bool ReadState(const FString& Text, TSharedPtr<FJsonObject>& Out, FString& Error)
{
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Out) && Out.IsValid())
        return true;
    Error = TEXT("Character reinforcement state is unreadable; no resources were consumed.");
    return false;
}

FString WriteState(const TSharedRef<FJsonObject>& State)
{
    FString Text;
    FJsonSerializer::Serialize(State, TJsonWriterFactory<>::Create(&Text));
    return Text;
}

bool ReadCompleted(const TSharedPtr<FJsonObject>& State, TArray<FString>& Out, FString& Error)
{
    Out.Reset();
    if (!State->HasField(CompletedKey)) return true;
    const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
    if (!State->TryGetArrayField(CompletedKey, Values))
    { Error = TEXT("Development completion history is malformed."); return false; }
    for (const auto& V : *Values)
    {
        FString Id;
        if (!V.IsValid() || !V->TryGetString(Id) || !FOGContentId(Id).IsValid() || Out.Contains(Id))
        { Error = TEXT("Development completion history contains an invalid or duplicate ID."); return false; }
        Out.Add(Id);
    }
    return true;
}

bool ReadGrants(const TSharedPtr<FJsonObject>& State,
    TMap<FName, FOGLargeNumber>& Out, FString& Error)
{
    Out.Reset();
    if (!State->HasField(GrantsKey)) return true;
    const TSharedPtr<FJsonObject>* Object = nullptr;
    if (!State->TryGetObjectField(GrantsKey, Object) || !Object || !Object->IsValid())
    { Error = TEXT("Earned development stats are malformed."); return false; }
    for (const auto& Pair : (*Object)->Values)
    {
        const TSharedPtr<FJsonObject>* Value = nullptr;
        FString Digits;
        double ExponentNumber=0;
        int64 Significand=0;
        if (!Pair.Value.IsValid() || !Pair.Value->TryGetObject(Value) || !Value || !Value->IsValid() ||
            !(*Value)->TryGetStringField(TEXT("significand"),Digits) ||
            !LexTryParseString(Significand,*Digits) || LexToString(Significand)!=Digits ||
            !(*Value)->TryGetNumberField(TEXT("exponent10"),ExponentNumber) ||
            !FMath::IsFinite(ExponentNumber) || ExponentNumber<MIN_int32 || ExponentNumber>MAX_int32 ||
            static_cast<int32>(ExponentNumber)!=ExponentNumber ||
            Significand<0 || Significand>FOGLargeNumber::MaxSignificand)
        { Error=TEXT("Earned stat grant contains an invalid large number."); return false; }
        FOGLargeNumber Number(Significand,static_cast<int32>(ExponentNumber));
        if ((*Value)->HasField(TEXT("exact_value")))
        {
            FString Exact; FOGLargeNumber Parsed;
            if (!(*Value)->TryGetStringField(TEXT("exact_value"),Exact) ||
                !FOGLargeNumber::TryParseExactString(Exact,Parsed) || Parsed.GetSign()<0 ||
                Parsed.Significand!=Significand || Parsed.Exponent10!=static_cast<int32>(ExponentNumber))
            { Error=TEXT("Exact earned stat disagrees with its stored scientific projection."); return false; }
            Number=MoveTemp(Parsed);
        }
        const FName Key(*Pair.Key);
        if (Key.IsNone() || Out.Contains(Key))
        { Error=TEXT("Earned stat keys are missing or ambiguous."); return false; }
        Out.Add(Key,MoveTemp(Number));
    }
    return true;
}

TSharedRef<FJsonObject> WriteGrants(const TMap<FName, FOGLargeNumber>& Grants)
{
    auto Object = MakeShared<FJsonObject>();
    TArray<FName> Names;
    Grants.GetKeys(Names);
    Names.Sort(FNameLexicalLess());
    for (FName Name : Names)
    {
        const auto& Number = Grants[Name];
        auto Value = MakeShared<FJsonObject>();
        Value->SetStringField(TEXT("significand"), LexToString(Number.Significand));
        Value->SetNumberField(TEXT("exponent10"), Number.Exponent10);
        if (Number.HasExactAccumulation()) Value->SetStringField(TEXT("exact_value"),Number.ToExactString());
        Object->SetObjectField(Name.ToString(), Value);
    }
    return Object;
}

// Length-prefix every field: content labels and arbitrary JSON cannot create
// ambiguous confirmation payloads by containing separator characters.
void FingerprintPart(FString& Text, const FString& Part)
{
    Text += FString::Printf(TEXT("%d:"), Part.Len()) + Part;
}

FString DefinitionFingerprint(const FOGCharacterDevelopmentDefinition& D)
{
    FString Text;
    for (const FString& Part : {D.DevelopmentId.ToString(), D.IdentityId.ToString(),
        D.VersionId.ToString(), D.DisplayName, D.Description, LexToString(D.MinimumLevel),
        D.RequiredRarity.ToString(), D.RequiredReinforcementState.ToString(),
        LexToString(D.ResultLevel), D.ResultRarity.ToString(),
        D.ResultReinforcementState.ToString(), D.bCompletesReinforcement ? FString(TEXT("1")) : FString(TEXT("0"))})
        FingerprintPart(Text, Part);
    for (const auto& Id : D.PrerequisiteDevelopmentIds) FingerprintPart(Text, TEXT("required:") + Id.ToString());
    for (const auto& Id : D.ExcludedDevelopmentIds) FingerprintPart(Text, TEXT("excluded:") + Id.ToString());
    auto Routes = [&Text](const TArray<FOGDevelopmentRouteRequirement>& Values, const TCHAR* Kind)
    {
        for (const auto& R : Values)
        {
            FingerprintPart(Text, Kind);
            FingerprintPart(Text, R.RouteId.ToString());
            FingerprintPart(Text, R.NodeId.ToString());
            FingerprintPart(Text, R.State.ToString());
        }
    };
    Routes(D.RequiredRoutes, TEXT("required_route"));
    Routes(D.GrantedRoutes, TEXT("granted_route"));
    for (const auto& R : D.RequiredFacts)
    {
        FingerprintPart(Text, R.FactKey.ToString());
        FingerprintPart(Text, R.DisplayName);
        FingerprintPart(Text, R.bSubjectIsRuler ? TEXT("ruler") : TEXT("manifestation"));
    }
    for (const auto& Cost : D.Costs)
    {
        FingerprintPart(Text, Cost.ResourceId.ToString());
        FingerprintPart(Text, Cost.DisplayName);
        FingerprintPart(Text, LexToString(Cost.Amount));
    }
    for (const auto& Cost : D.ItemCosts)
    {
        FingerprintPart(Text, TEXT("item_cost"));
        FingerprintPart(Text, Cost.ObjectId.ToString());
        FingerprintPart(Text, Cost.RankId.ToString());
        FingerprintPart(Text, Cost.QualityId.ToString());
        FingerprintPart(Text, LexToString(Cost.InstanceCount));
    }
    if (!D.RequiredAttainedRankId.IsEmpty())
    {
        FingerprintPart(Text,TEXT("attained_rank"));
        FingerprintPart(Text,D.RequiredAttainedRankId.Value);
    }
    if (D.bReopensReinforcement) FingerprintPart(Text,TEXT("reopens_reinforcement"));
    for (const auto& Need : D.RequiredSkills)
        for (const auto& Value : {FString(TEXT("skill")),Need.SkillId.Value,Need.State.ToString(),Need.DisplayName})
            FingerprintPart(Text,Value);
    for (const auto& Need : D.RequiredProficiencies)
        for (const auto& Value : {FString(TEXT("proficiency")),Need.ProficiencyId.Value,Need.GradeId.Value,Need.DisplayName})
            FingerprintPart(Text,Value);
    for (const auto& Need : D.RequiredEquipment)
        for (const auto& Value : {FString(TEXT("equipped")),Need.SlotId.Value,Need.ItemDefinitionId.Value,
            Need.AffinityMilestoneId.Value,Need.DisplayName})
            FingerprintPart(Text,Value);
    FingerprintPart(Text, WriteState(WriteGrants(D.StatGrants)));
    for (const auto& Form : D.GrantedForms) FingerprintPart(Text, Form.ToString());
    return Text;
}

FString Digest(const FString& Text)
{
    FTCHARToUTF8 Utf8(*Text);
    FMD5 Md5;
    Md5.Update(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
    uint8 Bytes[16];
    Md5.Final(Bytes);
    return BytesToHex(Bytes, 16);
}

// Follow the inventory/object-action ownership model: the Ruler and its
// genuine Manifestations share available inputs; equipped instances stay put.
bool PreviewItemCosts(IOGWorldStore& Store, const FOGEntityId& RulerId,
    const TArray<FOGDevelopmentItemCost>& Costs, FOGCharacterDevelopmentPreview& Out,
    FString& Token, FString& Error, TOptional<int64> AsOfWorldTick)
{
    if (Costs.IsEmpty()) return true;
    TArray<FOGEntityId> Owners = {RulerId};
    TArray<FOGCharacterManifestationRecord> Copies;
    if (!Store.ListCharacterManifestationsByOwner(RulerId, Copies, Error)) return false;
    for (const auto& Copy : Copies)
        if (Copy.OwningRulerId == RulerId) Owners.AddUnique(Copy.ManifestationId);
    TArray<FOGItemInstanceRecord> Items;
    TSet<FOGEntityId> Seen;
    for (const auto& Owner : Owners)
    {
        TArray<FOGItemInstanceRecord> Owned;
        if (!Store.ListItemInstancesByOwner(Owner, Owned, Error)) return false;
        for (const auto& Item : Owned)
        {
            if (!Item.ItemId.IsValid() || Item.OwnerEntityId != Owner || Seen.Contains(Item.ItemId))
            { Error = TEXT("Development inventory has inconsistent ownership."); return false; }
            Seen.Add(Item.ItemId);
            Items.Add(Item);
        }
    }
    Items.Sort([](const auto& A, const auto& B)
        { return A.ItemId.ToString() < B.ItemId.ToString(); });
    auto* Library = UOGDefinitionLibrary::Get();
    for (const auto& Cost : Costs)
    {
        FOGDevelopmentItemCostPreview P;
        P.Cost = Cost;
        P.DisplayName = Cost.ObjectId.ToString();
        const auto* Definition = Library
            ? Cast<UOGObjectDefinition>(Library->Resolve(TEXT("object"), Cost.ObjectId)) : nullptr;
        FString DefinitionError;
        if (!Definition || !Definition->ValidateDefinition(DefinitionError))
        {
            Out.MissingRequirements.Add(TEXT("Required item definition unavailable: ") +
                Cost.ObjectId.ToString() + (DefinitionError.IsEmpty() ? FString() : TEXT(" / ") + DefinitionError));
            Out.ItemCosts.Add(MoveTemp(P));
            continue;
        }
        P.DisplayName = Definition->DisplayName.ToString();
        FingerprintPart(Token, P.DisplayName);
        // Exact selectors and catalog uniqueness keep one instance from paying
        // two input rows. Never substitute a rank, quality, or resource balance.
        for (const auto& Item : Items)
        {
            if (Item.DefinitionId != Cost.ObjectId || Item.CurrentRankId != Cost.RankId ||
                Item.QualityId != Cost.QualityId) continue;
            if (AsOfWorldTick.IsSet())
            {
                bool bAvailable=false;
                if (!FOGPhysicalItemStack::ReadAvailableAt(Item,AsOfWorldTick.GetValue(),bAvailable,Error)) return false;
                if (!bAvailable) continue;
            }
            bool Equipped=false;
            FOGEquipmentBindingRecord Binding;
            if (!Store.TryReadEquipmentBindingByItem(Item.ItemId,Equipped,Binding,Error)) return false;
            if (Equipped) continue;
            ++P.AvailableInstances;
            if (P.SelectedInstances.Num() < Cost.InstanceCount) P.SelectedInstances.Add(Item);
        }
        FingerprintPart(Token, LexToString(P.AvailableInstances));
        if (P.AvailableInstances < Cost.InstanceCount)
            Out.MissingRequirements.Add(FString::Printf(TEXT("%s: need %d unequipped instances, have %d (exact rank/quality)."),
                *P.DisplayName, Cost.InstanceCount, P.AvailableInstances));
        for (const auto& Item : P.SelectedInstances)
        {
            FOGContainerContentRecord Placement;
            if (!FOGPhysicalItemStack::Read(Store,Item,Placement,Error)) return false;
            FingerprintPart(Token, Placement.ContainerId.ToString());
            FingerprintPart(Token, LexToString(Placement.Amount));
            TSharedPtr<FJsonObject> History;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Item.HistoryStateJson), History) || !History.IsValid())
            { Error = TEXT("An input item's provenance is unreadable; no assets were consumed."); return false; }
            bool Found = false;
            FName Kind;
            FString State;
            int64 Revision = 0;
            if (!Store.TryReadEntity(Item.ItemId, Found, Kind, State, Revision, Error)) return false;
            if (!Found || Kind != FName(TEXT("item")))
            { Error = TEXT("An input is no longer a canonical item instance."); return false; }
            for (const auto& Part : {Item.ItemId.ToString(), Item.OwnerEntityId.ToString(),
                Item.DefinitionId.ToString(), Item.CurrentRankId.ToString(), Item.QualityId.ToString(),
                Item.DurabilityStateJson, Item.EvolutionStateJson, Item.HistoryStateJson, State, LexToString(Revision)})
                FingerprintPart(Token, Part);
            TArray<FOGItemModifierRecord> Modifiers;
            if (!Store.ListItemModifiers(Item.ItemId, Modifiers, Error)) return false;
            for (const auto& Modifier : Modifiers)
            {
                FingerprintPart(Token, Modifier.ModifierId.ToString());
                FingerprintPart(Token, LexToString(Modifier.Ordinal));
                FingerprintPart(Token, Modifier.StateJson);
            }
        }
        Out.ItemCosts.Add(MoveTemp(P));
    }
    return true;
}

bool PreviewProgressionRequirements(IOGWorldStore& Store, const FOGCharacterManifestationRecord& Manifestation,
    const FOGCharacterDevelopmentDefinition& Definition, FOGCharacterDevelopmentPreview& Out,
    FString& Token, FString& Error, TOptional<int64> AsOfWorldTick)
{
    const FOGEntityId& Copy = Manifestation.ManifestationId;
    const FOGCharacterProgressionService Progression(Store);
    TArray<FOGEntitySkillRecord> Skills;
    if (!Definition.RequiredSkills.IsEmpty() && !Store.ListEntitySkills(Copy,Skills,Error)) return false;
    for (const auto& Need : Definition.RequiredSkills)
    {
        const auto* Skill = Skills.FindByPredicate([&](const FOGEntitySkillRecord& Row)
            { return Row.OwnerEntityId == Copy && Row.SkillId == Need.SkillId; });
        bool bMatches = Skill && Skill->CurrentState == Need.State;
        if (Skill && AsOfWorldTick.IsSet() &&
            !Progression.ReadSkillStateAt(*Skill,Need.State,AsOfWorldTick.GetValue(),bMatches,Error))
            return false;
        if (!bMatches)
            Out.MissingRequirements.Add(Need.DisplayName);
        else
            Out.EarliestWorldTick = FMath::Max(Out.EarliestWorldTick,
                Skill->bHasStateObservedWorldTick ? Skill->StateObservedWorldTick : Skill->LearnedWorldTick);
        FingerprintPart(Token,LexToString(Skill != nullptr));
        if (Skill)
            for (const auto& Value : {Skill->CurrentState.ToString(),LexToString(Skill->LearnedWorldTick),
                Skill->bHasStateObservedWorldTick ? LexToString(Skill->StateObservedWorldTick) : FString(TEXT("unset")),
                Skill->DevelopmentStateJson})
                FingerprintPart(Token,Value);
    }
    for (const auto& Need : Definition.RequiredProficiencies)
    {
        bool bFound = false;
        FOGEquipmentProficiencyRecord Proficiency;
        if (!FOGInventoryEquipmentService(Store).ReadVerifiedProficiency(Copy,Need.ProficiencyId,bFound,Proficiency,Error)) return false;
        if (!bFound || Proficiency.OwnerEntityId != Copy || Proficiency.ProficiencyId != Need.ProficiencyId ||
            Proficiency.GradeId != Need.GradeId)
            Out.MissingRequirements.Add(Need.DisplayName);
        else
            Out.EarliestWorldTick = FMath::Max(Out.EarliestWorldTick, Proficiency.UpdatedWorldTick);
        FingerprintPart(Token,LexToString(bFound));
        if (bFound)
            for (const auto& Value : {Proficiency.GradeId.Value,LexToString(Proficiency.ProficiencyValue),
                LexToString(Proficiency.UpdatedWorldTick),Proficiency.StateJson})
                FingerprintPart(Token,Value);
    }
    for (const auto& Need : Definition.RequiredEquipment)
    {
        bool bBound = false;
        FOGEquipmentBindingRecord Binding;
        if (!Store.TryReadEquipmentBinding(Copy,Need.SlotId,bBound,Binding,Error)) return false;
        FingerprintPart(Token,LexToString(bBound));
        if (!bBound)
        {
            Out.MissingRequirements.Add(Need.DisplayName);
            continue;
        }
        bool bFound = false;
        FOGItemInstanceRecord Item;
        if (!Store.TryReadItemInstance(Binding.ItemId,bFound,Item,Error)) return false;
        for (const auto& Value : {Binding.ItemId.ToString(),Binding.StateJson,LexToString(bFound),
            Item.OwnerEntityId.ToString(),Item.DefinitionId.Value,Item.CurrentRankId.Value,Item.QualityId.Value,
            Item.DurabilityStateJson,Item.EvolutionStateJson,LexToString(Item.CreatedWorldTick),Item.HistoryStateJson})
            FingerprintPart(Token,Value);
        const bool bOwnedEquippedItem = bFound && Binding.WearerEntityId == Copy && Binding.SlotId == Need.SlotId &&
            Item.ItemId == Binding.ItemId && Item.DefinitionId == Need.ItemDefinitionId &&
            (Item.OwnerEntityId == Copy || Item.OwnerEntityId == Manifestation.OwningRulerId);
        if (!bOwnedEquippedItem)
        {
            Out.MissingRequirements.Add(Need.DisplayName);
            continue;
        }
        // A per-slot read alone cannot establish physical custody after a
        // legacy/imported duplicate. Use the same reverse proof as body projection.
        bool bUniqueBinding = false;
        FOGEquipmentBindingRecord ExactBinding;
        if (!Store.TryReadEquipmentBindingByItem(Item.ItemId,bUniqueBinding,ExactBinding,Error)) return false;
        if (!bUniqueBinding || ExactBinding.WearerEntityId != Copy || ExactBinding.SlotId != Need.SlotId ||
            ExactBinding.StateJson != Binding.StateJson)
        {
            Out.MissingRequirements.Add(Need.DisplayName);
            continue;
        }
        TArray<FOGContainerContentRecord> Stowed;
        if (!Store.ListContainerPlacementsForItem(Item.ItemId,Stowed,Error)) return false;
        bool bAvailable=true;
        if (AsOfWorldTick.IsSet() &&
            !FOGPhysicalItemStack::ReadAvailableAt(Item,AsOfWorldTick.GetValue(),bAvailable,Error)) return false;
        if (!Stowed.IsEmpty() || !bAvailable)
        {
            Out.MissingRequirements.Add(Need.DisplayName);
            continue;
        }
        FOGItemDurabilityState Condition;
        if (!FOGItemDurabilityState::Read(Item.DurabilityStateJson,Condition,Error)) return false;
        if (!Condition.IsUsable())
        {
            Out.MissingRequirements.Add(Need.DisplayName);
            continue;
        }
        if (!Need.AffinityMilestoneId.IsEmpty())
        {
            FOGItemOwnerAffinityRecord Affinity;
            if (!Store.TryReadItemOwnerAffinity(Item.ItemId,Copy,bFound,Affinity,Error)) return false;
            if (!bFound || Affinity.ItemId != Item.ItemId || Affinity.OwnerEntityId != Copy ||
                Affinity.MilestoneId != Need.AffinityMilestoneId)
                Out.MissingRequirements.Add(Need.DisplayName);
            else
                Out.EarliestWorldTick = FMath::Max(Out.EarliestWorldTick, Affinity.UpdatedWorldTick);
            FingerprintPart(Token,LexToString(bFound));
            if (bFound)
                for (const auto& Value : {Affinity.MilestoneId.Value,LexToString(Affinity.AffinityValue),
                    LexToString(Affinity.UpdatedWorldTick),Affinity.StateJson})
                    FingerprintPart(Token,Value);
        }
    }
    return true;
}

bool AddStatGrants(FOGCombatStats& Stats, const TMap<FName, FOGLargeNumber>& Grants, FString& Error)
{
    FOGCombatStats Candidate = Stats;
    for (const auto& Pair : Grants)
    {
        if (Pair.Value.GetSign()<0 || !Pair.Value.HasValidExactEncoding())
        { Error=TEXT("Earned reinforcement contains an invalid or negative stat grant."); return false; }
        FOGLargeNumber* Large=Pair.Key==TEXT("max_hp")?&Candidate.MaxHp:
            Pair.Key==TEXT("attack")?&Candidate.Attack:Pair.Key==TEXT("defense")?&Candidate.Defense:nullptr;
        if (Large)
        {
            FOGLargeNumber Sum;
            if (!FOGLargeNumber::TryAccumulate(*Large,Pair.Value,Sum))
            { Error=TEXT("Earned stat projection exceeds the exact state representation."); return false; }
            *Large=MoveTemp(Sum);
        }
        else
        {
            int32* Field = nullptr;
#define OG_DEV_STAT(StatLiteral, Member) if (Pair.Key == TEXT(StatLiteral)) Field = &Candidate.Member
            OG_DEV_STAT("speed", Speed);
            else OG_DEV_STAT("crit_rate_bps", CritRateBps);
            else OG_DEV_STAT("crit_damage_bonus_bps", CritDamageBonusBps);
            else OG_DEV_STAT("crit_rate_resistance_bps", CritRateResistanceBps);
            else OG_DEV_STAT("crit_damage_resistance_bps", CritDamageResistanceBps);
            else OG_DEV_STAT("hit_bps", HitBps);
            else OG_DEV_STAT("dodge_bps", DodgeBps);
            else OG_DEV_STAT("block_rate_bps", BlockRateBps);
            else OG_DEV_STAT("block_reduction_bps", BlockReductionBps);
            else OG_DEV_STAT("defense_penetration_bps", DefensePenetrationBps);
            else OG_DEV_STAT("damage_dealt_multiplier_bps", DamageDealtMultiplierBps);
            else OG_DEV_STAT("damage_taken_multiplier_bps", DamageTakenMultiplierBps);
            else OG_DEV_STAT("true_damage_resistance_bps", TrueDamageResistanceBps);
#undef OG_DEV_STAT
            int32 Value=0;
            if (!Field || !Pair.Value.TryToInt32Exact(Value) || Value<0)
            { Error=TEXT("Earned reinforcement stat is unknown, fractional or exceeds its integer representation."); return false; }
            if (static_cast<int64>(*Field)+Value>MAX_int32)
            { Error=TEXT("Reinforcement would overflow a combat stat."); return false; }
            *Field+=Value;
        }
    }
    Stats = Candidate;
    return true;
}
}

namespace
{
bool RequireCanonicalDevelopmentBody(IOGWorldStore& Store, const FOGEntityId& ManifestationId,
    const FOGCharacterManifestationRecord& Copy, FString& Error)
{
    bool Found = false;
    FName Kind;
    FString State;
    int64 Revision = 0;
    if (!Store.TryReadEntity(ManifestationId, Found, Kind, State, Revision, Error)) return false;
    if (Found && Kind == TEXT("character_manifestation") && Copy.ManifestationId == ManifestationId)
        return true;
    Error = TEXT("Development requires an exact canonical Manifestation body.");
    return false;
}
}

bool FOGCharacterDevelopmentService::Preview(const FOGEntityId& RulerId,
    const FOGEntityId& ManifestationId, const FOGCharacterDevelopmentDefinition& D,
    FOGCharacterDevelopmentPreview& Out, FString& Error, TOptional<int64> AsOfWorldTick) const
{
    Out = FOGCharacterDevelopmentPreview();
    Error.Reset();
    if (!FOGCharacterDevelopmentCatalog::ValidateDefinition(D, Error)) return false;
    // Catalog validation also applies to native callers. Prerequisite graph
    // links are validated at catalog admission; each row is validated here.
    if (!Store.IsOpen() || !RulerId.IsValid() || !ManifestationId.IsValid() ||
        !D.DevelopmentId.IsValid() || !D.IdentityId.IsValid() || !D.VersionId.IsValid())
    { Error = TEXT("A valid owned character and installed development choice are required."); return false; }
    bool OwnerFound = false;
    FName OwnerKind;
    FString OwnerState;
    int64 OwnerRevision = 0;
    if (!Store.TryReadEntity(RulerId, OwnerFound, OwnerKind, OwnerState, OwnerRevision, Error)) return false;
    if (!OwnerFound || OwnerKind != FName(TEXT("ruler")) ||
        OwnerState.Contains(TEXT("\"diagnosticFixture\"")))
    { Error = TEXT("Development requires a real stored Ruler."); return false; }
    bool Found = false;
    FOGCharacterManifestationRecord M;
    if (!Store.TryReadCharacterManifestation(ManifestationId, Found, M, Error)) return false;
    if (!Found || M.OwningRulerId != RulerId || M.IdentityId != D.IdentityId ||
        M.ActiveVersionId != D.VersionId || !M.IsLiveLifecycle())
    { Error = TEXT("Development choice does not belong to this active owned Manifestation."); return false; }
    if (!RequireCanonicalDevelopmentBody(Store, ManifestationId, M, Error)) return false;
    if (AsOfWorldTick.IsSet() && !FOGCharacterProgressionService::ValidateCurrentVersionAt(
            Store,M,AsOfWorldTick.GetValue(),Error)) return false;
    FOGManifestationReinforcementRecord R;
    if (!Store.TryReadManifestationReinforcement(ManifestationId, Found, R, Error)) return false;
    if (Found && AsOfWorldTick.IsSet() &&
        (R.UpdatedWorldTick<0 || R.UpdatedWorldTick>AsOfWorldTick.GetValue()))
    { Error=TEXT("The current reinforcement state cannot qualify an earlier development."); return false; }
    if (!Found) R.ManifestationId = ManifestationId;
    TSharedPtr<FJsonObject> State;
    TArray<FString> Completed;
    if (!ReadState(R.StateJson, State, Error) || !ReadCompleted(State, Completed, Error)) return false;

    FOGEntityRankStateRecord Rank;
    bool HasRank = false;
    if (!Store.TryReadEntityRankState(ManifestationId,HasRank,Rank,Error)) return false;
    if (HasRank && AsOfWorldTick.IsSet() &&
        !FOGRankService::ValidateObservationTick(Rank,AsOfWorldTick.GetValue(),Error)) return false;
    const int32 AttainedLevel = HasRank ? Rank.AttainedLevel : M.Level;

    Out.DevelopmentId = D.DevelopmentId;
    Out.ManifestationId = ManifestationId;
    Out.DisplayName = D.DisplayName;
    Out.Description = D.Description;
    Out.Current = M;
    Out.EarliestWorldTick = M.AcquisitionWorldTick;
    Out.Result = M;
    // The Manifestation level mirrors the attained rank record when present.
    Out.Current.Level = AttainedLevel;
    Out.Result.Level = AttainedLevel;
    Out.CurrentReinforcementState = R.ReinforcementState;
    Out.ResultReinforcementState = D.ResultReinforcementState.IsNone() ? R.ReinforcementState : D.ResultReinforcementState;
    Out.bCurrentlyMaxReinforced = R.bMaxReinforced;
    Out.bResultMaxReinforced = !D.bReopensReinforcement && (R.bMaxReinforced || D.bCompletesReinforcement);
    if (D.bReopensReinforcement && !R.bMaxReinforced)
        Out.MissingRequirements.Add(TEXT("Complete the current reinforcement ceiling first."));
    Out.StatGrants = D.StatGrants;
    Out.GrantedRoutes = D.GrantedRoutes;
    Out.GrantedForms = D.GrantedForms;
    Out.bAlreadyCompleted = Completed.Contains(D.DevelopmentId.ToString());
    if (Out.bAlreadyCompleted) Out.MissingRequirements.Add(TEXT("This development is already completed by this copy."));
    if (AttainedLevel < D.MinimumLevel)
        Out.MissingRequirements.Add(FString::Printf(TEXT("Requires attained level %d."), D.MinimumLevel));
    if (!D.RequiredAttainedRankId.IsEmpty() && (!HasRank || Rank.AttainedRankId != D.RequiredAttainedRankId))
        Out.MissingRequirements.Add(TEXT("Requires attained Rank ") + D.RequiredAttainedRankId.Value);
    if (!D.RequiredRarity.IsNone() && M.CurrentRarity != D.RequiredRarity)
        Out.MissingRequirements.Add(TEXT("Requires rarity ") + D.RequiredRarity.ToString());
    if (!D.RequiredReinforcementState.IsNone() && R.ReinforcementState != D.RequiredReinforcementState)
        Out.MissingRequirements.Add(TEXT("Requires development stage ") + D.RequiredReinforcementState.ToString());
    if (D.ResultLevel != 0)
    {
        // A lower authored level floor cannot regress an already developed
        // copy, nor make every old tier break the entire options screen.
        Out.Result.Level = FMath::Max(AttainedLevel, D.ResultLevel);
    }
    if (!D.ResultRarity.IsNone())
    {
        const TArray<FName> Rarities = {TEXT("R"), TEXT("SR"), TEXT("SSR"), TEXT("UR"), TEXT("LR"), TEXT("MR")};
        const int32 From = Rarities.IndexOfByKey(M.CurrentRarity);
        const int32 To = Rarities.IndexOfByKey(D.ResultRarity);
        if (D.ResultRarity == M.CurrentRarity || (From != INDEX_NONE && To >= From))
            Out.Result.CurrentRarity = D.ResultRarity;
        else Out.MissingRequirements.Add(TEXT("Current Rarity already exceeds or differs from this authored promotion."));
    }
    for (const auto& Id : D.PrerequisiteDevelopmentIds)
        if (!Completed.Contains(Id.ToString())) Out.MissingRequirements.Add(TEXT("Complete ") + Id.ToString());
    for (const auto& Id : D.ExcludedDevelopmentIds)
        if (Completed.Contains(Id.ToString())) Out.MissingRequirements.Add(TEXT("Incompatible with completed choice ") + Id.ToString());
    TArray<FOGManifestationRouteNodeRecord> Routes;
    if (!D.RequiredRoutes.IsEmpty() && !Store.ListManifestationRouteNodes(ManifestationId, Routes, Error)) return false;
    FString TokenInput = DefinitionFingerprint(D);
    for (const auto& Required : D.RequiredRoutes)
    {
        const auto* Evidence = Routes.FindByPredicate([&Required](const FOGManifestationRouteNodeRecord& Node)
            { return Node.RouteId == Required.RouteId && Node.NodeId == Required.NodeId; });
        if (Evidence && AsOfWorldTick.IsSet() &&
            !FOGCharacterProgressionService::ValidateCurrentRouteAt(*Evidence,AsOfWorldTick.GetValue(),Error)) return false;
        const bool Qualified=Evidence && Evidence->State==Required.State;
        FingerprintPart(TokenInput, Qualified ? TEXT("required_route_present") : TEXT("required_route_absent"));
        if (!Qualified)
        {
            Out.MissingRequirements.Add(TEXT("Requires route ") + Required.NodeId.ToString() + TEXT(" / ") + Required.State.ToString());
            continue;
        }
        // An admitted prerequisite cannot qualify an earlier reviewed action.
        // Undated legacy nodes still satisfy their existing state-only contract.
        if (Evidence->bHasEnteredWorldTick)
            Out.EarliestWorldTick = FMath::Max(Out.EarliestWorldTick, Evidence->EnteredWorldTick);
        if (Evidence->bHasCompletedWorldTick)
            Out.EarliestWorldTick = FMath::Max(Out.EarliestWorldTick, Evidence->CompletedWorldTick);
        FingerprintPart(TokenInput, Evidence->bHasEnteredWorldTick ? LexToString(Evidence->EnteredWorldTick) : TEXT("unset"));
        FingerprintPart(TokenInput, Evidence->bHasCompletedWorldTick ? LexToString(Evidence->CompletedWorldTick) : TEXT("unset"));
        FingerprintPart(TokenInput, Evidence->StateJson);
    }
    for (const auto& Required : D.RequiredFacts)
    {
        TArray<FOGWorldEvent> Events;
        if (!Store.ListWorldEvents(Required.bSubjectIsRuler ? RulerId : ManifestationId,
            Required.FactKey, false, 1, Events, Error)) return false;
        FingerprintPart(TokenInput,LexToString(Events.Num()));
        if (Events.IsEmpty())
            Out.MissingRequirements.Add(Required.DisplayName);
        else
        {
            Out.EarliestWorldTick = FMath::Max(Out.EarliestWorldTick, Events[0].WorldTick);
            FingerprintPart(TokenInput,Events[0].EventId.ToString());
            FingerprintPart(TokenInput,LexToString(Events[0].WorldTick));
        }
    }
    FingerprintPart(TokenInput, OwnerState);
    FingerprintPart(TokenInput, LexToString(OwnerRevision));
    if (!PreviewProgressionRequirements(Store,M,D,Out,TokenInput,Error,AsOfWorldTick) ||
        !PreviewItemCosts(Store,RulerId,D.ItemCosts,Out,TokenInput,Error,AsOfWorldTick)) return false;
    for (const auto& Cost : D.Costs)
    {
        FOGDevelopmentCostPreview P;
        P.Cost = Cost;
        if (!Cost.ResourceId.IsValid() || Cost.Amount <= 0)
        { Error = TEXT("Development contains an invalid resource cost."); return false; }
        if (!Store.TryReadResourceBalance(RulerId, Cost.ResourceId, Found, P.Balance, Error, AsOfWorldTick)) return false;
        if (!Found) P.Balance = 0;
        if (P.Balance < Cost.Amount) Out.MissingRequirements.Add(FString::Printf(TEXT("%s: need %lld, have %lld"),
            Cost.DisplayName.IsEmpty() ? *Cost.ResourceId.ToString() : *Cost.DisplayName, Cost.Amount, P.Balance));
        FingerprintPart(TokenInput, LexToString(P.Balance));
        Out.Costs.Add(P);
    }
    // Grants overwrite route/form state. Capture those destination records too,
    // so confirmation cannot silently overwrite progression earned after review.
    if (!D.GrantedRoutes.IsEmpty() && D.RequiredRoutes.IsEmpty() &&
        !Store.ListManifestationRouteNodes(ManifestationId, Routes, Error)) return false;
    for (const auto& Grant : D.GrantedRoutes)
    {
        const auto* Previous = Routes.FindByPredicate([&](const auto& Node)
            { return Node.RouteId == Grant.RouteId && Node.NodeId == Grant.NodeId; });
        FingerprintPart(TokenInput, Previous ? TEXT("route_present") : TEXT("route_absent"));
        if (Previous)
        {
            if (AsOfWorldTick.IsSet() &&
                !FOGCharacterProgressionService::ValidateCurrentRouteAt(*Previous,AsOfWorldTick.GetValue(),Error)) return false;
            FingerprintPart(TokenInput, Previous->State.ToString());
            FingerprintPart(TokenInput, Previous->StateJson);
            FingerprintPart(TokenInput, Previous->bHasEnteredWorldTick ? LexToString(Previous->EnteredWorldTick) : TEXT("unset"));
            FingerprintPart(TokenInput, Previous->bHasCompletedWorldTick ? LexToString(Previous->CompletedWorldTick) : TEXT("unset"));
        }
    }
    if (!D.GrantedForms.IsEmpty())
    {
        TArray<FOGManifestationFormRecord> Forms;
        if (!Store.ListManifestationForms(ManifestationId, Forms, Error)) return false;
        for (const auto& Id : D.GrantedForms)
        {
            const auto* Previous = Forms.FindByPredicate([&](const auto& Form) { return Form.FormId == Id; });
            FingerprintPart(TokenInput, Previous ? TEXT("form_present") : TEXT("form_absent"));
            if (Previous)
            {
                FingerprintPart(TokenInput, Previous->State.ToString());
                FingerprintPart(TokenInput, Previous->StateJson);
                FingerprintPart(TokenInput, LexToString(Previous->UnlockedWorldTick));
            }
        }
    }
    TMap<FName, FOGLargeNumber> Grants;
    if (!ReadGrants(State, Grants, Error)) return false;
    Out.CurrentEarnedStats = Grants;
    for (const auto& Grant:D.StatGrants)
    {
        auto& Value=Grants.FindOrAdd(Grant.Key); FOGLargeNumber Sum;
        if (!FOGLargeNumber::TryAccumulate(Value,Grant.Value,Sum))
        { Error=TEXT("Earned grant cannot be retained in the exact state representation."); return false; }
        Value=MoveTemp(Sum);
    }
    Out.ResultEarnedStats = Grants;
    FOGCombatStats ValidateStats;
    if (!AddStatGrants(ValidateStats, Grants, Error)) return false;
    FingerprintPart(TokenInput, RulerId.ToString());
    FingerprintPart(TokenInput, ManifestationId.ToString());
    FingerprintPart(TokenInput, LexToString(M.Level));
    FingerprintPart(TokenInput, M.CurrentRarity.ToString());
    FingerprintPart(TokenInput, M.ProgressionStateJson);
    FingerprintPart(TokenInput, R.StateJson);
    FingerprintPart(TokenInput, R.ReinforcementState.ToString());
    FingerprintPart(TokenInput, LexToString(R.UpdatedWorldTick));
    FingerprintPart(TokenInput, R.bMaxReinforced ? TEXT("max") : TEXT("developing"));
    FingerprintPart(TokenInput, HasRank ? TEXT("rank_present") : TEXT("rank_absent"));
    if (HasRank)
    {
        for (const FString& Part : {Rank.AttainedRankId.ToString(), LexToString(Rank.AttainedLevel),
            Rank.EffectiveRankId.ToString(), LexToString(Rank.EffectiveLevel),
            Rank.PeakRankId.ToString(), LexToString(Rank.PeakLevel),
            LexToString(Rank.UpdatedWorldTick), Rank.StateJson})
            FingerprintPart(TokenInput, Part);
    }
    Out.ConfirmationToken = Digest(TokenInput);
    Out.bCanApply = Out.MissingRequirements.IsEmpty();
    return true;
}

bool FOGCharacterDevelopmentService::Apply(const FOGEntityId& RulerId,
    const FOGEntityId& ManifestationId, const FOGCharacterDevelopmentDefinition& D,
    const FString& Token, const FOGEntityId& RequestId, int64 Tick,
    bool& bOutAlreadyApplied, FString& Error)
{
    bOutAlreadyApplied = false;
    Error.Reset();
    if (!IsInGameThread() || !RequestId.IsValid() || Token.IsEmpty() || Tick < 0)
    { Error = TEXT("An explicit reviewed development request is required."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    auto Fail = [&]() { FString RollbackError; Store.RollbackTransaction(RollbackError); return false; };
    bool Found = false;
    FOGWorldEvent Existing;
    if (!Store.TryReadWorldEvent(RequestId, Found, Existing, Error)) return Fail();
    if (Found)
    {
        TSharedPtr<FJsonObject> Receipt;
        FString Owner, Choice, Confirmed;
        if (!ReadState(Existing.PayloadJson, Receipt, Error) || Existing.EventType != DevelopmentEvent ||
            Existing.PrimaryEntity != ManifestationId ||
            !Receipt->TryGetStringField(TEXT("ruler_id"), Owner) || Owner != RulerId.ToString() ||
            !Receipt->TryGetStringField(TEXT("development_id"), Choice) || Choice != D.DevelopmentId.ToString() ||
            !Receipt->TryGetStringField(TEXT("confirmation_token"), Confirmed) || Confirmed != Token)
        { Error = TEXT("This request ID already belongs to a different canonical action."); return Fail(); }
        if (!Store.CommitTransaction(Error)) return Fail();
        bOutAlreadyApplied = true;
        return true;
    }
    FOGCharacterDevelopmentPreview Quote;
    if (!Preview(RulerId, ManifestationId, D, Quote, Error, Tick)) return Fail();
    if (!Quote.bCanApply || Quote.ConfirmationToken != Token)
    { Error = Quote.bCanApply ? TEXT("Character, costs or content changed. Review the upgrade again.") : FString::Join(Quote.MissingRequirements, TEXT("\n")); return Fail(); }
    if (Tick < Quote.EarliestWorldTick)
    { Error = TEXT("Development cannot precede the Manifestation acquisition or its exact causal evidence."); return Fail(); }
    FOGOwnedVitalityTransition Vitality;
    if (!FOGCombatVitalityService(Store).CaptureOwnedStatTransition(ManifestationId,nullptr,Vitality,Error,Tick))
        return Fail();
    for (const auto& Cost : Quote.Costs)
        if (!Store.SetResourceBalance(RulerId, Cost.Cost.ResourceId, Cost.Balance - Cost.Cost.Amount, Error, Tick)) return Fail();
    TArray<TSharedPtr<FJsonValue>> ConsumedItems;
    for (const auto& Cost : Quote.ItemCosts)
        for (const auto& Selected : Cost.SelectedInstances)
        {
            auto Item = Selected;
            bool bAvailable=false;
            if (!FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,bAvailable,Error)) return Fail();
            if (!bAvailable)
            { Error=TEXT("Development cannot consume an item from after the reviewed World tick."); return Fail(); }
            FOGContainerContentRecord Placement;
            if (!FOGPhysicalItemStack::Read(Store,Item,Placement,Error)) return Fail();
            TSharedPtr<FJsonObject> History;
            if (!ReadState(Item.HistoryStateJson, History, Error)) return Fail();
            History->SetStringField(TEXT("consumed_by_development_event"), RequestId.ToString());
            History->SetStringField(FOGPhysicalItemStack::MutationTickField,LexToString(Tick));
            Item.HistoryStateJson = WriteState(History.ToSharedRef());
            Item.OwnerEntityId = FOGEntityId();
            if (!Store.DeleteContainerContentsForItem(Item.ItemId, Error) ||
                !Store.DeleteEquipmentBindingsForItem(Item.ItemId, Error) ||
                !Store.UpsertItemInstance(Item, Tick, Error)) return Fail();
            auto Change = MakeShared<FJsonObject>();
            Change->SetStringField(TEXT("item_id"), Item.ItemId.ToString());
            Change->SetStringField(TEXT("object_id"), Item.DefinitionId.ToString());
            Change->SetStringField(TEXT("rank_id"), Item.CurrentRankId.ToString());
            Change->SetStringField(TEXT("quality_id"), Item.QualityId.ToString());
            Change->SetStringField(TEXT("owner_before"), Selected.OwnerEntityId.ToString());
            Change->SetStringField(TEXT("units_exact"),LexToString(Placement.Amount));
            if (Placement.ContainerId.IsValid())
                Change->SetStringField(TEXT("source_container_id"),Placement.ContainerId.ToString());
            ConsumedItems.Add(MakeShared<FJsonValueObject>(Change));
        }
    FOGManifestationReinforcementRecord R;
    if (!Store.TryReadManifestationReinforcement(ManifestationId, Found, R, Error)) return Fail();
    if (Found && Tick < R.UpdatedWorldTick)
    { Error = TEXT("Development cannot precede the saved progression history."); return Fail(); }
    R.ManifestationId = ManifestationId;
    TSharedPtr<FJsonObject> State;
    TArray<FString> Completed;
    TMap<FName, FOGLargeNumber> Grants;
    if (!ReadState(R.StateJson, State, Error) || !ReadCompleted(State, Completed, Error) || !ReadGrants(State, Grants, Error)) return Fail();
    Completed.Add(D.DevelopmentId.ToString());
    TArray<TSharedPtr<FJsonValue>> CompletedJson;
    for (const auto& Id : Completed) CompletedJson.Add(MakeShared<FJsonValueString>(Id));
    State->SetArrayField(CompletedKey, CompletedJson);
    for (const auto& Grant:D.StatGrants)
    {
        auto& Value=Grants.FindOrAdd(Grant.Key); FOGLargeNumber Sum;
        if (!FOGLargeNumber::TryAccumulate(Value,Grant.Value,Sum))
        { Error=TEXT("Earned grant cannot be retained in the exact state representation."); return Fail(); }
        Value=MoveTemp(Sum);
    }
    State->SetObjectField(GrantsKey, WriteGrants(Grants));
    State->SetStringField(TEXT("last_development_request"), RequestId.ToString());
    if (R.bMaxReinforced || Quote.bResultMaxReinforced)
        State->SetBoolField(TEXT("ever_max_reinforced"),true);
    R.StateJson = WriteState(State.ToSharedRef());
    R.ReinforcementState = Quote.ResultReinforcementState;
    R.bMaxReinforced = Quote.bResultMaxReinforced;
    R.UpdatedWorldTick = Tick;
    if (!Store.UpsertCharacterManifestation(Quote.Result, Tick, Error) ||
        !Store.UpsertManifestationReinforcement(R, Error)) return Fail();
    if (Quote.Result.Level != Quote.Current.Level)
    {
        FOGEntityRankStateRecord Rank;
        if (!Store.TryReadEntityRankState(ManifestationId, Found, Rank, Error)) return Fail();
        if (Found)
        {
            if (Tick < Rank.UpdatedWorldTick)
            { Error = TEXT("Development cannot precede the saved Rank history."); return Fail(); }
            Rank.AttainedLevel = FMath::Max(Rank.AttainedLevel, Quote.Result.Level);
            if (Rank.PeakRankId == Rank.AttainedRankId) Rank.PeakLevel = FMath::Max(Rank.PeakLevel, Rank.AttainedLevel);
            Rank.UpdatedWorldTick = Tick;
            // Effective suppression/seals are deliberately preserved.
            if (!Store.UpsertEntityRankState(Rank, Error)) return Fail();
        }
    }
    for (const auto& Grant : D.GrantedRoutes)
    {
        TArray<FOGManifestationRouteNodeRecord> ExistingRoutes;
        if (!Store.ListManifestationRouteNodes(ManifestationId, ExistingRoutes, Error)) return Fail();
        const auto* Previous = ExistingRoutes.FindByPredicate([&Grant](const FOGManifestationRouteNodeRecord& Node)
            { return Node.RouteId == Grant.RouteId && Node.NodeId == Grant.NodeId; });
        FOGManifestationRouteNodeRecord Node = Previous ? *Previous : FOGManifestationRouteNodeRecord();
        Node.ManifestationId = ManifestationId;
        Node.RouteId = Grant.RouteId;
        Node.NodeId = Grant.NodeId;
        Node.State = Grant.State;
        if (!Node.bHasEnteredWorldTick) { Node.bHasEnteredWorldTick = true; Node.EnteredWorldTick = Tick; }
        if (Grant.State == TEXT("completed")) { Node.bHasCompletedWorldTick = true; Node.CompletedWorldTick = Tick; }
        if (!Store.UpsertManifestationRouteNode(Node, Error, Tick)) return Fail();
    }
    for (const auto& Id : D.GrantedForms)
    {
        TArray<FOGManifestationFormRecord> Forms;
        if (!Store.ListManifestationForms(ManifestationId, Forms, Error)) return Fail();
        const auto* Previous = Forms.FindByPredicate([&Id](const FOGManifestationFormRecord& F) { return F.FormId == Id; });
        if (Previous && Previous->State == FName(TEXT("unlocked"))) continue;
        FOGManifestationFormRecord Form = Previous ? *Previous : FOGManifestationFormRecord();
        Form.ManifestationId = ManifestationId;
        Form.FormId = Id;
        Form.State = TEXT("unlocked");
        Form.UnlockedWorldTick = Tick;
        if (!Store.UpsertManifestationForm(Form, Error, Tick)) return Fail();
    }
    auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("ruler_id"), RulerId.ToString());
    Payload->SetStringField(TEXT("development_id"), D.DevelopmentId.ToString());
    Payload->SetStringField(TEXT("display_name"),D.DisplayName);
    Payload->SetBoolField(TEXT("completed_ceiling"),D.bCompletesReinforcement && !Quote.bCurrentlyMaxReinforced);
    Payload->SetBoolField(TEXT("reopened_ceiling"),D.bReopensReinforcement);
    Payload->SetStringField(TEXT("confirmation_token"), Token);
    Payload->SetNumberField(TEXT("previous_level"), Quote.Current.Level);
    Payload->SetNumberField(TEXT("result_level"), Quote.Result.Level);
    Payload->SetStringField(TEXT("previous_rarity"), Quote.Current.CurrentRarity.ToString());
    Payload->SetStringField(TEXT("result_rarity"), Quote.Result.CurrentRarity.ToString());
    Payload->SetObjectField(TEXT("stat_grants"), WriteGrants(D.StatGrants));
    TArray<TSharedPtr<FJsonValue>> Costs;
    for (const auto& C : Quote.Costs)
    {
        auto Cost = MakeShared<FJsonObject>();
        Cost->SetStringField(TEXT("resource_id"), C.Cost.ResourceId.ToString());
        Cost->SetStringField(TEXT("amount"), LexToString(C.Cost.Amount));
        Cost->SetStringField(TEXT("balance_before"), LexToString(C.Balance));
        Cost->SetStringField(TEXT("balance_after"), LexToString(C.Balance - C.Cost.Amount));
        Costs.Add(MakeShared<FJsonValueObject>(Cost));
    }
    Payload->SetArrayField(TEXT("costs"), Costs);
    Payload->SetArrayField(TEXT("consumed_items"), ConsumedItems);
    FOGWorldEvent Event;
    Event.EventId = RequestId;
    Event.EventType = DevelopmentEvent;
    Event.PrimaryEntity = ManifestationId;
    Event.RelatedEntities.Add(RulerId);
    for (const auto& Cost : Quote.ItemCosts)
        for (const auto& Item : Cost.SelectedInstances) Event.RelatedEntities.AddUnique(Item.ItemId);
    Event.WorldTick = Tick;
    Event.bChronicleEligible = true;
    Event.PayloadJson = WriteState(Payload);
    if (!FOGCombatVitalityService(Store).AppendOwnedStatTransitionReceipt(Vitality,nullptr,Event,Error)) return Fail();
    if (Quote.Current.CurrentRarity!=TEXT("MR") && Quote.Result.CurrentRarity==TEXT("MR") &&
        !FOGHigherOrderProgressionService(Store,PackageHost).AcquireWorldFantasmFromDevelopment(
            ManifestationId,Event.EventId,Tick,Error)) return Fail();
    if (!Store.CommitTransaction(Error)) return Fail();
    return true;
}

bool FOGCharacterDevelopmentService::ReadAppliedHistory(const FOGEntityId& RulerId,
    const FOGEntityId& ManifestationId, int32 Limit, TArray<FOGDevelopmentHistoryEntry>& Out, FString& Error) const
{
    Out.Reset();
    Error.Reset();
    bool bFound = false;
    FOGCharacterManifestationRecord Manifestation;
    if (!Store.TryReadCharacterManifestation(ManifestationId,bFound,Manifestation,Error)) return false;
    if (!RulerId.IsValid() || !bFound || Manifestation.OwningRulerId != RulerId)
    { Error = TEXT("Development history requires an owned Manifestation."); return false; }

    TArray<FOGWorldEvent> Events;
    if (!Store.ListWorldEvents(ManifestationId,DevelopmentEvent,true,Limit,Events,Error)) return false;
    for (const FOGWorldEvent& Event : Events)
    {
        if (Event.PrimaryEntity != ManifestationId || Event.EventType != DevelopmentEvent) continue;
        TSharedPtr<FJsonObject> Receipt;
        FString ParseError, Owner, DevelopmentId, PreviousRarity, ResultRarity;
        FOGDevelopmentHistoryEntry Entry;
        if (!ReadState(Event.PayloadJson,Receipt,ParseError) ||
            !Receipt->TryGetStringField(TEXT("ruler_id"),Owner) || Owner != RulerId.ToString() ||
            !Receipt->TryGetStringField(TEXT("development_id"),DevelopmentId) || !FOGContentId(DevelopmentId).IsValid() ||
            !Receipt->TryGetNumberField(TEXT("previous_level"),Entry.PreviousLevel) ||
            !Receipt->TryGetNumberField(TEXT("result_level"),Entry.ResultLevel)) continue;

        Entry.WorldTick = Event.WorldTick;
        if (!Receipt->TryGetStringField(TEXT("display_name"),Entry.DisplayName) || Entry.DisplayName.IsEmpty())
            Entry.DisplayName = MoveTemp(DevelopmentId);
        if (Receipt->TryGetStringField(TEXT("previous_rarity"),PreviousRarity)) Entry.PreviousRarity = FName(*PreviousRarity);
        if (Receipt->TryGetStringField(TEXT("result_rarity"),ResultRarity)) Entry.ResultRarity = FName(*ResultRarity);
        Receipt->TryGetBoolField(TEXT("completed_ceiling"),Entry.bCompletedCeiling);
        Receipt->TryGetBoolField(TEXT("reopened_ceiling"),Entry.bReopenedCeiling);
        Out.Add(MoveTemp(Entry));
    }
    return true;
}

bool FOGCharacterDevelopmentService::ReadEarnedStats(const FOGEntityId& ManifestationId,
    TMap<FName, FOGLargeNumber>& Out, FString& Error,TOptional<int64> AsOfWorldTick) const
{
    Out.Reset();
    Error.Reset();
    bool Found = false;
    FOGManifestationReinforcementRecord R;
    if (!Store.TryReadManifestationReinforcement(ManifestationId,Found,R,Error)) return false;
    if (!Found) return true;
    if (AsOfWorldTick.IsSet() && (R.UpdatedWorldTick<0 || R.UpdatedWorldTick>AsOfWorldTick.GetValue()))
    { Error=TEXT("Current earned stats cannot establish an earlier combat snapshot."); return false; }
    TSharedPtr<FJsonObject> State;
    return ReadState(R.StateJson,State,Error) && ReadGrants(State,Out,Error);
}

bool FOGCharacterDevelopmentService::ApplyEarnedStats(const FOGEntityId& ManifestationId,
    FOGCombatStats& InOutStats, FString& Error,TOptional<int64> AsOfWorldTick) const
{
    TMap<FName, FOGLargeNumber> Grants;
    return ReadEarnedStats(ManifestationId,Grants,Error,AsOfWorldTick) && AddStatGrants(InOutStats,Grants,Error);
}

bool FOGCharacterDevelopmentService::ProjectCombatUnit(FOGCombatUnitState& Unit, FString& Error,TOptional<int64> AsOfWorldTick) const
{
    bool Found = false;
    FOGCharacterManifestationRecord M;
    if (!Store.TryReadCharacterManifestation(Unit.UnitEntityId, Found, M, Error)) return false;
    if (!Found) return true; // protagonist/NPC stats come from their own rules
    if (M.IdentityId != Unit.IdentityId || M.ActiveVersionId != Unit.SkillSet.CurrentForm ||
        !M.IsLiveLifecycle())
    { Error = TEXT("Combat snapshot does not match the current active Manifestation."); return false; }
    if (!RequireCanonicalDevelopmentBody(Store, Unit.UnitEntityId, M, Error)) return false;
    const FOGCombatStats Base = Unit.bHasDevelopmentStatProjection ? Unit.DevelopmentBaseStats : Unit.Stats;
    FOGCombatStats Developed = Base;
    if (!ApplyEarnedStats(Unit.UnitEntityId, Developed, Error, AsOfWorldTick)) return false;
    FOGEntityRankStateRecord Rank;
    if (!Store.TryReadEntityRankState(Unit.UnitEntityId, Found, Rank, Error)) return false;
    if (Found && AsOfWorldTick.IsSet() &&
        !FOGRankService::ValidateObservationTick(Rank,AsOfWorldTick.GetValue(),Error)) return false;
    Unit.DevelopmentBaseStats = Base;
    Unit.bHasDevelopmentStatProjection = true;
    Unit.Stats = Developed;
    if (Found)
    {
        Unit.RankProjection.bUsingEffectiveOverride = Rank.EffectiveRankId.IsValid();
        Unit.RankProjection.RankId = Unit.RankProjection.bUsingEffectiveOverride ? Rank.EffectiveRankId : Rank.AttainedRankId;
        Unit.RankProjection.Level = Unit.RankProjection.bUsingEffectiveOverride ? Rank.EffectiveLevel : Rank.AttainedLevel;
    }
    // HP is owned by the combat/healing executor, including authored overflow
    // HP. A stat refresh neither heals wounds nor removes valid overflow.
    return true;
}
