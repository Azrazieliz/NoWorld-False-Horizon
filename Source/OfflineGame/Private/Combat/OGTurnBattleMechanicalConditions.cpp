#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeReactionEvidence.h"
#include "Random/OGDeterministicRng.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool Compare(int32 Order,EOGNativeConditionComparison Op)
{
    switch (Op)
    {
    case EOGNativeConditionComparison::Equal: return Order==0;
    case EOGNativeConditionComparison::NotEqual: return Order!=0;
    case EOGNativeConditionComparison::Less: return Order<0;
    case EOGNativeConditionComparison::AtMost: return Order<=0;
    case EOGNativeConditionComparison::Greater: return Order>0;
    case EOGNativeConditionComparison::AtLeast: return Order>=0;
    }
    return false;
}
int64 Gcd(int64 A,int64 B)
{ while (B) { const int64 R=A%B; A=B; B=R; } return A; }
bool ConvertResourceExactly(int64 Input,int64 Numerator,int64 Denominator,int64& Out)
{
    const int64 RatioGcd=Gcd(Numerator,Denominator);
    Numerator/=RatioGcd; Denominator/=RatioGcd;
    if (Input%Denominator!=0) return false;
    const int64 Reduced=Input/Denominator;
    if (Reduced>MAX_int64/Numerator) return false;
    Out=Reduced*Numerator; return true;
}
}

bool FOGTurnBattle::EvaluateNativeMechanicalCondition(const FOGNativeMechanicalCondition& Condition,
    const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,bool& Pass,FString& Error,
    const FOGEntityId* RequiredOtherAlly) const
{
    Pass=false;
    if (!Condition.Validate(Error)) return false;
    if (Condition.Nodes.IsEmpty()) { Pass=true; return true; }
    // Structural admission still validates the entire authored expression.
    // Evaluate only the dependencies actually reached from the root. A
    // guarded absent resource or native witness is not needed when its
    // enclosing conjunction/disjunction has already been resolved.
    TArray<int8> Values; Values.Init(-1,Condition.Nodes.Num());
    struct FConditionFrame { int32 Node; int32 NextChild=0; };
    TArray<FConditionFrame> Work; Work.Add({Condition.Nodes.Num()-1});
    while (!Work.IsEmpty())
    {
        auto& Frame=Work.Last();
        const int32 At=Frame.Node;
        if (Values[At]>=0) { Work.Pop(EAllowShrinking::No); continue; }
        const auto& Node=Condition.Nodes[At];
        if (Node.Kind==EOGNativeConditionKind::All || Node.Kind==EOGNativeConditionKind::Any ||
            Node.Kind==EOGNativeConditionKind::Not)
        {
            if (Frame.NextChild==Node.Children.Num())
            {
                Values[At]=Node.Kind==EOGNativeConditionKind::All?1:0;
                Work.Pop(EAllowShrinking::No); continue;
            }
            const int32 Child=Node.Children[Frame.NextChild];
            if (Values[Child]<0) { Work.Add({Child}); continue; }
            const bool ChildPass=Values[Child]!=0;
            if (Node.Kind==EOGNativeConditionKind::Not ||
                (Node.Kind==EOGNativeConditionKind::All && !ChildPass) ||
                (Node.Kind==EOGNativeConditionKind::Any && ChildPass))
            {
                Values[At]=Node.Kind==EOGNativeConditionKind::Not?!ChildPass:ChildPass;
                Work.Pop(EAllowShrinking::No); continue;
            }
            ++Frame.NextChild; continue;
        }
        const auto& Holder=Node.Subject==EOGNativeConditionSubject::Source?Source:Target;
        bool Value=false; int32 Order=0;
        switch (Node.Kind)
        {
        case EOGNativeConditionKind::All:
        case EOGNativeConditionKind::Any:
        case EOGNativeConditionKind::Not:
            Error=TEXT("A composite mechanical predicate reached leaf execution."); return false;
        case EOGNativeConditionKind::Alive: Value=Holder.IsAlive(); break;
        case EOGNativeConditionKind::Active: Value=Holder.IsLivingFieldTarget(); break;
        case EOGNativeConditionKind::SameUnit: Value=Source.UnitEntityId==Target.UnitEntityId; break;
        case EOGNativeConditionKind::SameTeam: Value=Source.TeamIndex==Target.TeamIndex; break;
        case EOGNativeConditionKind::NominalHp:
            Value=Compare(FOGLargeNumber::Compare(Holder.CurrentHp,Node.Amount),Node.Comparison); break;
        case EOGNativeConditionKind::NominalHpRatio:
            if (Holder.Stats.MaxHp.GetSign()<=0 || !FOGLargeNumber::TryCompareIntegerScaled(
                Holder.CurrentHp,10000,Holder.Stats.MaxHp,Node.IntegerAmount,Order))
            { Error=TEXT("The actual nominal vitality ratio cannot be resolved exactly."); return false; }
            Value=Compare(Order,Node.Comparison); break;
        case EOGNativeConditionKind::Resource:
        {
            const auto* Meter=Holder.BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Node.ContentId;});
            if (!Meter || !ValidateNativeResource(Holder,*Meter,Error))
            { Error=TEXT("Mechanical condition references a resource not admitted for its actual participant."); return false; }
            Value=Compare(Meter->Value<Node.IntegerAmount?-1:Meter->Value>Node.IntegerAmount?1:0,Node.Comparison); break;
        }
        case EOGNativeConditionKind::ExactEffectStacks:
        {
            if (!NativeEffectDefinitions.Contains(Node.ContentId) && !DomainConditionEffectIds.Contains(Node.ContentId))
            { Error=TEXT("Mechanical condition lost the exact installed effect authority."); return false; }
            int64 Stacks=0;
            for (const auto& Effect:Holder.NativeEffects) if (Effect.EffectId==Node.ContentId)
            {
                if (Effect.Stacks<1 || Effect.Stacks>MAX_int64-Stacks)
                { Error=TEXT("Mechanical condition cannot resolve the actual stack quantity."); return false; }
                Stacks+=Effect.Stacks;
            }
            Value=Compare(Stacks<Node.IntegerAmount?-1:Stacks>Node.IntegerAmount?1:0,Node.Comparison); break;
        }
        case EOGNativeConditionKind::Capability:
            if (!QueryNativeCapabilities(Holder,{Node.Capability},Value,Error)) return false; break;
        case EOGNativeConditionKind::CompletedSkill:
        {
            const auto* History=NativeCompletedSkills.Find(Holder.UnitEntityId);
            Value=History && History->Contains(Node.ContentId); break;
        }
        case EOGNativeConditionKind::PriorCombatConsequence:
        {
            const auto& C=Node.Consequence;
            EOGCombatLogEventType EventType=EOGCombatLogEventType::DamageApplied;
            EOGNativeReactionMagnitude Quantity=EOGNativeReactionMagnitude::Unspecified;
            switch (C.Kind)
            {
            case EOGNativeConsequenceKind::Damage: EventType=EOGCombatLogEventType::DamageApplied; break;
            case EOGNativeConsequenceKind::Healing: EventType=EOGCombatLogEventType::HealingApplied; break;
            case EOGNativeConsequenceKind::HpLost:
                Quantity=EOGNativeReactionMagnitude::ActualHpLoss; break;
            case EOGNativeConsequenceKind::HpRestored:
                EventType=EOGCombatLogEventType::HealingApplied; Quantity=EOGNativeReactionMagnitude::ActualHpRestored; break;
            case EOGNativeConsequenceKind::BarrierAbsorbed:
                Quantity=EOGNativeReactionMagnitude::BarrierAbsorbed; break;
            case EOGNativeConsequenceKind::BarrierGranted:
                EventType=EOGCombatLogEventType::HealingApplied; Quantity=EOGNativeReactionMagnitude::OverhealBarrierGranted; break;
            case EOGNativeConsequenceKind::Defeat: EventType=EOGCombatLogEventType::UnitDefeated; break;
            case EOGNativeConsequenceKind::EffectApplication: EventType=EOGCombatLogEventType::EffectApplied; break;
            case EOGNativeConsequenceKind::CanonicalOperation: EventType=EOGCombatLogEventType::CanonicalOperationApplied; break;
            default: Error=TEXT("Unsupported actual consequence."); return false;
            }
            const auto& Events=Log.GetEvents();
            const int64 Next=Log.GetNextSequence();
            int64 First=C.LookbackEvents>0 && C.LookbackEvents<Next?Next-C.LookbackEvents:0;
            // Cancelled World actions, command activations and reactions may
            // also emit ActionResolved. Only completed ordinary skills own
            // this boundary. It survives checkpointing and changes of form.
            if (C.bAfterSourceLastResolution)
                if (const auto* History=NativeCompletedSkills.Find(Source.UnitEntityId))
                    for (const auto& Completed:*History)
                    {
                        if (Completed.Value<0 || Completed.Value>=Next)
                        { Error=TEXT("The retained skill completion lies outside the combat timeline."); return false; }
                        First=FMath::Max(First,Completed.Value+1);
                    }
            int64 Count=0;
            bool Unknown=false;
            const auto MatchesOrigin=[&](const FOGEntityId& Participant)
            {
                if (RequiredOtherAlly && C.Source==EOGNativeConsequenceSource::OtherAlly &&
                    Participant!=*RequiredOtherAlly) return false;
                const auto* Origin=FindUnit(Participant);
                if (!Origin) { Unknown=true; return false; }
                const bool Self=Origin->UnitEntityId==Source.UnitEntityId;
                const bool Ally=Origin->TeamIndex==Source.TeamIndex;
                return C.Source==EOGNativeConsequenceSource::AnyParticipant ||
                    (C.Source==EOGNativeConsequenceSource::Self && Self) ||
                    (C.Source==EOGNativeConsequenceSource::OtherAlly && Ally && !Self) ||
                    (C.Source==EOGNativeConsequenceSource::Opponent && !Ally);
            };
            int64 Expected=Next;
            for (int32 Index=Events.Num()-1;Index>=0;--Index)
            {
                const auto& Event=Events[Index];
                if (Event.Sequence<First) break;
                if (Event.Sequence!=Expected-1) Unknown=true;
                Expected=Event.Sequence;
                if (Event.Type!=EventType || Event.SkillId!=Node.ContentId ||
                    Event.TargetUnitId!=Holder.UnitEntityId || (C.bRequireCanonicalReceipt && !Event.CanonicalReceiptId.IsValid())) continue;
                if (!MatchesOrigin(Event.SourceUnitId)) continue;
                if (Quantity!=EOGNativeReactionMagnitude::Unspecified)
                {
                    FOGLargeNumber Settled;
                    FString Unavailable;
                    const FName Trigger=EventType==EOGCombatLogEventType::DamageApplied?
                        FName(TEXT("OnDamageDealt")):FName(TEXT("OnHealingApplied"));
                    if (!OGNativeReactionEvidence::Read(Event,Trigger,Quantity,Settled,Unavailable))
                    { Unknown=true; continue; }
                    if (Settled.GetSign()<=0) continue;
                }
                ++Count;
            }
            if (Expected>First)
            {
                const int64 Tail=Events.IsEmpty()?Next:Events[0].Sequence;
                const int64 Coverage=C.Kind==EOGNativeConsequenceKind::CanonicalOperation?Log.OperationCoverageStart:
                    Quantity==EOGNativeReactionMagnitude::Unspecified?Log.OutcomeCoverageStart:Log.ExactOutcomeCoverageStart;
                Unknown|=Expected>Tail || First<Coverage;
                for (const auto& Row:Log.GetEarlierOutcomes())
                {
                    if (Row.Last<First || Row.Kind!=C.Kind || Row.Skill!=Node.ContentId ||
                        Row.Target!=Holder.UnitEntityId || !MatchesOrigin(Row.Source)) continue;
                    if (C.bRequireCanonicalReceipt && !Row.LastOperationReceipt.IsValid())
                    { Unknown=true; continue; }
                    // A newly learned policy may start in an older interval
                    // which had no authored rolling window when it was folded.
                    // Only the known endpoint is then a guaranteed occurrence.
                    int64 Increment=Row.Count;
                    if (First>Row.First) { Increment=1; Unknown|=Row.Count>2; }
                    if (Increment<=0 || Increment>MAX_int64-Count)
                    { Error=TEXT("The retained consequence count is inconsistent."); return false; }
                    Count+=Increment;
                }
            }
            const int32 CountOrder=Count<Node.IntegerAmount?-1:Count>Node.IntegerAmount?1:0;
            Value=Compare(CountOrder,Node.Comparison);
            if (Unknown)
            {
                // A retained positive lower bound can prove a monotonic
                // predicate. Missing history cannot prove absence or an exact count.
                const bool AtLeastProven=(Node.Comparison==EOGNativeConditionComparison::AtLeast && CountOrder>=0) ||
                    (Node.Comparison==EOGNativeConditionComparison::Greater && CountOrder>0);
                const bool UpperDisproven=(Node.Comparison==EOGNativeConditionComparison::Less && CountOrder>=0) ||
                    (Node.Comparison==EOGNativeConditionComparison::AtMost && CountOrder>0) ||
                    (Node.Comparison==EOGNativeConditionComparison::Equal && CountOrder>0);
                const bool DifferentProven=Node.Comparison==EOGNativeConditionComparison::NotEqual && CountOrder>0;
                if (!AtLeastProven && !UpperDisproven && !DifferentProven)
                { Error=TEXT("The required prior consequence scope is not completely retained."); return false; }
            }
            break;
        }
        case EOGNativeConditionKind::TurnMode: Value=State.ExecutionMode==EOGCombatExecutionMode::Turn; break;
        case EOGNativeConditionKind::WorldMode: Value=State.ExecutionMode==EOGCombatExecutionMode::World; break;
        case EOGNativeConditionKind::CanonicalRequirement:
            if (!CanonicalConditions)
            { Error=TEXT("This mechanical condition requires the owning World's canonical read authority."); return false; }
            if (!CanonicalConditions(Source,Target,Node.Subject,Node.CanonicalPredicateJson,Value,Error)) return false;
            break;
        case EOGNativeConditionKind::SpatialDistance:
        case EOGNativeConditionKind::SpatialLineOfSight:
            if (!SpatialConditions)
            { Error=TEXT("This mechanical condition requires the participants' actual native spatial witnesses."); return false; }
            if (!SpatialConditions(State,Source,Target,Node,Value,Error)) return false;
            break;
        case EOGNativeConditionKind::FieldMembership:
        {
            const auto* Definition=NativeFieldDefinitions.Find(Node.ContentId);
            if (!Definition)
            { Error=TEXT("Field membership lost its exact admitted field definition."); return false; }
            if (Node.FieldMembership==EOGNativeFieldMembership::EffectiveRecipients && bRefreshingNativeFields)
            { Error=TEXT("Effective field membership cannot qualify the projection that is currently computing it."); return false; }
            TArray<FOGEntityId> Fields; NativeFields.GetKeys(Fields);
            Fields.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
            for (const auto& Id:Fields)
            {
                const auto& Field=NativeFields.FindChecked(Id);
                if (Field.DefinitionId!=Node.ContentId ||
                    (Node.FieldOwner==EOGNativeFieldOwnerScope::Source && Field.OwnerUnitId!=Source.UnitEntityId) ||
                    (Node.FieldOwner==EOGNativeFieldOwnerScope::Target && Field.OwnerUnitId!=Target.UnitEntityId)) continue;
                if (Node.FieldMembership==EOGNativeFieldMembership::EffectiveRecipients)
                    Value=Field.EffectiveMembers.Contains(Holder.UnitEntityId);
                else
                {
                    auto Witness=Field;
                    if (!NativeFieldWitnesses || !NativeFieldWitnesses(State,*Definition,Witness,Error))
                    { if (Error.IsEmpty()) Error=TEXT("Geometric membership requires the field's actual native volume witness."); return false; }
                    Value=Witness.Members.Contains(Holder.UnitEntityId);
                }
                if (Value) break;
            }
            break;
        }
        }
        Values[At]=Value?1:0;
        Work.Pop(EAllowShrinking::No);
    }
    Pass=Values.Last()!=0; return true;
}

bool FOGTurnBattle::ExecuteNativeResourceOperation(const FOGResolvedCombatAction& Action,
    const FOGNativeAbilityEffectOperation& Op,int32 Index,const FOGEntityId& TargetId,FString& Error)
{
    auto* Holder=FindMutableUnit(TargetId);
    auto* Source=FindMutableUnit(Action.SourceUnitId);
    if (!Holder || !Source || Holder->Presence==EOGCombatPresence::Removed)
    { Error=TEXT("Resource transformation lost its actual participant."); return false; }
    auto* Meter=Holder->BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Op.Id;});
    if (!Meter || !ValidateNativeResource(*Holder,*Meter,Error)) return false;
    const int64 Before=Meter->Value;
    int64 After=Before,DestinationBefore=0,DestinationAfter=0;
    FOGCombatResourceValue* Destination=nullptr;
    FOGCombatUnitState* Recipient=nullptr;
    if (Op.Operation==EOGNativeEffectOperation::ResourceChange)
    {
        if (Op.ResourceAmount<0)
        {
            if (Before< -Op.ResourceAmount)
            { Error=TEXT("Authored resource consumption is unaffordable."); return false; }
            After=Before+Op.ResourceAmount;
        }
        else
        {
            const int64 Room=Meter->Maximum-Before;
            if (Op.ResourceAmount>Room && !Op.bDiscardResourceOverflow)
            { Error=TEXT("Exact resource generation exceeds the authored meter capacity."); return false; }
            After=Before+FMath::Min(Op.ResourceAmount,Room);
        }
    }
    else
    {
        int64 Produced=0;
        if (Before<Op.ResourceAmount || !ConvertResourceExactly(Op.ResourceAmount,Op.ConversionNumerator,Op.ConversionDenominator,Produced))
        { Error=TEXT("Resource conversion is unaffordable or its authored exact integer ratio is not representable."); return false; }
        Recipient=Op.bResourceDestinationIsSource?Source:Holder;
        Destination=Recipient->BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Op.DestinationResourceId;});
        if (!Destination || !ValidateNativeResource(*Recipient,*Destination,Error)) return false;
        if (Destination==Meter)
        { Error=TEXT("Resource conversion must name a distinct source and destination meter."); return false; }
        DestinationBefore=Destination->Value;
        const int64 Room=Destination->Maximum-DestinationBefore;
        if (Produced>Room && !Op.bDiscardResourceOverflow)
        { Error=TEXT("Resource conversion cannot discard unauthorised excess output."); return false; }
        After=Before-Op.ResourceAmount; DestinationAfter=DestinationBefore+FMath::Min(Produced,Room);
    }
    if (!Log.CanAppend()) { Error=TEXT("Combat sequence exhausted before resource transformation."); return false; }
    const int64 Sequence=Log.GetNextSequence();
    auto Payload=MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("action_id"),Action.ActionId.ToString());
    Payload->SetNumberField(TEXT("operation_index"),Index);
    Payload->SetStringField(TEXT("resource"),Op.Id.ToString());
    Payload->SetStringField(TEXT("before_exact"),LexToString(Before));
    Payload->SetStringField(TEXT("after_exact"),LexToString(After));
    if (Destination)
    {
        Payload->SetStringField(TEXT("destination_unit"),Recipient->UnitEntityId.ToString());
        Payload->SetStringField(TEXT("destination_resource"),Op.DestinationResourceId.ToString());
        Payload->SetStringField(TEXT("destination_before_exact"),LexToString(DestinationBefore));
        Payload->SetStringField(TEXT("destination_after_exact"),LexToString(DestinationAfter));
    }
    FOGCombatLogEvent Event; Event.Type=EOGCombatLogEventType::ResourceChanged;
    Event.SourceUnitId=Action.SourceUnitId; Event.TargetUnitId=TargetId; Event.SkillId=Action.SkillId;
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Resource transformation receipt could not be serialized."); return false; }
    Meter->Value=After; if (Destination) Destination->Value=DestinationAfter;
    Log.Append(MoveTemp(Event));
    if (Before!=After) QueueTriggerEvent(TEXT("OnResourceChanged"),Action.SourceUnitId,TargetId,Action.SkillId,Sequence);
    if (Destination && DestinationBefore!=DestinationAfter && Recipient->UnitEntityId!=TargetId)
        QueueTriggerEvent(TEXT("OnResourceChanged"),Action.SourceUnitId,Recipient->UnitEntityId,Action.SkillId,Sequence);
    return true;
}

bool FOGTurnBattle::ExecuteNativeEffectProgram(const FOGResolvedCombatAction& Action,
    const TArray<FOGNativeCompositionNode>& Program,bool BeforePackets,uint8 Scope,
    FOGDeterministicRng& Rng,FString& Error)
{
    const auto* Source=FindUnit(Action.SourceUnitId);
    const auto* Definition=Source?FindNativeAbility(*Source,Action.SkillId):nullptr;
    if (!Definition || Program.IsEmpty()) return true;
    TArray<FOGEntityId> Recipients=Action.TargetUnitIds;
    Recipients.AddUnique(Action.SourceUnitId);
    using FGateSnapshot=TMap<int32,bool>;
    const auto FindRelevant=[&](const FOGEntityId& Recipient,TArray<bool>& Relevant)
    {
        Relevant.Reset(); Relevant.Reserve(Program.Num());
        for (const auto& Node:Program)
        {
            bool Applies=false;
            if (Node.Kind==EOGNativeCompositionKind::Operation)
            {
                const auto& Op=Definition->Effects[Node.OperationIndex];
                Applies=Op.bBeforePackets==BeforePackets && (Scope!=1 || Op.bToSource) && (Scope!=2 || !Op.bToSource) &&
                    (Op.bToSource?Recipient==Action.SourceUnitId:Action.TargetUnitIds.Contains(Recipient));
            }
            else for (const int32 Child:Node.Children) Applies=Applies || Relevant[Child];
            Relevant.Add(Applies);
        }
    };
    const auto ReadGate=[&](const FOGEntityId& Recipient,int32 At,bool bIncludeOperation,bool& Eligible)
    {
        const auto* CurrentSource=FindUnit(Action.SourceUnitId);
        const auto* Target=FindUnit(Recipient);
        if (!CurrentSource || !Target) { Error=TEXT("Composed mechanical state lost a participant."); return false; }
        const auto& Candidate=Program[At];
        if (!EvaluateNativeMechanicalCondition(Candidate.Condition,*CurrentSource,*Target,Eligible,Error)) return false;
        if (Eligible && bIncludeOperation && Candidate.Kind==EOGNativeCompositionKind::Operation)
            return EvaluateNativeMechanicalCondition(Definition->Effects[Candidate.OperationIndex].Condition,
                *CurrentSource,*Target,Eligible,Error);
        return true;
    };
    const auto SnapshotChildren=[&](const FOGEntityId& Recipient,int32 Root,const TArray<bool>& Relevant,FGateSnapshot& Snapshot)
    {
        // Only reachable descendants and the selected alternative need their
        // actual entry-state witnesses. All writes still use the real executor.
        struct FSnapshotFrame { int32 Node; int32 NextChild=0; };
        TArray<FSnapshotFrame> Pending; Pending.Add({Root});
        while (!Pending.IsEmpty())
        {
            auto& Frame=Pending.Last();
            const auto& Parent=Program[Frame.Node];
            if (Frame.NextChild>=Parent.Children.Num())
            { Pending.Pop(EAllowShrinking::No); continue; }
            const int32 At=Parent.Children[Frame.NextChild++];
            if (!Relevant[At]) continue;
            bool Eligible=false;
            if (!ReadGate(Recipient,At,true,Eligible)) return false;
            Snapshot.Add(At,Eligible);
            if (!Eligible) continue;
            if (Parent.Kind==EOGNativeCompositionKind::FirstEligible)
                Frame.NextChild=Parent.Children.Num();
            if (Program[At].Kind!=EOGNativeCompositionKind::Operation) Pending.Add({At});
        }
        return true;
    };
    const int32 Root=Program.Num()-1;
    const bool bAcrossRecipients=Program[Root].Kind==EOGNativeCompositionKind::ConcurrentRecipients;
    TMap<FOGEntityId,TSharedPtr<FGateSnapshot>> EntryGates;
    if (bAcrossRecipients)
    {
        // The entire admitted recipient set shares a phase-entry state. This
        // intentionally does not predict unobserved future World contacts.
        for (const auto& Recipient:Recipients)
        {
            TArray<bool> Relevant; FindRelevant(Recipient,Relevant);
            auto Snapshot=MakeShared<FGateSnapshot>();
            bool Eligible=false;
            if (Relevant[Root] && !ReadGate(Recipient,Root,false,Eligible)) return false;
            Snapshot->Add(Root,Eligible);
            if (Eligible && !SnapshotChildren(Recipient,Root,Relevant,*Snapshot)) return false;
            EntryGates.Add(Recipient,MoveTemp(Snapshot));
        }
    }
    for (const auto& Recipient:Recipients)
    {
        if (!FindUnit(Recipient)) { Error=TEXT("Composed effect recipient disappeared."); return false; }
        TArray<bool> Relevant; FindRelevant(Recipient,Relevant);
        struct FWork { int32 Node; bool bGateFixed=false; bool bGate=true; TSharedPtr<FGateSnapshot> Snapshot; };
        TArray<FWork> Work; Work.Add({Root,false,true,bAcrossRecipients?EntryGates.FindChecked(Recipient):TSharedPtr<FGateSnapshot>()});
        while (!Work.IsEmpty())
        {
            FWork Current=Work.Pop(EAllowShrinking::No);
            if (!Relevant[Current.Node]) continue;
            const auto& Node=Program[Current.Node];
            if (!FindUnit(Action.SourceUnitId) || !FindUnit(Recipient))
            { Error=TEXT("Composed mechanical state lost a participant."); return false; }
            bool Gate=Current.bGate;
            if (Current.Snapshot) Gate=Current.Snapshot->FindRef(Current.Node);
            else if (!Current.bGateFixed && !ReadGate(Recipient,Current.Node,false,Gate)) return false;
            if (!Gate) continue;
            if (Node.Kind==EOGNativeCompositionKind::Operation)
            {
                const auto& Op=Definition->Effects[Node.OperationIndex];
                if (!ExecuteNativeEffectOperation(Action,Op,Node.OperationIndex,Recipient,Rng,Error,Current.Snapshot.IsValid())) return false;
                continue;
            }
            if (Node.Kind==EOGNativeCompositionKind::Concurrent && !Current.Snapshot)
            {
                Current.Snapshot=MakeShared<FGateSnapshot>();
                if (!SnapshotChildren(Recipient,Current.Node,Relevant,*Current.Snapshot)) return false;
            }
            TArray<int32> Chosen;
            for (const int32 Child:Node.Children)
            {
                if (!Relevant[Child]) continue;
                if (Node.Kind==EOGNativeCompositionKind::FirstEligible)
                {
                    bool Eligible=false;
                    if (Current.Snapshot) Eligible=Current.Snapshot->FindRef(Child);
                    else if (!ReadGate(Recipient,Child,true,Eligible)) return false;
                    if (!Eligible) continue;
                    Chosen.Add(Child); break;
                }
                Chosen.Add(Child);
            }
            for (int32 I=Chosen.Num()-1;I>=0;--I)
                Work.Add({Chosen[I],Node.Kind==EOGNativeCompositionKind::FirstEligible,true,Current.Snapshot});
        }
    }
    return true;
}
