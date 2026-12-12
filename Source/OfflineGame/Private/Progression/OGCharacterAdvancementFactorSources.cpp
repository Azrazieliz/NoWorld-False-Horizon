#include "OGCharacterAdvancementInternal.h"

namespace OGAdvancement
{
namespace
{
bool EntityAtPath(const TSharedPtr<FJsonObject>& Payload,const FString& Path,FOGEntityId& Out)
{
    Out={}; auto Current=Payload; TArray<FString> Parts; Path.ParseIntoArray(Parts,TEXT("."),false);
    if (Parts.IsEmpty()) return false;
    for (int32 Index=0;Index<Parts.Num()-1;++Index)
    {
        const TSharedPtr<FJsonObject>* Child=nullptr;
        if (!Current || !Current->TryGetObjectField(Parts[Index],Child)) return false;
        Current=*Child;
    }
    FString Text;
    return Current && Current->TryGetStringField(Parts.Last(),Text) && FGuid::Parse(Text,Out.Value) && Out.IsValid();
}
}

bool ResolveFactorSources(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGCharacterAdvancementRequest& Request,const FOGWorldEvent& Source,const TSharedPtr<FJsonObject>& Payload,
    const FOGCharacterAdvancementOperation& Operation,bool& Satisfied,TArray<FResolvedFactorSource>& Out,
    FString& Reason,FString& Error)
{
    Satisfied=false; Out.Reset(); Reason.Reset(); TSet<FOGEntityId> Seen;
    const auto Missing=[&](const FString& Message){Reason=Message; return true;};
    for (const auto& Requirement:Operation.SourceFactors)
    {
        FOGEntityId Owner,Instance;
        if (!EntityAtPath(Payload,Requirement.OwnerPath,Owner) || !EntityAtPath(Payload,Requirement.InstancePath,Instance) ||
            !Mentions(Source,Owner))
            return Missing(TEXT("The accepted activity did not actually identify this donor and constituent."));
        FResolvedFactorSource Resolved; bool Found=false;
        if (!Store.TryReadFactorInstance(Instance,Found,Resolved.Factor,Error)) return false;
        const auto& Factor=Resolved.Factor;
        if (!Found || Factor.OwnerEntityId!=Owner || Factor.FactorId!=Requirement.FactorId || Factor.AcquiredWorldTick>Source.WorldTick)
            return Missing(TEXT("The source activity does not prove the actual donor constituent at its own chronology."));
        if (Seen.Contains(Instance))
        { Error=TEXT("One Factor development cannot count the same source constituent twice."); return false; }
        Seen.Add(Instance);
        TSharedPtr<FJsonObject> State; int64 Observed=Factor.AcquiredWorldTick;
        if (!DevelopmentObject(Factor.StateJson,State,Error) ||
            !Integer(State,TEXT("development_observed_world_tick_exact"),Observed,Factor.AcquiredWorldTick)) return false;
        // A later donor refinement cannot retroactively improve the source of an
        // earlier absorption. Canonical immediate receipt observation supplies
        // this snapshot while the actual original constituent remains retained.
        if (Observed<Factor.AcquiredWorldTick || Observed>Source.WorldTick)
            return Missing(TEXT("The current donor state is newer than the actual acquisition activity; its original source observation is required."));
        FString Substance; State->TryGetStringField(TEXT("substance_id"),Substance);
        if ((Requirement.SubstanceId.IsValid() && FOGContentId(Substance)!=Requirement.SubstanceId) ||
            (Requirement.MinimumPurityBps>=0 && Factor.PurityBps<Requirement.MinimumPurityBps) ||
            (Requirement.MinimumMaturityBps>=0 && Factor.MaturityBps<Requirement.MinimumMaturityBps) ||
            (Requirement.MinimumCompletenessBps>=0 && Factor.CompletenessBps<Requirement.MinimumCompletenessBps))
            return Missing(TEXT("The actual source substance or quality does not meet the authored incorporation requirements."));
        if (Requirement.DonorCompletenessCostBps>0)
        {
            if (Owner!=Request.SubjectId)
            {
                bool Outside=false;
                if (!FOGCombatVitalityService(Store).IsOutsideCommittedEncounter(Owner,Outside,Error)) return false;
                if (!Outside) return Missing(TEXT("The donor is committed to another encounter."));
            }
            if (Factor.CompletenessBps<Requirement.DonorCompletenessCostBps)
                return Missing(TEXT("This constituent cannot supply the required completeness."));
            Resolved.DonorCompletenessCostBps=Requirement.DonorCompletenessCostBps;
            Resolved.DispositionReceipt=StableId(TEXT("factor_donor_disposition"),Source.EventId.ToString()+TEXT(":")+Instance.ToString());
            FOGWorldEvent Spent;
            if (!Store.TryReadWorldEvent(Resolved.DispositionReceipt,Found,Spent,Error)) return false;
            if (Found) return Missing(TEXT("This constituent was already spent from that source activity."));
        }
        auto C=Context(Request,Source.WorldTick,Payload,Host);
        C.Bindings.Add(TEXT("factor_source_owner"),Owner); C.Bindings.Add(TEXT("factor_source_instance"),Instance);
        bool Eligible=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Requirement.EligibilityJson,C,Eligible,Error)) return false;
        if (!Eligible) return Missing(TEXT("The actual donor source has not fulfilled its authored acquisition route."));
        Resolved.RelationKind=Requirement.RelationKind;
        auto Proof=MakeShared<FJsonObject>(); Proof->SetStringField(TEXT("parent_factor_instance_id"),Instance.ToString());
        Proof->SetStringField(TEXT("parent_owner_id"),Owner.ToString()); Proof->SetStringField(TEXT("parent_factor_id"),Factor.FactorId.ToString());
        Proof->SetStringField(TEXT("result_factor_id"),Operation.Id.ToString()); Proof->SetStringField(TEXT("result_substance_id"),Operation.SubstanceId.ToString());
        Proof->SetStringField(TEXT("relation_kind"),Requirement.RelationKind.ToString());
        Proof->SetStringField(TEXT("substance_id"),Substance); Proof->SetStringField(TEXT("source_event_id"),Source.EventId.ToString());
        PutInteger(Proof,TEXT("source_world_tick"),Source.WorldTick); PutInteger(Proof,TEXT("acquired_world_tick"),Factor.AcquiredWorldTick);
        PutInteger(Proof,TEXT("observed_world_tick"),Observed);
        Proof->SetNumberField(TEXT("purity_bps"),Factor.PurityBps); Proof->SetNumberField(TEXT("maturity_bps"),Factor.MaturityBps);
        Proof->SetNumberField(TEXT("completeness_bps"),Factor.CompletenessBps); Proof->SetObjectField(TEXT("source_conditions"),C.Evidence);
        if (Resolved.DispositionReceipt.IsValid())
        {
            Proof->SetStringField(TEXT("disposition_receipt_id"),Resolved.DispositionReceipt.ToString());
            Proof->SetNumberField(TEXT("donor_cost_bps"),Resolved.DonorCompletenessCostBps);
            Proof->SetNumberField(TEXT("remaining_completeness_bps"),Factor.CompletenessBps-Resolved.DonorCompletenessCostBps);
        }
        TArray<FOGFactorLineageRecord> Parents;
        if (!Store.ListFactorLineageForChild(Instance,Parents,Error)) return false;
        TArray<TSharedPtr<FJsonValue>> Ancestry;
        for (const auto& Parent:Parents)
        {
            auto Edge=MakeShared<FJsonObject>(); Edge->SetStringField(TEXT("parent_factor_instance_id"),Parent.ParentFactorInstanceId.ToString());
            Edge->SetStringField(TEXT("relation_kind"),Parent.RelationKind.ToString()); Edge->SetNumberField(TEXT("ordinal"),Parent.Ordinal);
            Ancestry.Add(MakeShared<FJsonValueObject>(Edge));
        }
        Proof->SetArrayField(TEXT("ancestry"),Ancestry); Resolved.Evidence=Proof; Out.Add(MoveTemp(Resolved));
    }
    Satisfied=true; return true;
}
}
