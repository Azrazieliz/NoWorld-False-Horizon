#include "Intelligence/OGCombatCandidateEvaluation.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Content/OGDefinitionLibrary.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGCharacterWorldStateService.h"
#include "Dom/JsonObject.h"
#include "IPlatformCrypto.h"
#include "PlatformCryptoTypes.h"
#include "JsonObjectConverter.h"
#include "Misc/Base64.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/UnrealType.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
bool Cancelled(const FThreadSafeBool* Flag) { return Flag && static_cast<bool>(*Flag); }
bool Add(int64& Value,int64 Extra,int64 Limit)
{
    if (Value<0 || Extra<0 || Value>Limit || Extra>Limit-Value) return false;
    Value+=Extra; return true;
}
bool Multiply(int64 A,int64 B,int64 Limit,int64& Out)
{
    if (A<0 || B<0 || (A && B>Limit/A)) return false;
    Out=A*B; return true;
}
bool ValidGrant(const FOGCombatCandidateGrant& G)
{
    return G.MaximumScenarios>0 && G.MaximumActions>0 && G.MaximumModelBytes>0 &&
        G.MaximumExpansionUnits>0 && G.MaximumOutcomeBytes>0 && G.MaximumLogEvents>0;
}
int64 Utf8Size(const FString& Text) { FTCHARToUTF8 Bytes(*Text); return Bytes.Length(); }
FString Encode(const FObject& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
TSharedPtr<FJsonValue> Ordered(const TSharedPtr<FJsonValue>& Value)
{
    if (Value->Type==EJson::Object)
    {
        auto Result=MakeShared<FJsonObject>(); TArray<FString> Keys; Value->AsObject()->Values.GetKeys(Keys); Keys.Sort();
        for (const auto& Key:Keys) Result->SetField(Key,Ordered(Value->AsObject()->Values[Key]));
        return MakeShared<FJsonValueObject>(Result);
    }
    if (Value->Type==EJson::Array)
    { TArray<TSharedPtr<FJsonValue>> Rows; for (const auto& Row:Value->AsArray()) Rows.Add(Ordered(Row)); return MakeShared<FJsonValueArray>(Rows); }
    return Value;
}
FString Canonical(const FObject& Object) { return Encode(Ordered(MakeShared<FJsonValueObject>(Object))->AsObject()); }
bool Digest(const FString& Text,FString& Out,FString& Error)
{
    auto Crypto=IPlatformCrypto::Get().CreateContext();
    if (!Crypto) { Error=TEXT("Combat model hashing is unavailable."); return false; }
    auto Hash=Crypto->CreateSHA256Hasher(); FTCHARToUTF8 Bytes(*Text); uint8 Value[32];
    if (Hash.Init()!=EPlatformCryptoResult::Success ||
        Hash.Update(MakeArrayView<const uint8>(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()))!=EPlatformCryptoResult::Success ||
        Hash.Finalize(MakeArrayView(Value))!=EPlatformCryptoResult::Success)
    { Error=TEXT("Combat model hashing failed."); return false; }
    Out=BytesToHex(Value,32).ToLower(); return true;
}
FOGEntityId Stable(const FString& Text)
{ FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,Guid); return FOGEntityId(Guid); }
FString SkillKey(const FOGCombatUnitState& Unit,const FOGContentId& Skill)
{
    // Length prefixes preserve arbitrary admitted content identifiers.
    const FString Identity=Unit.IdentityId.ToString(),Version=Unit.SkillSet.CurrentForm.ToString(),Id=Skill.ToString();
    return Unit.UnitEntityId.ToString()+TEXT(":")+LexToString(Identity.Len())+TEXT(":")+Identity+
        TEXT(":")+LexToString(Version.Len())+TEXT(":")+Version+TEXT(":")+LexToString(Id.Len())+TEXT(":")+Id;
}
FOGRankSuppressionQuery RankQuery(const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,FName Channel)
{
    FOGRankSuppressionQuery Q; Q.SourceUnitId=Source.UnitEntityId; Q.TargetUnitId=Target.UnitEntityId;
    Q.SourceRankId=Source.RankProjection.RankId; Q.TargetRankId=Target.RankProjection.RankId;
    Q.SourceLevel=Source.RankProjection.Level; Q.TargetLevel=Target.RankProjection.Level; Q.ChannelId=Channel; return Q;
}
FString RankKey(const FOGRankSuppressionQuery& Q)
{
    const FString Source=Q.SourceRankId.ToString(),Target=Q.TargetRankId.ToString(),Channel=Q.ChannelId.ToString();
    return Q.SourceUnitId.ToString()+TEXT(":")+Q.TargetUnitId.ToString()+TEXT(":")+
        LexToString(Source.Len())+TEXT(":")+Source+TEXT(":")+LexToString(Target.Len())+TEXT(":")+Target+
        TEXT(":")+LexToString(Q.SourceLevel)+TEXT(":")+LexToString(Q.TargetLevel)+TEXT(":")+
        LexToString(Channel.Len())+TEXT(":")+Channel;
}
bool LocalCondition(const FOGNativeMechanicalCondition& Condition)
{
    for (const auto& Node:Condition.Nodes)
        switch (Node.Kind)
        {
        case EOGNativeConditionKind::Capability:
        case EOGNativeConditionKind::CanonicalRequirement:
        case EOGNativeConditionKind::SpatialDistance:
        case EOGNativeConditionKind::SpatialLineOfSight:
        case EOGNativeConditionKind::FieldMembership: return false;
        default: break;
        }
    return true;
}
template<class T> bool StructObject(const T& Value,FObject& Out)
{
    Out=MakeShared<FJsonObject>();
    // The internal and source encodings retain exact large magnitudes and all
    // 64-bit counters; JSON doubles are not an authority for these values.
    const auto Exact=FJsonObjectConverter::CustomExportCallback::CreateLambda([](FProperty* Property,const void* Address)->TSharedPtr<FJsonValue>
    {
        if (const auto* Integer=CastField<FInt64Property>(Property))
            return MakeShared<FJsonValueString>(LexToString(Integer->GetPropertyValue(Address)));
        if (const auto* Integer=CastField<FUInt64Property>(Property))
            return MakeShared<FJsonValueString>(LexToString(Integer->GetPropertyValue(Address)));
        if (const auto* Struct=CastField<FStructProperty>(Property))
        {
            if (Struct->Struct==FOGLargeNumber::StaticStruct())
                return MakeShared<FJsonValueString>(static_cast<const FOGLargeNumber*>(Address)->ToExactString());
            if (Struct->Struct==FOGEntityId::StaticStruct())
                return MakeShared<FJsonValueString>(static_cast<const FOGEntityId*>(Address)->ToString());
            if (Struct->Struct==FOGContentId::StaticStruct())
                return MakeShared<FJsonValueString>(static_cast<const FOGContentId*>(Address)->ToString());
        }
        return nullptr;
    });
    return FJsonObjectConverter::UStructToJsonObject(T::StaticStruct(),&Value,Out.ToSharedRef(),0,0,&Exact);
}
bool EncodeEvidence(const FOGCombatCandidateEvaluationResult& Result,FString& Out,FString& Error)
{
    auto Root=MakeShared<FJsonObject>(); Root->SetStringField(TEXT("schema"),TEXT("noworld.combat-candidate-evidence.v1"));
    Root->SetStringField(TEXT("kind"),TEXT("conditional_declarative_execution"));
    Root->SetBoolField(TEXT("canonical_truth"),false); Root->SetBoolField(TEXT("future_prediction"),false);
    Root->SetBoolField(TEXT("probability_estimate"),false); Root->SetBoolField(TEXT("live_state_mutated"),false);
    Root->SetStringField(TEXT("perspective_id"),Result.ModelKnowledge.OwnerEntityId.ToString());
    Root->SetStringField(TEXT("battle_id"),Result.ModelKnowledge.SubjectEntityId.ToString());
    Root->SetStringField(TEXT("model_fact_key"),Result.ModelKnowledge.FactKey.ToString());
    Root->SetStringField(TEXT("model_fingerprint"),Result.ModelFingerprint);
    Root->SetStringField(TEXT("belief_state"),Result.ModelKnowledge.BeliefState.ToString());
    Root->SetNumberField(TEXT("belief_confidence_bps"),Result.ModelKnowledge.ConfidenceBps);
    Root->SetStringField(TEXT("source_event_id"),Result.ModelKnowledge.SourceEventId.ToString());
    Root->SetStringField(TEXT("updated_tick_exact"),LexToString(Result.ModelKnowledge.UpdatedWorldTick));
    Root->SetStringField(TEXT("reserved_expansion_units_exact"),LexToString(Result.ReservedExpansionUnits));
    Root->SetStringField(TEXT("opponent_actions"),TEXT("explicit_scenario_assumptions"));
    Root->SetStringField(TEXT("sampling"),TEXT("independent_branch_identity_not_live_rng"));
    Root->SetStringField(TEXT("integer_encoding"),TEXT("int64_decimal_strings"));
    Root->SetStringField(TEXT("magnitude_encoding"),TEXT("FOGLargeNumber.ToExactString"));
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Outcome:Result.Outcomes)
    {
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("scenario_id"),Outcome.ScenarioId.ToString());
        Row->SetStringField(TEXT("sample_id"),Outcome.SampleId.ToString()); Row->SetStringField(TEXT("branch_id"),Outcome.BranchId.ToString());
        Row->SetNumberField(TEXT("resolved_actions"),Outcome.ResolvedActions);
        Row->SetBoolField(TEXT("entire_sequence_resolved"),Outcome.bEntireSequenceResolved);
        Row->SetStringField(TEXT("stop_reason"),Outcome.StopReason);
        FObject State;
        if (!StructObject(Outcome.ConditionalState,State)) { Error=TEXT("Cannot encode conditional combat state."); return false; }
        Row->SetObjectField(TEXT("conditional_state"),State);
        TArray<TSharedPtr<FJsonValue>> Actions,Events,Reactions;
        for (const auto& V:Outcome.ResolvedIntents)
        { FObject O; if (!StructObject(V,O)) return false; Actions.Add(MakeShared<FJsonValueObject>(O)); }
        for (const auto& V:Outcome.ConditionalEvents)
        { FObject O; if (!StructObject(V,O)) return false; Events.Add(MakeShared<FJsonValueObject>(O)); }
        for (const auto& V:Outcome.ConditionalReactions)
        { FObject O; if (!StructObject(V,O)) return false; Reactions.Add(MakeShared<FJsonValueObject>(O)); }
        Row->SetArrayField(TEXT("resolved_intents"),Actions); Row->SetArrayField(TEXT("conditional_events"),Events);
        Row->SetArrayField(TEXT("conditional_reactions"),Reactions);
        if (!Outcome.ConsideredAlternatives.IsEmpty())
        {
            TArray<TSharedPtr<FJsonValue>> Selections;
            for (const auto& Selection:Outcome.ConsideredAlternatives)
            {
                auto V=MakeShared<FJsonObject>();
                V->SetNumberField(TEXT("step_index"),Selection.StepIndex);
                V->SetNumberField(TEXT("alternative_index"),Selection.AlternativeIndex);
                V->SetStringField(TEXT("source_unit_id"),Selection.Intent.SourceUnitId.ToString());
                V->SetStringField(TEXT("skill_id"),Selection.Intent.SkillId.ToString());
                TArray<TSharedPtr<FJsonValue>> Targets;
                for (const auto& Target:Selection.Intent.TargetUnitIds) Targets.Add(MakeShared<FJsonValueString>(Target.ToString()));
                V->SetArrayField(TEXT("target_unit_ids"),Targets);
                V->SetBoolField(TEXT("legal_in_conditional_state"),Selection.bLegal);
                V->SetStringField(TEXT("rejection_reason"),Selection.RejectionReason);
                Selections.Add(MakeShared<FJsonValueObject>(V));
            }
            Row->SetArrayField(TEXT("considered_alternatives"),Selections);
        }
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Root->SetArrayField(TEXT("scenarios"),Rows); Out=Encode(Root); return true;
}
}

struct FOGCombatCandidateEvaluation::FModel
{
    FOGTurnBattle Detached;
    FString Json,Fingerprint;
    int64 BaseExpansion=0;
    int64 MaximumPacketExecutions=0;
    int64 MaximumEffectOperations=0;
    int64 MaximumDirectApplications=0;
    int64 MaximumComposedApplications=0;
    int64 MaximumConditionNodes=0;
    int64 MaximumRuleNodes=0;
    int64 ReactionsPerRoot=0;
    int64 TriggerActions=0;
};

bool FOGCombatCandidateEvaluation::IsolatedProjection(const FOGTurnBattle& B)
{
    if (!B.MechanismStates.IsEmpty() || !B.WorldCasts.IsEmpty() || !B.WorldDeliveryRoots.IsEmpty() ||
        !B.WorldProjectiles.IsEmpty() || !B.NativeFields.IsEmpty() || !B.FieldStatProjections.IsEmpty() ||
        !B.FieldRuleProjections.IsEmpty() || !B.DomainStatProjections.IsEmpty() || !B.DomainRuleProjections.IsEmpty() ||
        !B.DomainConditionEffectIds.IsEmpty() || !B.DomainConstructedPowerConsumers.IsEmpty()) return false;
    if (B.DomainProjectionEvidenceJson.IsEmpty()) return true;
    // ApplyCombatProjection emits its envelope even if not one participant
    // received a Domain projection. Do not equate that case with either a
    // real source, an unreadable receipt or an unknown future envelope.
    FObject Receipt; FString Error;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    return UOGDefinitionLibrary::ValidateUnambiguousJson(B.DomainProjectionEvidenceJson,Error) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(B.DomainProjectionEvidenceJson),Receipt) &&
        Receipt && Receipt->Values.Num()==1 && Receipt->TryGetArrayField(TEXT("domain_projections"),Rows) &&
        Rows && Rows->IsEmpty();
}

bool FOGCombatCandidateEvaluation::MatchesReconciledFrontier(const FOGTurnBattle& Admitted,const FOGTurnBattle& Candidate)
{
    return IsolatedProjection(Candidate) && Admitted.GetNativeAbilityRevision()==Candidate.GetNativeAbilityRevision() &&
        Admitted.GetLog().GetNextSequence()==Candidate.GetLog().GetNextSequence() &&
        FOGTurnBattleState::StaticStruct()->CompareScriptStruct(&Admitted.GetState(),&Candidate.GetState(),0);
}

bool FOGCombatCandidateEvaluation::PrepareModel(const FOGTurnBattle& B,const FOGCombatCandidateGrant& G,
    FModel& Out,EOGCombatCandidateAvailability& Availability,FString& Error,const FThreadSafeBool* Cancellation)
{
    Error.Reset(); Availability=EOGCombatCandidateAvailability::UnsupportedModel;
    if (!IsInGameThread() || !ValidGrant(G))
    { Error=TEXT("Combat candidate inquiry requires the settled game thread and positive explicit work grants."); return false; }
    const auto Unavailable=[&](const TCHAR* Why)
    { Error=Why; return true; };
    const auto Exhausted=[&]()
    { Availability=EOGCombatCandidateAvailability::GrantExhausted; Error=TEXT("The combat model exceeds the inquiry's structural work grant."); return true; };
    if (Cancelled(Cancellation)) { Availability=EOGCombatCandidateAvailability::Cancelled; return true; }
    if (B.State.ExecutionMode!=EOGCombatExecutionMode::Turn || B.State.Status!=EOGTurnBattleStatus::Running ||
        B.bCombatMutationCandidate || B.bExternalCombatStateBorrowed || B.NativeRootActivationBudget ||
        B.NativeReactionProof.IsSet() || B.WorldExecutionProof.IsSet() || B.NativeProjectileProof.IsSet() ||
        B.NativeDamageRuleContext.IsSet() || !B.NativeDamageRecipientPath.IsEmpty() || B.bSettlingIndependentDelivery ||
        B.bAuthorizedRevivalHealInProgress || B.bRefreshingNativeFields ||
        !B.PendingTriggeredActions.IsEmpty() || !B.OutstandingTriggeredActionSequences.IsEmpty() ||
        !B.PendingDefeatedUnitIds.IsEmpty() || B.TriggerRuntime.HasQueuedActions())
        return Unavailable(TEXT("A detached model requires a fully settled running Turn encounter."));
    if (!IsolatedProjection(B))
        return Unavailable(TEXT("The encounter contains specialized, World, field or canonical Domain state outside this detached model."));
    if (B.State.Units.IsEmpty()) return Unavailable(TEXT("The encounter has no complete admitted participants."));
    Out.BaseExpansion=B.State.Units.Num();
    const int64 HistoryWork=B.Log.GetMaximumRetainedEvidenceUnits();
    int64 CompletionWork=0;
    for (const auto& History:B.NativeCompletedSkills)
        if (!Add(CompletionWork,History.Value.Num(),G.MaximumExpansionUnits)) return Exhausted();
    // At most an event plus two exact positive quantity records per
    // uncompressed packet. The detached inquiry cannot assume free scans.
    if (!Add(Out.BaseExpansion,HistoryWork,G.MaximumExpansionUnits) ||
        !Add(Out.BaseExpansion,CompletionWork,G.MaximumExpansionUnits) ||
        !Add(Out.BaseExpansion,B.NativeAbilities.Num(),G.MaximumExpansionUnits) ||
        !Add(Out.BaseExpansion,B.NativeEffectDefinitions.Num(),G.MaximumExpansionUnits)) return Exhausted();
    TSet<FOGContentId> Identities;
    for (const auto& Unit:B.State.Units)
    {
        if (FOGNativeCombatMechanisms::Find(Unit) || Identities.Contains(Unit.IdentityId))
            return Unavailable(TEXT("Native mechanism or identity-exclusivity callbacks cannot be executed as a declarative hypothetical."));
        Identities.Add(Unit.IdentityId);
        if (!Add(Out.BaseExpansion,Unit.NativeEffects.Num()+static_cast<int64>(Unit.BattleResources.Num()),G.MaximumExpansionUnits)) return Exhausted();
    }
    // History predicates have work proportional to the retained event span.
    // Charge a conservative bound on that actual scan to the inquiry, without
    // introducing a limitation into canonical gameplay or native mechanics.
    const auto ChargeCondition=[&](const FOGNativeMechanicalCondition& Condition,int64 Repeats,int64& Total)
    {
        int64 Work=Condition.Nodes.Num();
        for (const auto& Node:Condition.Nodes)
            if (Node.Kind==EOGNativeConditionKind::PriorCombatConsequence)
            {
                int64 Scan=HistoryWork;
                if (!Add(Scan,G.MaximumLogEvents,G.MaximumExpansionUnits) ||
                    (Node.Consequence.bAfterSourceLastResolution &&
                        (!Add(Scan,CompletionWork,G.MaximumExpansionUnits) ||
                         !Add(Scan,G.MaximumLogEvents,G.MaximumExpansionUnits))) ||
                    !Add(Work,Scan,G.MaximumExpansionUnits)) return false;
            }
        return Multiply(Work,Repeats,G.MaximumExpansionUnits,Work) && Add(Total,Work,G.MaximumExpansionUnits);
    };
    for (const auto& Pair:B.NativeAbilities)
    {
        const auto& A=Pair.Value;
        if (!A.RequiredSourceCapabilities.IsEmpty()) return Unavailable(TEXT("A skill depends on live canonical source capabilities."));
        int64 Packets=0,Direct=0,Composed=0,Conditions=0;
        if (!LocalCondition(A.SourceAcceptanceCondition) || !LocalCondition(A.RecipientAcceptanceCondition))
            return Unavailable(TEXT("A skill acceptance condition requires live canonical or native spatial evidence."));
        if (!ChargeCondition(A.SourceAcceptanceCondition,1,Conditions) || !ChargeCondition(A.RecipientAcceptanceCondition,1,Conditions)) return Exhausted();
        for (const auto& P:A.Packets)
        {
            if (!LocalCondition(P.Condition)) return Unavailable(TEXT("A skill condition depends on canonical or native spatial evidence."));
            if (!Add(Packets,P.Repeats,G.MaximumExpansionUnits) ||
                !ChargeCondition(P.Condition,P.Repeats,Conditions) ||
                !Add(Conditions,static_cast<int64>(P.Scaling.Num()),G.MaximumExpansionUnits)) return Exhausted();
        }
        for (const auto& Op:A.Effects)
        {
            if (!LocalCondition(Op.Condition) || Op.Operation==EOGNativeEffectOperation::CanonicalOperation ||
                Op.Operation==EOGNativeEffectOperation::BeginField || Op.Operation==EOGNativeEffectOperation::EndField)
                return Unavailable(TEXT("An effect operation requires canonical or native field authority."));
            if (Op.Operation==EOGNativeEffectOperation::Apply) ++Direct;
            if (Op.IsComposedApplication()) ++Composed;
            if (!ChargeCondition(Op.Condition,1,Conditions)) return Exhausted();
        }
        for (const auto* Program:{&A.BeforeEffectProgram,&A.AfterEffectProgram})
            for (const auto& Node:*Program)
            {
                if (!LocalCondition(Node.Condition)) return Unavailable(TEXT("A composed operation depends on nonlocal evidence."));
                if (!ChargeCondition(Node.Condition,1,Conditions) ||
                    !Add(Conditions,1+static_cast<int64>(Node.Children.Num()),G.MaximumExpansionUnits)) return Exhausted();
            }
        if (!Add(Out.BaseExpansion,Packets,G.MaximumExpansionUnits) ||
            !Add(Out.BaseExpansion,A.Effects.Num(),G.MaximumExpansionUnits) ||
            !Add(Out.BaseExpansion,Conditions,G.MaximumExpansionUnits)) return Exhausted();
        Out.MaximumPacketExecutions=FMath::Max(Out.MaximumPacketExecutions,Packets);
        Out.MaximumEffectOperations=FMath::Max(Out.MaximumEffectOperations,static_cast<int64>(A.Effects.Num()));
        Out.MaximumDirectApplications=FMath::Max(Out.MaximumDirectApplications,Direct);
        Out.MaximumComposedApplications=FMath::Max(Out.MaximumComposedApplications,Composed);
        Out.MaximumConditionNodes=FMath::Max(Out.MaximumConditionNodes,Conditions);
    }
    for (const auto& Pair:B.NativeEffectDefinitions)
    {
        int64 Nodes=Pair.Value.Rules.Num()+static_cast<int64>(Pair.Value.Modifiers.Num());
        for (const auto& Rule:Pair.Value.Rules)
        {
            if (!LocalCondition(Rule.Condition) || !LocalCondition(Rule.RedirectRecipientCondition))
                return Unavailable(TEXT("An active effect rule depends on nonlocal evidence."));
            if (!ChargeCondition(Rule.Condition,1,Nodes) || !ChargeCondition(Rule.RedirectRecipientCondition,1,Nodes)) return Exhausted();
        }
        if (!Add(Out.BaseExpansion,Nodes,G.MaximumExpansionUnits)) return Exhausted();
        Out.MaximumRuleNodes=FMath::Max(Out.MaximumRuleNodes,Nodes);
    }
    for (const auto& Binding:B.TriggerRuntime.GetBindings())
    {
        const auto* Rule=B.NativePassiveRules.Find(FOGTurnBattle::NativePassiveKey(Binding.OwnerUnitId,Binding.Trigger.TriggerId));
        if (!Rule || !Rule->Rule.SpecializedActionIds.IsEmpty())
            return Unavailable(TEXT("The trigger queue contains an external or specialized consumer."));
        for (const auto& Condition:Binding.Trigger.Conditions)
            if (!OGNativePassivePredicates::IsSupported(Condition.Predicate))
                return Unavailable(TEXT("A passive condition requires an external predicate callback."));
        int64 Reactions=0;
        if (Rule->Rule.MaximumActivationsPerRoot<=0 ||
            !Multiply(Rule->Rule.MaximumActivationsPerRoot,Binding.Trigger.ActionIds.Num(),G.MaximumExpansionUnits,Reactions) ||
            !Add(Out.ReactionsPerRoot,Reactions,G.MaximumExpansionUnits) ||
            !Add(Out.TriggerActions,Binding.Trigger.ActionIds.Num(),G.MaximumExpansionUnits) ||
            !Add(Out.BaseExpansion,Binding.Trigger.Conditions.Num(),G.MaximumExpansionUnits)) return Exhausted();
    }
    int64 RankQueries=0;
    if (!Multiply(B.State.Units.Num(),B.State.Units.Num(),G.MaximumExpansionUnits,RankQueries) ||
        !Multiply(RankQueries,6,G.MaximumExpansionUnits,RankQueries) ||
        !Add(Out.BaseExpansion,RankQueries,G.MaximumExpansionUnits)) return Exhausted();

    // Only the two documented read-only authority contracts are queried once.
    // None of their original closures survives in the branch.
    TMap<FString,bool> Skills; TMap<FString,int32> Ranks;
    TArray<TSharedPtr<FJsonValue>> SkillRows,RankRows;
    TArray<const FOGCombatUnitState*> Units;
    for (const auto& U:B.State.Units) Units.Add(&U);
    Units.Sort([](const auto& A,const auto& C){return A.UnitEntityId.ToString()<C.UnitEntityId.ToString();});
    for (const auto* Unit:Units)
    {
        if (Cancelled(Cancellation)) { Availability=EOGCombatCandidateAvailability::Cancelled; return true; }
        if (!B.SkillAuthority) continue;
        TArray<FOGContentId> Ids=Unit->SkillSet.ActiveSkills;
        for (const auto& Id:Unit->SkillSet.PassiveSkills) Ids.AddUnique(Id);
        for (const auto& Id:Unit->SkillSet.GetUltimateSkills()) Ids.AddUnique(Id);
        for (const auto& Pair:B.NativeAbilities)
            if (Pair.Value.MatchesSource(Unit->IdentityId,Unit->SkillSet.CurrentForm)) Ids.AddUnique(Pair.Value.SkillId);
        for (const auto& Pair:B.NativePassiveRules)
            if (Pair.Value.OwnerUnitId==Unit->UnitEntityId) Ids.AddUnique(Pair.Value.PassiveSkillId);
        Ids.Sort([](const auto& A,const auto& C){return A.ToString()<C.ToString();});
        for (const auto& Id:Ids)
        {
            if (!Add(Out.BaseExpansion,1,G.MaximumExpansionUnits)) return Exhausted();
            bool Allowed=false;
            if (!B.SkillAuthority(*Unit,Id,Allowed,Error))
            { Availability=EOGCombatCandidateAvailability::UnsupportedModel; return true; }
            const FString Key=SkillKey(*Unit,Id); Skills.Add(Key,Allowed);
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("key"),Key); Row->SetBoolField(TEXT("allowed"),Allowed);
            SkillRows.Add(MakeShared<FJsonValueObject>(Row));
        }
    }
    const TArray<FName> Channels={OGRankSuppressionChannels::Damage(),OGRankSuppressionChannels::EffectPenetration(),
        OGRankSuppressionChannels::ResistanceBreak(),OGRankSuppressionChannels::Control(),
        OGRankSuppressionChannels::Perception(),OGRankSuppressionChannels::PresenceTolerance()};
    for (const auto* Source:Units)
        for (const auto* Target:Units)
            for (const auto Channel:Channels)
            {
                if (Cancelled(Cancellation)) { Availability=EOGCombatCandidateAvailability::Cancelled; return true; }
                int32 Value=0;
                if (!B.ResolveRankSuppressionMultiplier(Source->UnitEntityId,Target->UnitEntityId,Channel,Value,Error)) return true;
                const FString Key=RankKey(RankQuery(*Source,*Target,Channel)); Ranks.Add(Key,Value);
                auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("key"),Key); Row->SetNumberField(TEXT("multiplier_bps"),Value);
                RankRows.Add(MakeShared<FJsonValueObject>(Row));
            }
    Out.Detached=B;
    Out.Detached.DomainProjectionEvidenceJson.Reset(); // Only a proven vacant envelope reaches here.
    // Use only the exact history represented in the observed checkpoint,
    // never an extra span of live diagnostics not held by this perspective.
    Out.Detached.CompactSettledHistory(true);
    Out.Detached.SourceCapabilities={}; Out.Detached.CanonicalConditions={}; Out.Detached.CanonicalOperations={};
    Out.Detached.SpatialConditions={}; Out.Detached.NativeFieldWitnesses={}; Out.Detached.NativeFallbackConditions={};
    Out.Detached.IdentityContext.Override={}; Out.Detached.TriggerRuntime.SetConditionEvaluator({});
    Out.Detached.SkillAuthority={}; Out.Detached.RankSuppressionResolver={};
    if (B.SkillAuthority)
        Out.Detached.SkillAuthority=[Values=MoveTemp(Skills)](const FOGCombatUnitState& Unit,const FOGContentId& Skill,bool& Allowed,FString& Why)
        {
            const auto* Value=Values.Find(SkillKey(Unit,Skill));
            if (!Value) { Allowed=false; Why=TEXT("The hypothetical requested skill authority absent from its frozen model."); return false; }
            Allowed=*Value; return true;
        };
    Out.Detached.RankSuppressionResolver=[Values=MoveTemp(Ranks)](const FOGRankSuppressionQuery& Query,int32& Multiplier,FString& Why)
    {
        const auto* Value=Values.Find(RankKey(Query));
        if (!Value) { Multiplier=0; Why=TEXT("The hypothetical requested Rank authority absent from its frozen model."); return false; }
        Multiplier=*Value; return true;
    };
    TArray<uint8> Checkpoint;
    if (!Out.Detached.ExportNativeCheckpoint(Checkpoint,Error)) return true;
    if (Checkpoint.Num()>G.MaximumModelBytes) return Exhausted();
    auto Model=MakeShared<FJsonObject>(); Model->SetStringField(TEXT("schema"),TEXT("noworld.known-combat-model.v1"));
    Model->SetStringField(TEXT("battle_id"),B.State.BattleId.ToString());
    Model->SetStringField(TEXT("checkpoint_base64"),FBase64::Encode(Checkpoint));
    Model->SetBoolField(TEXT("skill_authority_present"),static_cast<bool>(B.SkillAuthority));
    Model->SetArrayField(TEXT("frozen_skill_authority"),SkillRows); Model->SetArrayField(TEXT("frozen_rank_authority"),RankRows);
    Model->SetStringField(TEXT("integer_encoding"),TEXT("int64_decimal_strings"));
    Model->SetStringField(TEXT("magnitude_encoding"),TEXT("FOGLargeNumber.ToExactString"));
    // The semantic consumer receives real typed mechanics as well as the exact
    // checkpoint identity. It need not understand an opaque Unreal byte stream
    // or infer unobserved values from ability names.
    FObject State;
    if (!StructObject(B.State,State)) { Error=TEXT("Cannot encode the observed declarative combat state."); return false; }
    Model->SetObjectField(TEXT("state"),State);
    auto Abilities=MakeShared<FJsonObject>();
    for (const auto& Pair:B.NativeAbilities)
    { FObject Object; if (!StructObject(Pair.Value,Object)) return false; Abilities->SetObjectField(Pair.Key,Object); }
    Model->SetObjectField(TEXT("admitted_abilities"),Abilities);
    auto Effects=MakeShared<FJsonObject>();
    for (const auto& Pair:B.NativeEffectDefinitions)
    { FObject Object; if (!StructObject(Pair.Value,Object)) return false; Effects->SetObjectField(Pair.Key.ToString(),Object); }
    Model->SetObjectField(TEXT("admitted_effects"),Effects);
    auto Resources=MakeShared<FJsonObject>();
    for (const auto& Pair:B.NativeResourceSpecifications)
    { FObject Object; if (!StructObject(Pair.Value,Object)) return false; Resources->SetObjectField(Pair.Key,Object); }
    Model->SetObjectField(TEXT("admitted_resources"),Resources);
    auto Passives=MakeShared<FJsonObject>();
    for (const auto& Pair:B.NativePassiveRules)
    {
        FObject Object; if (!StructObject(Pair.Value.Rule,Object)) return false;
        Object->SetStringField(TEXT("owner_unit_id"),Pair.Value.OwnerUnitId.ToString());
        Object->SetStringField(TEXT("passive_skill_id"),Pair.Value.PassiveSkillId.ToString());
        Passives->SetObjectField(Pair.Key,Object);
    }
    Model->SetObjectField(TEXT("admitted_passives"),Passives);
    auto Owners=MakeShared<FJsonObject>(),Ready=MakeShared<FJsonObject>(),Epochs=MakeShared<FJsonObject>();
    for (const auto& Pair:B.NativeOwnerActions) Owners->SetStringField(Pair.Key.ToString(),LexToString(Pair.Value));
    for (const auto& Pair:B.NativeAbilityReadyActions) Ready->SetStringField(Pair.Key,LexToString(Pair.Value));
    for (const auto& Pair:B.NativeOwnerActionEpochs) Epochs->SetStringField(Pair.Key.ToString(),LexToString(Pair.Value));
    Model->SetObjectField(TEXT("owner_actions_exact"),Owners); Model->SetObjectField(TEXT("ability_ready_owner_actions_exact"),Ready);
    Model->SetObjectField(TEXT("owner_action_epochs_exact"),Epochs);
    auto Counts=MakeShared<FJsonObject>();
    for (const auto& Pair:B.NativeOwnerActivationCounts)
    { auto Value=MakeShared<FJsonObject>(); Value->SetStringField(TEXT("epoch_exact"),LexToString(Pair.Value.Epoch));
        Value->SetNumberField(TEXT("count"),Pair.Value.Count); Counts->SetObjectField(Pair.Key,Value); }
    Model->SetObjectField(TEXT("passive_owner_activation_counts"),Counts);
    auto Budgets=MakeShared<FJsonObject>();
    for (const auto& Pair:B.NativeRuleBudgets)
    {
        const auto& Budget=Pair.Value;
        FObject Terms;
        if (!StructObject(Budget.Terms,Terms))
        { Error=TEXT("Cannot encode exact authored status rule terms."); return false; }
        auto Object=MakeShared<FJsonObject>();
        Object->SetStringField(TEXT("source_id"),Budget.SourceId.ToString());
        Object->SetStringField(TEXT("recipient_id"),Budget.RecipientId.ToString());
        Object->SetStringField(TEXT("instance_id"),Budget.InstanceId.ToString());
        Object->SetStringField(TEXT("clock_unit_id"),Budget.ClockUnitId.ToString());
        Object->SetStringField(TEXT("effect_id"),Budget.EffectId.ToString());
        Object->SetNumberField(TEXT("rule_index"),Budget.RuleIndex);
        Object->SetStringField(TEXT("epoch_exact"),LexToString(Budget.Epoch));
        Object->SetStringField(TEXT("encounter_uses_exact"),LexToString(Budget.EncounterUses));
        Object->SetStringField(TEXT("epoch_uses_exact"),LexToString(Budget.EpochUses));
        Object->SetObjectField(TEXT("terms"),Terms);
        Budgets->SetObjectField(Pair.Key,Object);
    }
    Model->SetObjectField(TEXT("rule_budgets"),Budgets);
    auto Completed=MakeShared<FJsonObject>();
    for (const auto& Pair:B.NativeCompletedSkills)
    {
        auto SkillsObject=MakeShared<FJsonObject>();
        for (const auto& Skill:Pair.Value) SkillsObject->SetStringField(Skill.Key.ToString(),LexToString(Skill.Value));
        Completed->SetObjectField(Pair.Key.ToString(),SkillsObject);
    }
    Model->SetObjectField(TEXT("completed_skill_sequences_exact"),Completed);
    Out.Json=Canonical(Model);
    if (Utf8Size(Out.Json)>G.MaximumModelBytes) return Exhausted();
    if (!Digest(Out.Json,Out.Fingerprint,Error)) return false;
    Availability=EOGCombatCandidateAvailability::Available; return true;
}

bool FOGCombatCandidateEvaluation::CaptureObservation(const FOGTurnBattle& Battle,const FOGCombatCandidateGrant& Grant,
    FString& ModelJson,EOGCombatCandidateAvailability& Availability,FString& Error,const FThreadSafeBool* Cancellation)
{
    ModelJson.Reset(); FModel Model;
    if (!PrepareModel(Battle,Grant,Model,Availability,Error,Cancellation)) return false;
    if (Availability==EOGCombatCandidateAvailability::Available) ModelJson=MoveTemp(Model.Json);
    return true;
}

bool FOGCombatCandidateEvaluation::AdmitKnownModel(IOGWorldStore& Store,const FOGTurnBattle& Battle,
    const FOGEntityId& Perspective,FName ModelFactKey,int64 WorldTick,
    const FOGCombatCandidateGrant& G,FModel& Model,FOGCombatCandidateEvaluationResult& Out,
    FString& Error,const FThreadSafeBool* Cancellation)
{
    const auto Unavailable=[&](EOGCombatCandidateAvailability Kind,const TCHAR* Detail)
    { Out.Availability=Kind; Out.Detail=Detail; return true; };
    bool Found=false;
    if (!Store.TryReadKnowledgeFact(Perspective,ModelFactKey,Battle.State.BattleId,Found,Out.ModelKnowledge,Error)) return false;
    const auto& Known=Out.ModelKnowledge;
    if (!Found || Known.OwnerEntityId!=Perspective || Known.SubjectEntityId!=Battle.State.BattleId ||
        Known.FactKey!=ModelFactKey || Known.LearnedWorldTick<0 || Known.UpdatedWorldTick<Known.LearnedWorldTick ||
        Known.UpdatedWorldTick>WorldTick || Known.BeliefState.IsNone() || Known.ConfidenceBps<0 || Known.ConfidenceBps>10000 ||
        !Known.SourceEventId.IsValid() || (Known.bHasEvidenceWorldTick && (Known.EvidenceWorldTick<0 || Known.EvidenceWorldTick>WorldTick)) ||
        Utf8Size(Known.ValueJson)>G.MaximumModelBytes)
        return Unavailable(EOGCombatCandidateAvailability::IncompleteKnowledge,TEXT("The perspective has no complete current combat model with actual causal evidence."));
    bool Visible=false;
    // Reuse the canonical observation/communication proof, including exact
    // value, participant, belief and evidence-clock lineage. A received belief
    // may retain an older evidence tick than its later resolution receipt.
    if (!FOGCharacterWorldStateService::VerifyKnowledgeReceipt(Store,Known,WorldTick,Visible,Error)) return false;
    if (!Visible)
        return Unavailable(EOGCombatCandidateAvailability::IncompleteKnowledge,TEXT("The model's recorded observation or communication evidence is unavailable at this clock."));
    FObject KnownObject; FString ParseError;
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Known.ValueJson,ParseError) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Known.ValueJson),KnownObject) || !KnownObject)
        return Unavailable(EOGCombatCandidateAvailability::IncompleteKnowledge,TEXT("The known combat model is incomplete or ambiguous."));
    EOGCombatCandidateAvailability Availability; FString ModelError;
    if (!PrepareModel(Battle,G,Model,Availability,ModelError,Cancellation)) { Error=MoveTemp(ModelError); return false; }
    if (Availability==EOGCombatCandidateAvailability::Cancelled)
        return Unavailable(Availability,TEXT("The inquiry was cancelled during model admission."));
    if (Availability!=EOGCombatCandidateAvailability::Available)
        return Unavailable(EOGCombatCandidateAvailability::IncompleteKnowledge,TEXT("The existing belief cannot establish a complete isolated model under this inquiry's grant."));
    if (Canonical(KnownObject)!=Model.Json)
        return Unavailable(EOGCombatCandidateAvailability::IncompleteKnowledge,TEXT("The existing belief does not contain the exact current complete model; no hidden state is inferred."));
    Out.ModelFingerprint=Model.Fingerprint; Out.ReservedExpansionUnits=Model.BaseExpansion;
    Out.Availability=EOGCombatCandidateAvailability::Available;
    return true;
}

bool FOGCombatCandidateEvaluation::IsCurrentKnownModel(IOGWorldStore& Store,const FOGTurnBattle& Battle,
    const FOGEntityId& Perspective,FName ModelFactKey,const FOGEntityId& ObservationReceipt,
    const FString& ModelFingerprint,int64 WorldTick,const FOGCombatCandidateGrant& G,
    bool& IsCurrent,FString& Error)
{
    IsCurrent=false; Error.Reset();
    if (!IsInGameThread() || !Perspective.IsValid() || ModelFactKey.IsNone() || !ObservationReceipt.IsValid() ||
        ModelFingerprint.IsEmpty() || WorldTick<0 || !ValidGrant(G))
    { Error=TEXT("A live tactical preference requires an exact observation, model and game-thread read grant."); return false; }
    FOGCanonicalReadStamp Before,After;
    if (!Store.TryGetCanonicalReadStamp(Before)) return true;
    FModel Model; FOGCombatCandidateEvaluationResult Result;
    if (!AdmitKnownModel(Store,Battle,Perspective,ModelFactKey,WorldTick,G,Model,Result,Error,nullptr)) return false;
    IsCurrent=Result.Availability==EOGCombatCandidateAvailability::Available &&
        Result.ModelKnowledge.SourceEventId==ObservationReceipt && Result.ModelFingerprint==ModelFingerprint &&
        Store.TryGetCanonicalReadStamp(After) && Before==After;
    return true;
}

bool FOGCombatCandidateEvaluation::EvaluateKnown(IOGWorldStore& Store,const FOGTurnBattle& Battle,
    const FOGEntityId& Perspective,FName ModelFactKey,int64 WorldTick,
    const TArray<FOGCombatCandidateScenario>& Scenarios,const FOGCombatCandidateGrant& G,
    FOGCombatCandidateEvaluationResult& Out,FString& Error,const FThreadSafeBool* Cancellation)
{
    Out={}; Error.Reset();
    if (!IsInGameThread() || !Perspective.IsValid() || ModelFactKey.IsNone() || WorldTick<0 || !ValidGrant(G))
    { Error=TEXT("Combat candidate inquiry has invalid perspective, clock, game-thread ownership or work grants."); return false; }
    const auto Unavailable=[&](EOGCombatCandidateAvailability Kind,const TCHAR* Detail)
    { Out.Availability=Kind; Out.Detail=Detail; Out.Outcomes.Reset(); Out.EvidenceJson.Reset(); return true; };
    if (Cancelled(Cancellation)) return Unavailable(EOGCombatCandidateAvailability::Cancelled,TEXT("The inquiry was cancelled."));
    if (Scenarios.IsEmpty() || Scenarios.Num()>G.MaximumScenarios)
        return Unavailable(EOGCombatCandidateAvailability::GrantExhausted,TEXT("The inquiry exceeds its scenario grant or contains no scenario."));
    int64 Actions=0; TSet<FName> Names;
    for (const auto& Scenario:Scenarios)
    {
        if (Scenario.Id.IsNone() || Names.Contains(Scenario.Id) || !Scenario.SampleId.IsValid() ||
            Scenario.Actions.IsEmpty()==Scenario.Plan.IsEmpty())
        { Error=TEXT("Every conditional scenario requires a unique ID, independent sample identity and one explicit action sequence or plan."); return false; }
        Names.Add(Scenario.Id);
        const auto AdmitIntent=[&](const FOGCombatCandidateIntent& Intent)
        {
            TSet<FOGEntityId> Seen;
            if (!Intent.SourceUnitId.IsValid() || !Intent.SkillId.IsValid() || Intent.TargetUnitIds.Num()>Battle.State.Units.Num()) return false;
            for (const auto& Target:Intent.TargetUnitIds)
            { if (!Target.IsValid() || Seen.Contains(Target)) return false; Seen.Add(Target); }
            return true;
        };
        if (!Scenario.Plan.IsEmpty())
        {
            for (const auto& Step:Scenario.Plan)
            {
                if (Step.Alternatives.IsEmpty())
                { Error=TEXT("Each tactical decision frontier needs explicit alternatives."); return false; }
                if (!Add(Actions,Step.Alternatives.Num(),G.MaximumActions))
                    return Unavailable(EOGCombatCandidateAvailability::GrantExhausted,TEXT("The inquiry exceeds its complete alternative-action grant."));
                for (const auto& Intent:Step.Alternatives)
                    if (!AdmitIntent(Intent))
                    { Error=TEXT("A candidate alternative contains an invalid source, skill or target identity."); return false; }
            }
        }
        else
        {
            if (!Add(Actions,Scenario.Actions.Num(),G.MaximumActions))
                return Unavailable(EOGCombatCandidateAvailability::GrantExhausted,TEXT("The inquiry exceeds its explicit action grant."));
            for (const auto& Intent:Scenario.Actions)
                if (!AdmitIntent(Intent))
                { Error=TEXT("A candidate intent has no admitted source/skill identity or has invalid targets."); return false; }
        }
    }
    FOGCanonicalReadStamp Before,After; const bool HaveStamp=Store.TryGetCanonicalReadStamp(Before);
    FModel Model;
    if (!AdmitKnownModel(Store,Battle,Perspective,ModelFactKey,WorldTick,G,Model,Out,Error,Cancellation)) return false;
    if (Out.Availability!=EOGCombatCandidateAvailability::Available) return true;
    // Branch execution can still deny the inquiry. Do not retain a success
    // disposition while resolving the caller's conditional action set.
    Out.Availability=EOGCombatCandidateAvailability::IncompleteKnowledge;
    int64 TotalEvents=0;
    for (const auto& Scenario:Scenarios)
    {
        if (Cancelled(Cancellation)) return Unavailable(EOGCombatCandidateAvailability::Cancelled,TEXT("The inquiry was cancelled at a settled root boundary."));
        FOGTurnBattle Branch=Model.Detached;
        FOGCombatCandidateOutcome Outcome; Outcome.ScenarioId=Scenario.Id; Outcome.SampleId=Scenario.SampleId;
        Outcome.BranchId=Stable(TEXT("noworld:conditional-combat:")+Battle.State.BattleId.ToString()+TEXT(":")+
            Scenario.SampleId.ToString()+TEXT(":")+Scenario.Id.ToString());
        if (!Outcome.BranchId.IsValid() || Outcome.BranchId==Battle.State.BattleId)
        { Error=TEXT("Conditional sample identity conflicts with the live encounter."); return false; }
        Branch.State.BattleId=Outcome.BranchId;
        const int32 FirstLog=Branch.Log.GetEvents().Num();
        const bool Adaptive=!Scenario.Plan.IsEmpty();
        const int32 Steps=Adaptive?Scenario.Plan.Num():Scenario.Actions.Num();
        for (int32 Index=0;Index<Steps;++Index)
        {
            if (Cancelled(Cancellation)) return Unavailable(EOGCombatCandidateAvailability::Cancelled,TEXT("The inquiry was cancelled at a settled root boundary."));
            // Reserve structural expansion before invoking the existing executor.
            // Source-authored trigger bounds cover every reaction; composed
            // applications conservatively allow every existing source status.
            int64 EffectBound=0;
            for (const auto& Unit:Branch.State.Units)
                if (!Add(EffectBound,Unit.NativeEffects.Num(),G.MaximumExpansionUnits))
                    return Unavailable(EOGCombatCandidateAvailability::GrantExhausted,TEXT("Conditional effect expansion exceeds the inquiry grant."));
            int64 RootExecutions=1;
            if (!Add(RootExecutions,Model.ReactionsPerRoot,G.MaximumExpansionUnits))
                return Unavailable(EOGCombatCandidateAvailability::GrantExhausted,TEXT("Conditional reaction expansion exceeds the inquiry grant."));
            for (int64 Execution=0;Execution<RootExecutions;++Execution)
            {
                if (Cancelled(Cancellation)) return Unavailable(EOGCombatCandidateAvailability::Cancelled,TEXT("The inquiry was cancelled during structural admission."));
                int64 NewEffects=0;
                if (!Multiply(Model.MaximumDirectApplications,Branch.State.Units.Num(),G.MaximumExpansionUnits,NewEffects) ||
                    !Add(EffectBound,NewEffects,G.MaximumExpansionUnits))
                    return Unavailable(EOGCombatCandidateAvailability::GrantExhausted,TEXT("Conditional effect composition exceeds the inquiry grant."));
                // Later composed operations can consume statuses introduced
                // by earlier operations, so bound them successively rather
                // than multiplying one stale pre-action status count.
                for (int64 Operation=0;Operation<Model.MaximumComposedApplications;++Operation)
                    if (!Multiply(EffectBound,Branch.State.Units.Num(),G.MaximumExpansionUnits,NewEffects) ||
                        !Add(EffectBound,NewEffects,G.MaximumExpansionUnits))
                        return Unavailable(EOGCombatCandidateAvailability::GrantExhausted,TEXT("Conditional effect composition exceeds the inquiry grant."));
            }
            int64 Primitive=1,Rules=1,Queue=1,Charge=0;
            if (!Add(Primitive,Model.MaximumPacketExecutions,G.MaximumExpansionUnits) ||
                !Add(Primitive,Model.MaximumEffectOperations,G.MaximumExpansionUnits) ||
                !Add(Primitive,Model.MaximumConditionNodes,G.MaximumExpansionUnits) ||
                !Add(Primitive,EffectBound,G.MaximumExpansionUnits) ||
                !Multiply(Primitive,Branch.State.Units.Num(),G.MaximumExpansionUnits,Primitive) ||
                !Multiply(EffectBound,1+Model.MaximumRuleNodes,G.MaximumExpansionUnits,Rules) ||
                !Add(Rules,1+static_cast<int64>(Branch.State.Units.Num()),G.MaximumExpansionUnits) ||
                !Add(Queue,Model.TriggerActions,G.MaximumExpansionUnits) ||
                !Multiply(Primitive,Rules,G.MaximumExpansionUnits,Charge) ||
                !Multiply(Charge,Queue,G.MaximumExpansionUnits,Charge) ||
                !Multiply(Charge,RootExecutions,G.MaximumExpansionUnits,Charge) ||
                // Every supplied alternative may need its own read-only
                // preflight. Reserve conservative full execution work for
                // each, even though only the first legal one can settle.
                !Multiply(Charge,Adaptive?Scenario.Plan[Index].Alternatives.Num():1,G.MaximumExpansionUnits,Charge) ||
                !Add(Out.ReservedExpansionUnits,Charge,G.MaximumExpansionUnits))
                return Unavailable(EOGCombatCandidateAvailability::GrantExhausted,TEXT("Conditional packet, rule or trigger expansion exceeds the inquiry grant."));

            const int32 Alternatives=Adaptive?Scenario.Plan[Index].Alternatives.Num():1;
            FOGResolvedCombatAction Expanded; FString Why;
            bool Legal=false;
            for (int32 Alternative=0;Alternative<Alternatives;++Alternative)
            {
                if (Cancelled(Cancellation)) return Unavailable(EOGCombatCandidateAvailability::Cancelled,TEXT("The inquiry was cancelled during adaptive preflight."));
                const auto& Intent=Adaptive?Scenario.Plan[Index].Alternatives[Alternative]:Scenario.Actions[Index];
                const auto* Source=Branch.FindUnit(Intent.SourceUnitId);
                const auto* Ability=Source?Branch.FindNativeAbility(*Source,Intent.SkillId):nullptr;
                Why.Reset();
                if (!Source || !Ability || (!Source->SkillSet.ActiveSkills.Contains(Intent.SkillId) && !Source->SkillSet.IsUltimate(Intent.SkillId)))
                    Why=TEXT("The scenario selected a skill absent from the source's admitted ordinary commands.");
                else
                {
                    FOGNativeBattleCommand Command; Command.SkillId=Intent.SkillId;
                    Command.bSelfTarget=Ability->Targets==EOGNativeAbilityTargets::Self;
                    FOGResolvedCombatAction Action; Command.BuildAction(*Source,Intent.TargetUnitIds,Action);
                    Action.ActionId=Stable(TEXT("noworld:conditional-action:")+Outcome.BranchId.ToString()+TEXT(":")+LexToString(Index)+
                        (Adaptive?TEXT(":alternative:")+LexToString(Alternative):FString()));
                    bool AuthorityFailed=false;
                    Legal=Branch.ValidateResolvedAction(Action,Expanded,Why,&AuthorityFailed);
                    if (AuthorityFailed)
                        return Unavailable(EOGCombatCandidateAvailability::UnsupportedModel,TEXT("A candidate preflight lost admitted mechanical authority; no alternative is inferred."));
                }
                if (Adaptive)
                {
                    auto& Selection=Outcome.ConsideredAlternatives.AddDefaulted_GetRef();
                    Selection.StepIndex=Index; Selection.AlternativeIndex=Alternative; Selection.Intent=Intent;
                    Selection.bLegal=Legal; Selection.RejectionReason=Why;
                }
                if (Legal) break;
            }
            if (!Legal)
            {
                Outcome.StopReason=Adaptive?TEXT("No explicit alternative is legal in this conditional state."):MoveTemp(Why);
                break;
            }
            // A legal action is not a successful action until the real
            // atomic resolver commits it in this detached branch. Do not
            // replace a failed execution with a different assumed intent.
            if (!Branch.ApplyResolvedAction(Expanded,Why,true))
            { Outcome.StopReason=MoveTemp(Why); break; }
            ++Outcome.ResolvedActions; Outcome.ResolvedIntents.Add(MoveTemp(Expanded));
            Outcome.ConditionalReactions.Append(Branch.GetLastNativeReactions());
            const int64 NewLog=static_cast<int64>(Branch.Log.GetEvents().Num())-FirstLog;
            if (NewLog<0 || NewLog>G.MaximumLogEvents-TotalEvents || Outcome.ConditionalReactions.Num()>G.MaximumLogEvents)
                return Unavailable(EOGCombatCandidateAvailability::GrantExhausted,TEXT("Conditional evidence exceeds its event output grant."));
        }
        if (!Add(TotalEvents,Branch.Log.GetEvents().Num()-FirstLog,G.MaximumLogEvents))
            return Unavailable(EOGCombatCandidateAvailability::GrantExhausted,TEXT("Conditional evidence exceeds its event output grant."));
        Outcome.bEntireSequenceResolved=Outcome.ResolvedActions==Steps;
        Outcome.ConditionalState=Branch.State;
        for (int32 Index=FirstLog;Index<Branch.Log.GetEvents().Num();++Index)
            Outcome.ConditionalEvents.Add(Branch.Log.GetEvents()[Index]);
        Out.Outcomes.Add(MoveTemp(Outcome));
        if (!EncodeEvidence(Out,Out.EvidenceJson,Error)) return false;
        if (Utf8Size(Out.EvidenceJson)>G.MaximumOutcomeBytes)
            return Unavailable(EOGCombatCandidateAvailability::GrantExhausted,TEXT("Conditional evidence exceeds its exact serialized byte grant."));
    }
    if (Cancelled(Cancellation)) return Unavailable(EOGCombatCandidateAvailability::Cancelled,TEXT("The inquiry was cancelled before delivery."));
    if (HaveStamp && (!Store.TryGetCanonicalReadStamp(After) || Before!=After))
        return Unavailable(EOGCombatCandidateAvailability::IncompleteKnowledge,TEXT("Canonical knowledge changed during the inquiry; the result requires a fresh observation."));
    Out.Availability=EOGCombatCandidateAvailability::Available;
    Out.Detail=TEXT("Conditional native execution under the recorded belief, explicit actor intents and independent sample identity; no live outcome is predicted.");
    return true;
}
