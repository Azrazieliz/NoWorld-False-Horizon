#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Gacha/OGGachaService.h"
#include "Engine/GameInstance.h"

bool UOGGameCoreSubsystem::PrepareAcquisitionCommand(FOGEntityId& Ruler,FString& Error)
{
    Ruler={};
    if (!IsInGameThread() || bReleasingCanonicalRuntime || bSubmittingNativeAction ||
        !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive())
    { Error=TEXT("Acquisition is waiting for the current World action to finish."); return false; }
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler()) { Error=TEXT("Acquisition requires your current Ruler."); return false; }
    Ruler=Session->BoundRulerId; const auto* OriginalStore=WorldStore.Get();
    if (!PumpCanonicalClock(Error)) return false;
    if (bReleasingCanonicalRuntime || WorldStore.Get()!=OriginalStore || !IsValid(Session) ||
        !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Ruler || !bCoreReady)
    { Error=TEXT("Your current World changed before acquisition could continue."); return false; }
    return true;
}
bool UOGGameCoreSubsystem::PreviewAcquisitionPlan(const FOGAcquisitionPlanRequest& Request,
    FOGAcquisitionPlanPreview& Out,FString& Error) const
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !Session ||
        !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Request.RulerId)
    { Error=TEXT("Open acquisition from your current Ruler."); return false; }
    return FOGGachaService(*WorldStore,OptionalPackageHost.Get()).PreviewPlan(Request,GetCanonicalWorldTick(),Out,Error);
}
bool UOGGameCoreSubsystem::StartAcquisitionPlan(const FOGAcquisitionPlanRequest& Request,const FString& Confirmation,
    FOGAcquisitionPlanView& Out,FString& Error)
{
    if (bSubmittingAcquisitionPlan) { Error=TEXT("Acquisition is already committing your previous action."); return false; }
    TGuardValue<bool> Guard(bSubmittingAcquisitionPlan,true); FOGEntityId Ruler;
    if (!PrepareAcquisitionCommand(Ruler,Error) || Ruler!=Request.RulerId) return false;
    if (!FOGGachaService(*WorldStore,OptionalPackageHost.Get()).StartPlan(Request,GetCanonicalWorldTick(),Confirmation,Out,Error)) return false;
    FlushCommittedWorldEvents(); return true;
}
bool UOGGameCoreSubsystem::AdvanceAcquisitionPlan(const FOGEntityId& Plan,int64 Expected,
    FOGAcquisitionPlanView& Out,TArray<FOGGachaPullResult>& Results,FString& Error)
{
    Results.Reset();
    if (bSubmittingAcquisitionPlan) { Error=TEXT("Acquisition is already committing your previous action."); return false; }
    TGuardValue<bool> Guard(bSubmittingAcquisitionPlan,true); FOGEntityId Ruler;
    if (!PrepareAcquisitionCommand(Ruler,Error)) return false;
    if (!FOGGachaService(*WorldStore,OptionalPackageHost.Get()).AdvancePlan(Plan,Ruler,GetCanonicalWorldTick(),Expected,Out,Results,Error)) return false;
    FlushCommittedWorldEvents(); return true;
}
bool UOGGameCoreSubsystem::ReadAcquisitionPlans(TArray<FOGAcquisitionPlanView>& Out,FString& Error) const
{
    Out.Reset();
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Acquisition history requires your current World."); return false; }
    return FOGGachaService(*WorldStore,OptionalPackageHost.Get()).ListPlans(Session->BoundRulerId,Out,Error);
}
bool UOGGameCoreSubsystem::ReadAcquisitionResults(const FOGEntityId& Plan,int64 ThroughOrdinal,int32 Limit,
    FOGAcquisitionResultPage& Out,FString& Error) const
{
    Out={};
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !Session ||
        !Session->IsBoundToStoredRuler() || bSubmittingAcquisitionPlan)
    { Error=TEXT("Open committed acquisition history from the current Ruler."); return false; }
    return FOGGachaService(*WorldStore,OptionalPackageHost.Get()).ReadPlanResults(
        Plan,Session->BoundRulerId,GetCanonicalWorldTick(),ThroughOrdinal,Limit,Out,Error);
}
bool UOGGameCoreSubsystem::PreviewAcquisitionContinuation(const FOGEntityId& Plan,
    FOGAcquisitionPlanPreview& Out,FString& Error) const
{
    Out={};
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !Session ||
        !Session->IsBoundToStoredRuler() || bSubmittingAcquisitionPlan)
    { Error=TEXT("Review the offer from your current Ruler."); return false; }
    return FOGGachaService(*WorldStore,OptionalPackageHost.Get()).PreviewContinuation(
        Plan,Session->BoundRulerId,GetCanonicalWorldTick(),Out,Error);
}
bool UOGGameCoreSubsystem::ChangeAcquisitionPlanState(const FOGEntityId& Plan,bool Cancel,
    FOGAcquisitionPlanView& Out,FString& Error,const FString& ReviewedContinuation)
{
    if (bSubmittingAcquisitionPlan) { Error=TEXT("Acquisition is already committing your previous action."); return false; }
    TGuardValue<bool> Guard(bSubmittingAcquisitionPlan,true); FOGEntityId Ruler;
    if (!PrepareAcquisitionCommand(Ruler,Error)) return false;
    FOGGachaService Service(*WorldStore,OptionalPackageHost.Get());
    if (!(Cancel?Service.CancelPlan(Plan,Ruler,GetCanonicalWorldTick(),Out,Error):
        Service.ResumePlan(Plan,Ruler,GetCanonicalWorldTick(),Out,Error,ReviewedContinuation))) return false;
    FlushCommittedWorldEvents(); return true;
}
