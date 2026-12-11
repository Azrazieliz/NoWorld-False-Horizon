#include "World/OGStartingRegionPresentation.h"
#include "Gacha/OGGachaService.h"
#include "Gacha/OGSharedGachaBannerDefinition.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Engine/GameInstance.h"

bool AOGWorldPresentationHud::ExecuteReviewedGachaDraw(int32 Count,const FString& Token,FString& Error,
    const FOGContentId& BatchTicketId,const FOGContentId& DesignatedVersionId)
{
    Error.Reset();
    if (bReviewedGachaDrawInFlight || Token.IsEmpty() || ((Count!=1&&Count!=10) && !BatchTicketId.IsValid()) || !bHasActiveGachaPresentation)
    { Error=TEXT("Review an available draw before confirming; another command may already be committing."); return false; }
    TGuardValue<bool> Guard(bReviewedGachaDrawInFlight,true);
    auto* Game=GetGameInstance();
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() ||
        !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Acquisition requires the local Ruler and canonical World."); return false; }
    const FOGEntityId DrawRuler=Session->BoundRulerId;
    const auto BannerId=ActiveGachaBanner.BannerId;
    if (!SelectInstalledGachaBanner(BannerId,Error)) return false; // Revalidates actual current playable pool and schedule.
    const int64 Tick=Core->GetCanonicalWorldTick();
    if (Tick<0 || Core->GetWorldStore()!=Store || !Core->IsCoreReady() ||
        !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=DrawRuler || ActiveGachaBanner.BannerId!=BannerId)
    { Error=TEXT("The canonical acquisition lifetime changed."); return false; }
    const FOGGachaBannerDefinition DrawBanner=ActiveGachaBanner;
    const int64 DrawSeed=GachaCommandSeed;
    TUniquePtr<FOGDefinitionConsumerLease> AcquisitionLease;
    if (!FOGInstalledGachaBannerLibrary::AcquireDrawSource(DrawBanner,Tick,
        Core->GetOptionalPackageHost(),AcquisitionLease,Error)) return false;
    if (!Core->IsCoreReady() || Core->GetWorldStore()!=Store || !Session->IsBoundToStoredRuler() ||
        Session->BoundRulerId!=DrawRuler || Core->GetCanonicalWorldTick()!=Tick ||
        !bHasActiveGachaPresentation || GachaSeedOwner!=DrawRuler || GachaCommandSeed!=DrawSeed ||
        !FOGGachaBannerDefinition::StaticStruct()->CompareScriptStruct(&ActiveGachaBanner,&DrawBanner,0))
    { Error=TEXT("Canonical acquisition lifetime changed during source validation."); return false; }
    TArray<FOGGachaPullResult> Results;
    if (!FOGGachaService(*Store,Core->GetOptionalPackageHost()).PullBatchReviewed(DrawBanner,DrawRuler,
        Tick,DrawSeed,Count,Token,Results,Error,BatchTicketId,DesignatedVersionId)) return false;
    LastGachaResults=MoveTemp(Results);
    for (const auto& Result:LastGachaResults)
    {
        if (Result.RngDrawCount == 0) continue;
        GachaCommandSeed=static_cast<int64>(static_cast<uint64>(GachaCommandSeed)+
            static_cast<uint64>(FMath::Max<int64>(1,Result.RngDrawCount+1)));
    }
    GachaSeedsByBanner.Add(DrawBanner.BannerId,GachaCommandSeed);
    GachaOverlay=TEXT("results"); GachaDetailsPage=0;
    FoundationStatusMessage=FString::Printf(TEXT("Summoned %d Manifestation%s."),Count,Count==1?TEXT(""):TEXT("s"));
    FString RefreshError;
    if (!Session->RefreshCanonicalProjections(RefreshError))
        UE_LOG(LogTemp,Warning,TEXT("Acquisition committed; projection refresh: %s"),*RefreshError);
    return true;
}
