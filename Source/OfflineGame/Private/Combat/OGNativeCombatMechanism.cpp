#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGTurnBattle.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
TMap<FOGContentId,FOGNativeCombatMechanism>& Mechanisms()
{
    static TMap<FOGContentId,FOGNativeCombatMechanism> Registered;
    return Registered;
}
TMap<FName,FOGNativeCombatAuthority>& Authorities()
{
    static TMap<FName,FOGNativeCombatAuthority> Registered;
    return Registered;
}
bool StableAuthorityOrder(const FOGNativeCombatAuthorityRequirement& A,const FOGNativeCombatAuthorityRequirement& B)
{ return A.Id.ToString()<B.Id.ToString(); }
}
bool FOGNativeCombatMechanisms::RegisterAuthority(FOGNativeCombatAuthority A)
{
    if (A.Id.IsNone() || A.Id==TEXT("core.native") || A.Id==TEXT("core.mechanisms") ||
        A.Version<1 || A.MinimumReadableVersion<1 || A.MinimumReadableVersion>A.Version ||
        !A.Bind || Authorities().Contains(A.Id)) return false;
    if (A.DecodeLegacyV2)
    {
        if (!A.CreateState) return false;
        for (const auto& Pair:Authorities()) if (Pair.Value.DecodeLegacyV2) return false;
    }
    if (A.ModifyIncomingDamage)
    {
        if (A.BarrierReceiptKey.IsNone() || A.BarrierReceiptKey==TEXT("amount") ||
            A.BarrierReceiptKey==TEXT("nominal") || A.BarrierReceiptKey==TEXT("native_barrier_absorbed") ||
            A.BarrierReceiptKey==TEXT("periodic_contribution") || A.BarrierReceiptKey==TEXT("actual_hp_loss_exact") ||
            A.BarrierReceiptKey.ToString().EndsWith(TEXT("_exact"))) return false;
        for (const auto& Pair:Authorities())
            if (Pair.Value.BarrierReceiptKey==A.BarrierReceiptKey) return false;
    }
    const auto Key=A.Id; Authorities().Add(Key,MoveTemp(A)); return true;
}
bool FOGNativeCombatMechanisms::UnregisterAuthority(FName Id)
{
    for (const auto& Pair:Mechanisms()) if (Pair.Value.AuthorityId==Id) return false;
    return Authorities().Remove(Id)==1;
}
const FOGNativeCombatAuthority* FOGNativeCombatMechanisms::FindAuthority(FName Id)
{ return Authorities().Find(Id); }

TArray<const FOGNativeCombatAuthority*> FOGNativeCombatMechanisms::ActiveAuthorities(const TArray<FOGCombatUnitState>& Units)
{
    TArray<const FOGNativeCombatAuthority*> Out;
    for (const auto& Unit:Units)
        if (const auto* M=Find(Unit))
            if (const auto* A=FindAuthority(M->AuthorityId)) Out.AddUnique(A);
    Out.Sort([](const FOGNativeCombatAuthority& A,const FOGNativeCombatAuthority& B)
    { return A.Id.ToString()<B.Id.ToString(); });
    return Out;
}
bool FOGNativeCombatMechanisms::CollectAuthorities(const TArray<FOGCombatUnitState>& Units,
    TArray<FOGNativeCombatAuthorityRequirement>& Out,FString& Error)
{
    Out.Reset(); Error.Reset();
    TSet<FName> Seen;
    for (const auto& Unit:Units)
        if (const auto* M=Find(Unit))
        {
            if (!M->ValidateKit(Unit.SkillSet,Error)) return false;
            const auto* A=FindAuthority(M->AuthorityId);
            if (!A) { Error=TEXT("Installed execution mechanism has no canonical authority factory."); return false; }
            if (!Seen.Contains(A->Id))
            {
                Seen.Add(A->Id);
                FOGNativeCombatAuthorityRequirement R; R.Id=A->Id; R.Version=A->Version;
                Out.Add(R);
            }
        }
    Out.Sort(StableAuthorityOrder);
    return true;
}
bool FOGNativeCombatMechanisms::BindAuthorities(FOGTurnBattle& Battle,IOGWorldStore& Store,
    const FOGEntityId& Ruler,const TArray<FOGNativeCombatAuthorityRequirement>& Required,
    const FOGNativeCombatAuthorityOverrides& Overrides,FString& Error)
{
    TArray<FOGNativeCombatAuthorityRequirement> Actual;
    if (!CollectAuthorities(Battle.GetState().Units,Actual,Error)) return false;
    if (Actual.Num()!=Required.Num())
    { Error=TEXT("Encounter mechanism authority closure differs from its recorded requirements."); return false; }
    TSet<FName> Seen;
    for (int32 I=0;I<Actual.Num();++I)
    {
        const auto& R=Required[I]; const auto* A=FindAuthority(R.Id);
        if (!A || Actual[I].Id!=R.Id || R.Version<A->MinimumReadableVersion || R.Version>A->Version ||
            Seen.Contains(R.Id))
        { Error=TEXT("An exact compatible native authority factory is unavailable: ")+R.Id.ToString(); return false; }
        Seen.Add(R.Id);
    }
    for (const auto& Pair:Overrides)
        if (!Seen.Contains(Pair.Key) || !Pair.Value)
        { Error=TEXT("An authority override does not belong to an admitted mechanism."); return false; }
    for (const auto& R:Required)
    {
        const auto* Custom=Overrides.Find(R.Id);
        const auto* A=FindAuthority(R.Id);
        if (!(Custom ? (*Custom)(Battle,Store,Ruler,Error) : A->Bind(Battle,Store,Ruler,Error)))
            return false;
    }
    return true;
}

bool FOGNativeCombatMechanisms::DecodeLegacyCheckpointV2(FArchive& Archive,uint32 Required,
    FOGTurnBattle& Battle,FString& Error)
{
    for (const auto& Pair:Authorities())
        if (Pair.Value.DecodeLegacyV2) return Pair.Value.DecodeLegacyV2(Archive,Required,Battle,Error);
    Error=TEXT("The historical encounter checkpoint migration codec is unavailable; saved data is preserved.");
    return false;
}

bool FOGNativeCombatMechanisms::IsBuiltinRecoveryProvider(FName Id)
{
    const auto* A=FindAuthority(Id);
    return Id==TEXT("core.native") || Id==TEXT("core.mechanisms") ||
        (A && A->bLegacySingleProviderCheckpoint);
}
bool FOGNativeCombatMechanisms::IsCompatibleBuiltinRecovery(FName Id,
    const TArray<FOGNativeCombatAuthorityRequirement>& Required)
{
    if (Id==TEXT("core.native")) return Required.IsEmpty();
    if (Id==TEXT("core.mechanisms")) return !Required.IsEmpty();
    const auto* A=FindAuthority(Id);
    return A && A->bLegacySingleProviderCheckpoint && Required.Num()==1 && Required[0].Id==Id;
}
bool FOGNativeCombatMechanisms::EncodeAuthorities(const TArray<FOGNativeCombatAuthorityRequirement>& Required,
    FString& Payload,FString& Error)
{
    auto Root=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& R:Required)
    {
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("id"),R.Id.ToString());
        Row->SetNumberField(TEXT("version"),R.Version); Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Root->SetArrayField(TEXT("authorities"),Rows); Payload.Reset();
    if (!FJsonSerializer::Serialize(Root,TJsonWriterFactory<>::Create(&Payload)))
    { Error=TEXT("Cannot serialize encounter mechanism authority requirements."); return false; }
    return true;
}
bool FOGNativeCombatMechanisms::DecodeAuthorities(const FString& Payload,
    TArray<FOGNativeCombatAuthorityRequirement>& Required,FString& Error)
{
    Required.Reset(); TSharedPtr<FJsonObject> Root;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Payload),Root) || !Root ||
        !Root->TryGetArrayField(TEXT("authorities"),Rows) || !Rows || Rows->IsEmpty())
    { Error=TEXT("Encounter mechanism authority manifest is invalid."); return false; }
    TSet<FName> Seen;
    for (const auto& Value:*Rows)
    {
        const auto Row=Value.IsValid()?Value->AsObject():nullptr; FString Name; double Version=0;
        if (!Row || !Row->TryGetStringField(TEXT("id"),Name) || Name.IsEmpty() ||
            !Row->TryGetNumberField(TEXT("version"),Version) || !FMath::IsFinite(Version) ||
            Version<1 || Version>MAX_int32 || FMath::TruncToDouble(Version)!=Version)
        { Error=TEXT("Invalid mechanism authority identity/version."); return false; }
        FOGNativeCombatAuthorityRequirement R; R.Id=FName(*Name); R.Version=static_cast<int32>(Version);
        const auto* A=FindAuthority(R.Id);
        if (!A || Seen.Contains(R.Id) || R.Version<A->MinimumReadableVersion || R.Version>A->Version)
        { Error=TEXT("Recorded native authority is missing, duplicated or incompatible: ")+Name; return false; }
        Seen.Add(R.Id); Required.Add(R);
    }
    Required.Sort(StableAuthorityOrder);
    return true;
}
bool FOGNativeCombatMechanisms::Register(FOGNativeCombatMechanism M)
{
    if (!M.Identity.IsValid() || !M.Version.IsValid() || M.AuthorityId.IsNone() ||
        !FindAuthority(M.AuthorityId) || !M.ValidateKit || !M.SupportsAction || !M.Preflight || !M.Execute ||
        static_cast<bool>(M.SupportsReaction)!=static_cast<bool>(M.PrepareReaction) ||
        Mechanisms().Contains(M.Version)) return false;
    const auto Key=M.Version;
    Mechanisms().Add(Key,MoveTemp(M));
    return true;
}
bool FOGNativeCombatMechanisms::Unregister(const FOGContentId& Identity,const FOGContentId& Version)
{
    const auto* M=Mechanisms().Find(Version);
    return M && M->Identity==Identity && Mechanisms().Remove(Version)==1;
}
const FOGNativeCombatMechanism* FOGNativeCombatMechanisms::Find(const FOGContentId& Identity,const FOGContentId& Version)
{
    const auto* M=Mechanisms().Find(Version);
    return M && M->Identity==Identity ? M : nullptr;
}
bool FOGNativeCombatMechanisms::MatchesKit(const FOGResolvedSkillSet& A,const FOGResolvedSkillSet& B)
{
    if (A.CurrentForm!=B.CurrentForm || A.ActiveSkills.Num()!=B.ActiveSkills.Num() ||
        A.PassiveSkills.Num()!=B.PassiveSkills.Num() || !A.HasSameUltimates(B) ||
        A.HasDuplicateSkills() || B.HasDuplicateSkills()) return false;
    for (const auto& Skill:B.ActiveSkills) if (!A.ActiveSkills.Contains(Skill)) return false;
    for (const auto& Skill:B.PassiveSkills) if (!A.PassiveSkills.Contains(Skill)) return false;
    return true;
}

bool FOGNativeCombatMechanisms::ContainsKit(const FOGResolvedSkillSet& Actual,const FOGResolvedSkillSet& Required)
{
    if (!Actual.CurrentForm.IsValid() || Actual.CurrentForm!=Required.CurrentForm ||
        Actual.HasDuplicateSkills() || Required.HasDuplicateSkills()) return false;
    for (const auto& Skill:Actual.ActiveSkills) if (!Skill.IsValid()) return false;
    for (const auto& Skill:Actual.PassiveSkills) if (!Skill.IsValid()) return false;
    for (const auto& Skill:Required.ActiveSkills) if (!Skill.IsValid() || !Actual.ActiveSkills.Contains(Skill)) return false;
    for (const auto& Skill:Required.PassiveSkills) if (!Skill.IsValid() || !Actual.PassiveSkills.Contains(Skill)) return false;
    for (const auto& Skill:Required.GetUltimateSkills()) if (!Actual.IsUltimate(Skill)) return false;
    return true;
}
