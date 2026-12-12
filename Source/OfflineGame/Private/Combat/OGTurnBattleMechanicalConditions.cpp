#include "Combat/OGTurnBattle.h"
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
    const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,bool& Pass,FString& Error) const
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
    for (const auto& Recipient:Recipients)
    {
        auto* Target=FindUnit(Recipient);
        if (!Target) { Error=TEXT("Composed effect recipient disappeared."); return false; }
        TArray<bool> Relevant; Relevant.Reserve(Program.Num());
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
        // Leaf eligibility includes its own operation predicate, not just
        // the program node's guard. Keep ordinary sequence predicates live.
        const auto ReadGate=[&](int32 At,bool bIncludeOperation,bool& Eligible)
        {
            const auto& Candidate=Program[At];
            if (!EvaluateNativeMechanicalCondition(Candidate.Condition,*Source,*Target,Eligible,Error)) return false;
            if (Eligible && bIncludeOperation && Candidate.Kind==EOGNativeCompositionKind::Operation)
                return EvaluateNativeMechanicalCondition(Definition->Effects[Candidate.OperationIndex].Condition,
                    *Source,*Target,Eligible,Error);
            return true;
        };
        struct FWork { int32 Node; bool bGateFixed=false; bool bGate=true; TSharedPtr<TMap<int32,bool>> Snapshot; };
        TArray<FWork> Work; Work.Add({Program.Num()-1});
        while (!Work.IsEmpty())
        {
            FWork Current=Work.Pop(EAllowShrinking::No);
            if (!Relevant[Current.Node]) continue;
            const auto& Node=Program[Current.Node];
            Source=FindUnit(Action.SourceUnitId); Target=FindUnit(Recipient);
            if (!Source || !Target) { Error=TEXT("Composed mechanical state lost a participant."); return false; }
            bool Gate=Current.bGate;
            if (Current.Snapshot) Gate=Current.Snapshot->FindRef(Current.Node);
            else if (!Current.bGateFixed && !EvaluateNativeMechanicalCondition(Node.Condition,*Source,*Target,Gate,Error)) return false;
            if (!Gate) continue;
            if (Node.Kind==EOGNativeCompositionKind::Operation)
            {
                const auto& Op=Definition->Effects[Node.OperationIndex];
                if (!ExecuteNativeEffectOperation(Action,Op,Node.OperationIndex,Recipient,Rng,Error,Current.Snapshot.IsValid())) return false;
                continue;
            }
            if (Node.Kind==EOGNativeCompositionKind::Concurrent && !Current.Snapshot)
            {
                Current.Snapshot=MakeShared<TMap<int32,bool>>();
                // Snapshot reachable concurrent work in authored order. A
                // rejected parent, or a later alternative after selection,
                // cannot demand an unrelated external witness.
                struct FSnapshotFrame { int32 Node; int32 NextChild=0; };
                TArray<FSnapshotFrame> Pending; Pending.Add({Current.Node});
                while (!Pending.IsEmpty())
                {
                    auto& Frame=Pending.Last();
                    const auto& Parent=Program[Frame.Node];
                    if (Frame.NextChild>=Parent.Children.Num())
                    { Pending.Pop(EAllowShrinking::No); continue; }
                    const int32 At=Parent.Children[Frame.NextChild++];
                    if (!Relevant[At]) continue;
                    bool Eligible=false;
                    if (!ReadGate(At,true,Eligible)) return false;
                    Current.Snapshot->Add(At,Eligible);
                    if (!Eligible) continue;
                    if (Parent.Kind==EOGNativeCompositionKind::FirstEligible)
                        Frame.NextChild=Parent.Children.Num();
                    if (Program[At].Kind!=EOGNativeCompositionKind::Operation) Pending.Add({At});
                }
            }
            TArray<int32> Chosen;
            for (const int32 Child:Node.Children)
            {
                if (!Relevant[Child]) continue;
                if (Node.Kind==EOGNativeCompositionKind::FirstEligible)
                {
                    bool Eligible=false;
                    if (Current.Snapshot) Eligible=Current.Snapshot->FindRef(Child);
                    else if (!ReadGate(Child,true,Eligible)) return false;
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
