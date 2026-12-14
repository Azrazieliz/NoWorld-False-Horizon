#include "World/OGDispatchAuthored.h"

#include "Dom/JsonObject.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGStrategicRuleExecution.h"

namespace
{
struct FDispatchRoleReader
{
    OGDispatchAuthored::FPartyShape& Shape;
    int32 Maximum;
    FString& Error;

    bool Binding(const FString& Name,const FOGContentId* Objective=nullptr)
    {
        constexpr TCHAR Prefix[]=TEXT("participant_");
        if (!Name.StartsWith(Prefix,ESearchCase::IgnoreCase)) return true;
        const FString Suffix=Name.Mid(UE_ARRAY_COUNT(Prefix)-1);
        int32 Index=INDEX_NONE;
        if (!LexTryParseString(Index,*Suffix) || Index<0 || Index>=Maximum || LexToString(Index)!=Suffix)
        {
            Error=TEXT("A Dispatch role must be a zero-based participant slot within the allowed party.");
            return false;
        }
        Shape.Minimum=FMath::Max(Shape.Minimum,Index+1);
        if (Objective)
        {
            Shape.QualificationSlots.AddUnique(Index);
            Shape.LinkedObjectives.Add(*Objective);
        }
        return true;
    }

    bool Rule(const FString& Json,const FOGContentId* Objective=nullptr)
    {
        if (Json.IsEmpty()) return true;
        TSharedPtr<FJsonObject> Root;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root) return false;
        TArray<TSharedPtr<FJsonObject>> Pending{Root};
        while (!Pending.IsEmpty())
        {
            const auto Node=Pending.Pop();
            if (!Node) return false;
            for (const TCHAR* Key:{TEXT("entity"),TEXT("subject"),TEXT("location"),TEXT("territory"),TEXT("instance"),TEXT("other")})
            {
                FString Name;
                if (Node->TryGetStringField(Key,Name) && !Binding(Name,Objective)) return false;
            }
            const TSharedPtr<FJsonObject>* Child=nullptr;
            if (Node->TryGetObjectField(TEXT("not"),Child) && Child) Pending.Add(*Child);
            for (const TCHAR* Key:{TEXT("all"),TEXT("any")})
            {
                const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
                if (Node->TryGetArrayField(Key,Items) && Items)
                    for (const auto& Item:*Items)
                    {
                        if (!Item || Item->Type!=EJson::Object) return false;
                        Pending.Add(Item->AsObject());
                    }
            }
        }
        return true;
    }

    bool Outcomes(const FString& Json)
    {
        // Match ResolveArray: only first-level strings and list entries
        // starting with '$' are substitutions. Never scan arbitrary JSON text.
        TArray<TSharedPtr<FJsonValue>> Rows;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Rows)) return false;
        const auto Check=[&](const TSharedPtr<FJsonValue>& Value)
        {
            FString Name;
            return !Value || !Value->TryGetString(Name) || !Name.StartsWith(TEXT("$")) || Binding(Name.Mid(1));
        };
        for (const auto& Row:Rows)
        {
            if (!Row || Row->Type!=EJson::Object) return false;
            for (const auto& Pair:Row->AsObject()->Values)
            {
                if (!Check(Pair.Value)) return false;
                if (Pair.Value && Pair.Value->Type==EJson::Array)
                    for (const auto& Value:Pair.Value->AsArray()) if (!Check(Value)) return false;
            }
        }
        return true;
    }
};

// Exact combination search once the positions that affect qualification are
// fixed. Count an actor once per requirement, including anyone occupying a
// fixed role. Suffix coverage prunes impossible branches without a power score
// or a hand-picked roster limit. The stack is independent of roster depth.
bool FillDispatchParty(const TArray<TArray<int32>>& Coverage,const TArray<int32>& Required,
    const TBitArray<>& Fixed,int32 FixedCount,int32 Limit,TArray<int32>& Chosen)
{
    const int32 Count=Coverage.Num();
    if (Limit<Required[0]) return false;
    TArray<TArray<int32>> Tail;
    Tail.SetNum(Count+1);
    Tail.Last().Init(0,Required.Num());
    TArray<int32> Counts;
    Counts.Init(0,Required.Num());
    const auto Add=[&](int32 Index,int32 Sign)
    {
        for (int32 Axis=0;Axis<Required.Num();++Axis) Counts[Axis]+=Sign*Coverage[Index][Axis];
    };
    for (int32 Index=Count-1;Index>=0;--Index)
    {
        Tail[Index]=Tail[Index+1];
        if (Fixed[Index]) Add(Index,1);
        else for (int32 Axis=0;Axis<Required.Num();++Axis) Tail[Index][Axis]+=Coverage[Index][Axis];
    }
    for (int32 Axis=0;Axis<Required.Num();++Axis)
        if (Counts[Axis]+Tail[0][Axis]<Required[Axis]) return false;

    Chosen.Reset();
    for (int32 Size=Required[0];Size<=Limit;++Size)
    {
        int32 Index=0;
        for (;;)
        {
            while (Index<Count && Fixed[Index]) ++Index;
            const int32 Slots=Size-FixedCount-Chosen.Num();
            bool Possible=Tail[Index][0]>=Slots;
            for (int32 Axis=1;Possible && Axis<Required.Num();++Axis)
                Possible=Counts[Axis]+FMath::Min(Slots,Tail[Index][Axis])>=Required[Axis];
            if (Possible && Slots==0) return true;
            if (Possible && Index<Count)
            {
                Chosen.Add(Index);
                Add(Index++,1);
                continue;
            }
            if (Chosen.IsEmpty()) break;
            const int32 Last=Chosen.Pop(EAllowShrinking::No);
            Add(Last,-1);
            Index=Last+1;
        }
    }
    return false;
}
}

bool OGDispatchAuthored::DescribePartyShape(const UOGGatheringDispatchDefinition& D,FPartyShape& Out,FString& Error)
{
    Out={};
    Out.Minimum=D.MinimumPartySize;
    if (!D.RequiredParticipantSkillId.IsEmpty()) Out.Minimum=FMath::Max(Out.Minimum,D.MinimumQualifiedParticipants);
    FDispatchRoleReader Reader{Out,D.MaximumPartySize,Error};
    if (!Reader.Rule(D.HardConstraintsJson) || !Reader.Rule(D.AbortWhenJson)) return false;
    for (const auto& Objective:D.Objectives)
    {
        if (Objective.bMandatory && !Objective.ParticipantRequirementJson.IsEmpty())
            Out.Minimum=FMath::Max(Out.Minimum,Objective.MinimumQualifiedParticipants);
        if (!Reader.Rule(Objective.ParticipantRequirementJson,Objective.bMandatory?&Objective.ObjectiveId:nullptr) ||
            !Reader.Rule(Objective.CompletionPredicateJson)) return false;
    }
    for (const auto& Stage:D.MissionStages)
    {
        if (!Reader.Rule(Stage.RequirementsJson) || !Reader.Rule(Stage.AbortWhenJson) ||
            !Reader.Rule(Stage.CompatibleWithPrimaryWhenJson) || !Reader.Outcomes(Stage.TerritorialOutcomesJson) ||
            !Reader.Outcomes(Stage.FacilityOutcomesJson)) return false;
        for (const auto& Transfer:Stage.ResourceTransfers)
            if (!Reader.Binding(Transfer.SourceBinding.ToString()) || !Reader.Binding(Transfer.DestinationBinding.ToString()))
                return false;
    }
    Out.QualificationSlots.Sort();
    return true;
}

bool OGDispatchAuthored::SelectOrderedParty(IOGWorldStore& Store,const UOGGatheringDispatchDefinition& D,
    const FOGEntityId& Ruler,const FOGEntityId& Territory,int64 Tick,const TArray<FOGEntityId>& Available,
    TArray<FOGEntityId>& Selected,FString& Error)
{
    Selected.Reset();
    FPartyShape Shape;
    if (!DescribePartyShape(D,Shape,Error)) return false;
    if (Available.Num()<Shape.Minimum) return true;

    FOGStrategicRuleContext Context;
    if (!BuildContext(Store,Ruler,Territory,D.LocationId,D.TargetLocationId,{},Tick,Context,Error)) return false;
    TArray<int32> Required{Shape.Minimum};
    const bool NeedsSkill=!D.RequiredParticipantSkillId.IsEmpty();
    if (NeedsSkill) Required.Add(D.MinimumQualifiedParticipants);
    TArray<TSharedPtr<FJsonObject>> Rules;
    TArray<bool> Linked;
    for (const auto& Objective:D.Objectives)
    {
        if (!Objective.bMandatory || Objective.ParticipantRequirementJson.IsEmpty()) continue;
        TSharedPtr<FJsonObject> Predicate;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Objective.ParticipantRequirementJson),Predicate) || !Predicate)
            return false;
        Rules.Add(MoveTemp(Predicate));
        Linked.Add(Shape.LinkedObjectives.Contains(Objective.ObjectiveId));
        Required.Add(Objective.MinimumQualifiedParticipants);
    }

    TArray<TArray<int32>> Coverage;
    const auto Evaluate=[&](int32 Index,bool LinkedOnly)
    {
        Context.ActorId=Available[Index];
        for (int32 Rule=0;Rule<Rules.Num();++Rule)
        {
            if (Linked[Rule]!=LinkedOnly) continue;
            bool Meets=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Rules[Rule],Context,Meets,Error)) return false;
            Coverage[Index][1+int32(NeedsSkill)+Rule]=Meets?1:0;
        }
        return true;
    };
    for (int32 Index=0;Index<Available.Num();++Index)
    {
        auto& Axes=Coverage.AddDefaulted_GetRef();
        Axes.Init(0,Required.Num());
        Axes[0]=1;
        if (NeedsSkill)
        {
            TArray<FOGEntitySkillRecord> Skills;
            if (!Store.ListEntitySkills(Available[Index],Skills,Error)) return false;
            const auto* Skill=Skills.FindByPredicate([&](const auto& Row)
                { return Row.OwnerEntityId==Available[Index] && Row.SkillId==D.RequiredParticipantSkillId; });
            bool Skilled=false;
            if (Skill && !FOGCharacterProgressionService(Store).ReadSkillStateAt(*Skill,
                D.RequiredParticipantSkillState,Tick,Skilled,Error)) return false;
            Axes[1]=Skilled?1:0;
        }
        if (!Evaluate(Index,false)) return false;
    }
    // Do not enumerate linked roles on a roster already unable to meet an
    // independent skill or objective. This check is necessary, not sufficient.
    for (int32 Axis=1;Axis<Required.Num();++Axis)
    {
        const int32 Rule=Axis-1-int32(NeedsSkill);
        if (Rule>=0 && Linked[Rule]) continue;
        int32 Count=0;
        for (const auto& Member:Coverage) Count+=Member[Axis];
        if (Count<Required[Axis]) return true;
    }

    // Only the slots named in launch predicates affect role assignment.
    // Stage effects bind the final ordered party, never predicted outcomes.
    const auto& Slots=Shape.QualificationSlots;
    TArray<int32> Actors,Chosen;
    Actors.Init(INDEX_NONE,Slots.Num());
    TBitArray<> Fixed(false,Available.Num());
    int32 Limit=FMath::Min(D.MaximumPartySize,Available.Num());
    int32 Depth=0;
    while (Depth>=0)
    {
        if (Depth<Slots.Num())
        {
            int32& Next=Actors[Depth];
            if (Next!=INDEX_NONE) Fixed[Next]=false;
            do { ++Next; } while (Next<Available.Num() && Fixed[Next]);
            if (Next==Available.Num()) { Next=INDEX_NONE; --Depth; continue; }
            Fixed[Next]=true;
            Context.Bindings.Add(FName(*FString::Printf(TEXT("participant_%d"),Slots[Depth])),Available[Next]);
            ++Depth;
            continue;
        }
        if (!Slots.IsEmpty())
            for (int32 Index=0;Index<Available.Num();++Index) if (!Evaluate(Index,true)) return false;
        if (FillDispatchParty(Coverage,Required,Fixed,Slots.Num(),Limit,Chosen))
        {
            Selected.Reset();
            Selected.SetNum(Slots.Num()+Chosen.Num());
            for (int32 Role=0;Role<Slots.Num();++Role) Selected[Slots[Role]]=Available[Actors[Role]];
            int32 Cursor=0;
            for (auto& Member:Selected) if (!Member.IsValid()) Member=Available[Chosen[Cursor++]];
            if (Selected.Num()==Shape.Minimum) break;
            Limit=Selected.Num()-1;
        }
        --Depth;
    }
    return true;
}
