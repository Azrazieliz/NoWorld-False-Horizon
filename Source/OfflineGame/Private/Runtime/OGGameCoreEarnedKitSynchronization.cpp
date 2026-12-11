#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGEarnedKitBoundaryPreparation.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
TSharedRef<FJsonObject> KitEvidence(const FOGResolvedSkillSet& Skills)
{
    auto Object=MakeShared<FJsonObject>();
    const auto Add=[&](const TCHAR* Name,const TArray<FOGContentId>& Values)
    {
        TArray<TSharedPtr<FJsonValue>> Items;
        for (const auto& Value:Values) Items.Add(MakeShared<FJsonValueString>(Value.ToString()));
        Object->SetArrayField(Name,MoveTemp(Items));
    };
    Object->SetStringField(TEXT("version_id"),Skills.CurrentForm.ToString());
    Object->SetStringField(TEXT("legacy_ultimate_id"),Skills.UltimateSkill.ToString());
    Add(TEXT("active_skills"),Skills.ActiveSkills);
    Add(TEXT("passive_skills"),Skills.PassiveSkills);
    Add(TEXT("ultimate_skills"),Skills.UltimateSkills);
    return Object;
}
}

bool UOGGameCoreSubsystem::SynchronizeOwnedEarnedKits(FString& Error)
{
    Error.Reset(); bool Should=false;
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!ShouldPrepareOwnedEarnedKits(Should,Error)) return false;
    if (!Should) return true;
    // Source acquisition stays before the write lock; the normal owning
    // transaction validates that observation, applies any field consequences,
    // and persists the kit and its complete definition closure together.
    TGuardValue<bool> Submitting(bSubmittingNativeAction,true);
    if (!ExecuteWorldCombatMutation(TEXT("combat.earned_kits_admitted"),nullptr,INDEX_NONE,false,
        [](FOGTurnBattle&,FString&){return true;},Error)) return false;
    return RequireNativeCombatHandoffReady(Error);
}

bool UOGGameCoreSubsystem::AttachEarnedKitAdmissionEvidence(const FOGPreparedEarnedKitBoundary& Prepared,
    FOGWorldEvent& Event,FString& Error) const
{
    if (Prepared.Admissions.IsEmpty()) return true;
    if (!WorldStore || !WorldStore->IsWriteTransactionActive() || !bSubmittingNativeAction ||
        !OwnedLuminousTurnBattle || !Event.EventId.IsValid())
    { Error=TEXT("Earned-kit evidence requires its actual owning encounter transaction."); return false; }
    TSharedPtr<FJsonObject> Payload;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload ||
        Payload->HasField(TEXT("earned_kit_admission")))
    { Error=TEXT("The native receipt cannot preserve its exact earned-kit admission evidence."); return false; }
    auto Evidence=MakeShared<FJsonObject>();
    Evidence->SetStringField(TEXT("schema"),TEXT("noworld.earned_kit_admission.v1"));
    Evidence->SetStringField(TEXT("previous_combat_receipt_id"),LastNativeBattleReceipt.ToString());
    TArray<TSharedPtr<FJsonValue>> Rows; TSet<FOGEntityId> Owners;
    for (const auto& Admission:Prepared.Admissions)
    {
        const auto* Owner=OwnedLuminousTurnBattle->GetState().Units.FindByPredicate([&](const auto& Unit)
        {return Unit.UnitEntityId==Admission.OwnerUnitId;});
        if (!Owner || Owners.Contains(Admission.OwnerUnitId) ||
            !FOGResolvedSkillSet::StaticStruct()->CompareScriptStruct(&Owner->SkillSet,&Admission.ExpectedSkills,0) ||
            Owner->EffectiveKitAuthorityJson!=Admission.ExpectedAuthorityJson ||
            Admission.Skills.CurrentForm!=Owner->SkillSet.CurrentForm || Admission.AuthorityJson.IsEmpty())
        { Error=TEXT("An earned-kit receipt must preserve the exact old and actually admitted source kit."); return false; }
        Owners.Add(Admission.OwnerUnitId);
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("unit_id"),Admission.OwnerUnitId.ToString());
        Row->SetStringField(TEXT("identity_id"),Owner->IdentityId.ToString());
        Row->SetObjectField(TEXT("previous_kit"),KitEvidence(Admission.ExpectedSkills));
        Row->SetObjectField(TEXT("admitted_kit"),KitEvidence(Admission.Skills));
        // Keep original typed source/receipt evidence, including synthesized
        // and equipment functions; a digest alone cannot reconstruct a grant.
        Row->SetStringField(TEXT("previous_authority_json"),Admission.ExpectedAuthorityJson);
        Row->SetStringField(TEXT("admitted_authority_json"),Admission.AuthorityJson);
        Rows.Add(MakeShared<FJsonValueObject>(Row));
        Event.RelatedEntities.AddUnique(Admission.OwnerUnitId);
    }
    Evidence->SetArrayField(TEXT("owners"),MoveTemp(Rows));
    Payload->SetObjectField(TEXT("earned_kit_admission"),Evidence);
    Event.PayloadJson.Reset();
    if (!FJsonSerializer::Serialize(Payload.ToSharedRef(),TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Cannot serialize exact earned-kit admission evidence."); return false; }
    return true;
}
