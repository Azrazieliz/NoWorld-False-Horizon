#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Characters/OGCharacterConstitution.h"
#include "GameFramework/Actor.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "Content/OGDefinitionLibrary.h"
#include "Misc/Base64.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool SameEntity(const FJsonObject& Object,const TCHAR* Field,const FOGEntityId& Expected)
{
    FString Text; FGuid Guid;
    return Expected.IsValid() && Object.TryGetStringField(Field,Text) && FGuid::Parse(Text,Guid) &&
        Guid.IsValid() && FOGEntityId(Guid)==Expected;
}
}

FOGCharacterKitMutationBoundary UOGGameCoreSubsystem::MakeCharacterKitMutationBoundary()
{
    const TWeakObjectPtr<UOGGameCoreSubsystem> Owner(this);
    const IOGWorldStore* Expected=WorldStore.Get();
    return [Owner,Expected](const FOGEntityId& Subject,int64 Tick,FOGCharacterKitBoundaryReadiness& Out,FString& Error)
    {
        Out={}; Error.Reset();
        const auto Wait=[&Out](const FString& Reason) { Out.Reason=Reason; return true; };
        auto* Core=Owner.Get(); auto* Store=Core?Core->GetWorldStore():nullptr;
        if (!IsInGameThread() || !Core || !Store || Store!=Expected || !Store->IsOpen() || !Store->IsWriteTransactionActive() ||
            !Subject.IsValid() || Tick<0 || !Core->CanonicalClock || !Core->CanonicalClock->IsBoundToStore(*Store))
        { Error=TEXT("A skill mutation requires its actual owning canonical runtime and active source transaction."); return false; }
        const auto* Battle=Core->OwnedLuminousTurnBattle.Get();
        const auto* Unit=Battle?Battle->GetState().Units.FindByPredicate([&](const auto& Row)
            {return Row.UnitEntityId==Subject;}):nullptr;
        if (!Battle || Battle->GetState().Status!=EOGTurnBattleStatus::Running || !Unit)
        {
            if (!FOGCombatVitalityService(*Store).IsOutsideCommittedEncounter(Subject,Out.bAvailable,Error)) return false;
            if (!Out.bAvailable)
                Out.Reason=TEXT("This participant belongs to an unsettled canonical encounter; finish or recover it before changing its learned kit.");
            return true;
        }

        if (Tick>Core->GetCanonicalWorldTick())
        { Error=TEXT("An encounter skill mutation cannot claim a future canonical boundary."); return false; }
        if (!Core->bCoreReady || Core->bReleasingCanonicalRuntime || Tick<Core->GetCanonicalWorldTick() || Core->bSubmittingNativeAction ||
            Core->bEvaluatingCanonicalCombatTransaction || Core->bNativeRecoveryAwaitingWorld ||
            Core->PendingNativeRecoveryRetry.Ruler.IsValid())
            return Wait(TEXT("An encounter skill mutation waits for its current canonical action and recovery boundary."));
        if (Core->IsNativeCombatHandoffPending())
            return Wait(Core->NativeCombatHandoffStatus.IsEmpty()?
                TEXT("An encounter skill mutation waits for its durable physical handoff."):Core->NativeCombatHandoffStatus);
        if (!Core->ActiveCombatRulerId.IsValid() || !Core->LastNativeBattleReceipt.IsValid())
        { Error=TEXT("The live encounter has no actual owning Ruler and committed receipt for a skill mutation."); return false; }
        const auto BattleId=Battle->GetState().BattleId;
        const auto ReceiptId=Core->LastNativeBattleReceipt;
        const auto RulerId=Core->ActiveCombatRulerId;
        bool Found=false; FName Kind; FString Json; int64 Revision=0;
        if (!Store->TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(RulerId),
            Found,Kind,Json,Revision,Error)) return false;
        TSharedPtr<FJsonObject> Record; FString Schema,State,ExactTick; int64 SavedTick=-1;
        if (!Found || Kind!=TEXT("native_encounter_recovery") ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Record) || !Record ||
            !Record->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_encounter_recovery.v1") ||
            !Record->TryGetStringField(TEXT("state"),State) || State!=TEXT("available") ||
            !SameEntity(*Record,TEXT("ruler_id"),RulerId) || !SameEntity(*Record,TEXT("battle_id"),BattleId) ||
            !SameEntity(*Record,TEXT("receipt_id"),ReceiptId) ||
            !Record->TryGetStringField(TEXT("world_tick_exact"),ExactTick) || !LexTryParseString(SavedTick,*ExactTick) ||
            ExactTick!=LexToString(SavedTick) || SavedTick<0 || SavedTick>Tick)
        { Error=TEXT("The local encounter no longer matches its latest canonical recovery receipt."); return false; }
        FOGWorldEvent Receipt;
        if (!Store->TryReadWorldEvent(ReceiptId,Found,Receipt,Error)) return false;
        TSharedPtr<FJsonObject> Payload; double Status=-1;
        if (!Found || Receipt.EventId!=ReceiptId || Receipt.PrimaryEntity!=RulerId ||
            !Receipt.RelatedEntities.Contains(BattleId) || Receipt.WorldTick<0 || Receipt.WorldTick>SavedTick ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Payload) || !Payload ||
            !SameEntity(*Payload,TEXT("battle_id"),BattleId) ||
            !Payload->TryGetNumberField(TEXT("battle_status_after"),Status) ||
            Status!=static_cast<uint8>(EOGTurnBattleStatus::Running))
        { Error=TEXT("The skill mutation has no matching committed running-encounter event."); return false; }

        // Exhausted/corrupt execution sequences are authority failures. The
        // remaining pure admission checks describe real unsettled runtime work.
        if (!Battle->ValidateCombatSequenceAdmission(Error)) return false;
        FString Borrowed;
        if (!Battle->CanBeginRootCombatMutation(Borrowed)) return Wait(Borrowed);
        const bool Settled=Core->IsOwnedKitBoundarySettled(Subject,Out.Reason);
        if (Core->OwnedLuminousTurnBattle.Get()!=Battle || Core->LastNativeBattleReceipt!=ReceiptId ||
            Core->ActiveCombatRulerId!=RulerId || Core->GetWorldStore()!=Store || Core->GetCanonicalWorldTick()!=Tick)
        { Error=TEXT("The encounter changed while establishing the skill mutation boundary."); return false; }
        Out.bAvailable=Settled;
        Out.BattleId=BattleId; Out.CombatReceiptId=ReceiptId;
        if (!Settled) return true;
        TArray<FOGWorldProjectileView> Deliveries; Battle->GetWorldProjectiles(Deliveries);
        if (Deliveries.ContainsByPredicate([&](const auto& P){return P.SourceUnitId==Subject || P.GetControllingOwner()==Subject;}))
        { Out.bAvailable=false; Out.Reason=TEXT("The subject still owns an unsettled launch or transferred delivery."); return true; }
        Out.SupportsParts=[Owner,Expected,Tick,ReceiptId,RulerId,BattleId,Subject]
            (const auto& Before,const auto& After,FJsonObject& Proof)
        {
            const auto* Runtime=Owner.Get();
            FOGCanonicalReadStamp Start,End;
            const auto Stable=[&]()
            {
                if (!IsInGameThread() || !Runtime || Owner.Get()!=Runtime) return false;
                const auto* BattleNow=Runtime->OwnedLuminousTurnBattle.Get();
                return Runtime->IsCoreReady() &&
                    Runtime->GetWorldStore()==Expected && Expected && Expected->IsWriteTransactionActive() &&
                    Runtime->ActiveCombatRulerId==RulerId && Runtime->LastNativeBattleReceipt==ReceiptId &&
                    Runtime->GetCanonicalWorldTick()==Tick && BattleNow &&
                    BattleNow->GetState().BattleId==BattleId && BattleNow->GetState().Status==EOGTurnBattleStatus::Running;
            };
            if (!Stable() || !Expected->TryGetActiveTransactionReadStamp(Start)) return false;
            auto* Body=Runtime->GetWorld()?UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
                Runtime->GetWorld(),BattleId,Subject):nullptr;
            if (!Body) return false;
            TArray<UOGCharacterConstitutionReceiver*> Bindings;
            Body->GetComponents(Bindings);
            return Bindings.Num()==1 && IsValid(Bindings[0]) && Bindings[0]->BoundContext.EntityId==Subject &&
                Bindings[0]->CanPublishPartTransition(Before,After,Proof) && Stable() &&
                Expected->TryGetActiveTransactionReadStamp(End) && End==Start;
        };
        Out.InspectDevelopment=[Owner,Expected,Subject,Tick,BattleId,ReceiptId,RulerId]
            (const UOGCharacterAdvancementDefinition& Rule,FJsonObject& Proof,bool& Compatible,FString& Failure)
        {
            Compatible=false;
            auto* Runtime=Owner.Get();
            auto* Database=Runtime?Runtime->GetWorldStore():nullptr;
            const auto* Current=Runtime?Runtime->OwnedLuminousTurnBattle.Get():nullptr;
            if (!IsInGameThread() || !Database || Database!=Expected || !Database->IsWriteTransactionActive() ||
                !Current || Current->GetState().BattleId!=BattleId || Runtime->LastNativeBattleReceipt!=ReceiptId ||
                Runtime->ActiveCombatRulerId!=RulerId || Runtime->GetCanonicalWorldTick()!=Tick ||
                !Runtime->IsOwnedKitBoundarySettled(Subject,Failure))
            { if (Failure.IsEmpty()) Failure=TEXT("The development projection lost its exact encounter boundary."); return false; }

            // Reuse action/recovery projection, including current Domain powers,
            // without touching the actual body, field graph, log or source leases.
            FOGTurnBattle Projected=*Current;
            if (!Runtime->ReconcileOwnedActionBaseline(Projected,Failure) ||
                !Runtime->ValidateOwnedWorldParticipants(Projected.GetState(),RulerId,Failure)) return false;
            const auto* Member=Projected.GetState().Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Subject;});
            if (!Member || Member->EffectiveKitAuthorityJson.IsEmpty()) return true;
            bool HasVitality=false; FOGStoredCombatVitality Vitality;
            if (!FOGCombatVitalityService(*Database).Read(Subject,HasVitality,Vitality,Failure)) return false;
            if (!HasVitality || Vitality.BattleId!=BattleId || Vitality.IdentityId!=Member->IdentityId ||
                Vitality.VersionId!=Member->SkillSet.CurrentForm || Vitality.WorldTick>Tick ||
                !(Vitality.MaximumHpAtCommit==Member->Stats.MaxHp) || !(Vitality.CurrentHp==Member->CurrentHp)) return true;
            FOGCombatUnitState Developed=*Member;
            if (!FOGCharacterDevelopmentService(*Database).ProjectCombatUnit(Developed,Failure,Tick)) return false;
            if (!FOGCombatStats::StaticStruct()->CompareScriptStruct(&Developed.Stats,&Member->Stats,0)) return true;
            using E=EOGCharacterAdvancementOperation;
            const bool ChangesRank=Rule.Operations.ContainsByPredicate([](const auto& Op){
                return Op.Kind==E::RankDevelopment || Op.Kind==E::RankBreakthrough ||
                    Op.Kind==E::EffectiveRank || Op.Kind==E::RestoreEffectiveRank;});
            if (ChangesRank)
            {
                auto* Library=UOGDefinitionLibrary::Get();
                const auto* Plan=Library?Cast<UOGNativeEncounterDefinition>(Library->Resolve(
                    TEXT("encounter"),Projected.GetState().EncounterDefinitionId)):nullptr;
                if (!Plan || !Plan->RankRules.Id.IsValid() || Runtime->ActiveNativeRankRecovery.IsEmpty()) return true;
                for (const auto& Op:Rule.Operations)
                    if ((Op.Kind==E::RankDevelopment || Op.Kind==E::RankBreakthrough || Op.Kind==E::EffectiveRank) &&
                        (Op.RankRules.Id!=Plan->RankRules.Id || Op.RankRules.System!=Plan->RankRules.System)) return true;
                auto* Source=Cast<UOGEncounterRankDefinition>(Library->Resolve(Plan->RankRules.System,Plan->RankRules.Id));
                TArray<uint8> Bytes;
                if (!Source || !FBase64::Decode(Runtime->ActiveNativeRankRecovery,Bytes) || Bytes.IsEmpty())
                { Failure=TEXT("Cannot recover the admitted Rank ordering for live development."); return false; }
                FMemoryReader Reader(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Reader,false);
                FOGEncounterRankRules Original; FOGEncounterRankRules::StaticStruct()->SerializeItem(Archive,&Original,nullptr);
                if (Archive.IsError() || !Reader.AtEnd() || !Original.Validate(Failure) ||
                    !FOGEncounterRankRules::StaticStruct()->CompareScriptStruct(&Original,&Source->Rules,0))
                { Failure=TEXT("Live development requires the exact originally accepted Rank profile."); return false; }
                if (Member->RankProjection.RankId.IsValid() && !Original.OrderedRanks.Contains(Member->RankProjection.RankId)) return true;
                Proof.SetStringField(TEXT("rank_profile"),Plan->RankRules.Id.ToString());
            }
            Proof.SetStringField(TEXT("identity_id"),Member->IdentityId.ToString());
            Proof.SetStringField(TEXT("version_id"),Member->SkillSet.CurrentForm.ToString());
            Proof.SetStringField(TEXT("life_id"),Vitality.LifeId.ToString());
            Proof.SetStringField(TEXT("vitality_receipt"),Vitality.ReceiptId.ToString());
            Proof.SetStringField(TEXT("hp_exact"),Member->CurrentHp.ToExactString());
            Proof.SetStringField(TEXT("maximum_hp_exact"),Member->Stats.MaxHp.ToExactString());
            Proof.SetStringField(TEXT("rank_id"),Member->RankProjection.RankId.ToString());
            Proof.SetNumberField(TEXT("level"),Member->RankProjection.Level);
            Proof.SetBoolField(TEXT("effective_override"),Member->RankProjection.bUsingEffectiveOverride);
            Compatible=true;
            return true;
        };
        return true;
    };
}
