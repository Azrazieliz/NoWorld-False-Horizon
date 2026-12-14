#include "World/OGCivilizationLogisticsService.h"
#include "OGSovereigntyJson.h"
#include "Content/OGDefinitionLibrary.h"

bool FOGCivilizationLogisticsService::SetCivilizationState(
    const FOGCivilizationStateRecord& State,
    FString& OutError)
{
    // This profile writer is not the development owner. It must neither
    // synthesize a program without an opening receipt nor make another
    // allocation possible by dropping an existing one.
    OGSovereigntyJson::FTransaction Transaction(Store,OutError);
    if (!Transaction) return false;
    bool Found=false; FOGCivilizationStateRecord Existing,Next=State;
    TSharedPtr<FJsonObject> Prior,Proposed;
    const auto Decode=[&](const FString& Text,TSharedPtr<FJsonObject>& Object)
    {
        const FString Json=Text.IsEmpty()?FString(TEXT("{}")):Text;
        return UOGDefinitionLibrary::ValidateUnambiguousJson(Json,OutError) &&
            OGSovereigntyJson::Read(Json,Object,OutError);
    };
    if (!Store.TryReadCivilizationState(State.CivilizationEntityId,Found,Existing,OutError) ||
        !Decode(State.StateJson,Proposed) || (Found && !Decode(Existing.StateJson,Prior))) return false;
    const TSharedPtr<FJsonObject> *Retained=nullptr,*Replacement=nullptr;
    const bool Had=Found && Prior->HasField(TEXT("development"));
    if (Had && (Existing.GenreProfileId!=State.GenreProfileId ||
        !Prior->TryGetObjectField(TEXT("development"),Retained) || !Retained || !*Retained))
    { OutError=TEXT("A civilization profile cannot replace its development genre or retained programs."); return false; }
    if (Proposed->HasField(TEXT("development")) && (!Had ||
        !Proposed->TryGetObjectField(TEXT("development"),Replacement) || !Replacement || !*Replacement ||
        OGSovereigntyJson::Write(*Retained)!=OGSovereigntyJson::Write(*Replacement)))
    { OutError=TEXT("Only civilization development can create or change settlement allocations."); return false; }
    if (Had)
    {
        Proposed->SetObjectField(TEXT("development"),*Retained);
        Next.StateJson=OGSovereigntyJson::Write(Proposed);
    }
    return Store.UpsertCivilizationState(Next,OutError) && Transaction.Commit();
}

bool FOGCivilizationLogisticsService::SetCivilizationDimension(
    const FOGCivilizationDimensionRecord& Dimension,
    FString& OutError)
{
    bool bFound = false;
    FOGCivilizationStateRecord Civilization;
    if (!Store.TryReadCivilizationState(
            Dimension.CivilizationEntityId,
            bFound,
            Civilization,
            OutError))
    {
        return false;
    }

    if (!bFound)
    {
        OutError =
            TEXT("Civilization dimension requires an existing civilization profile.");
        return false;
    }

    return Store.UpsertCivilizationDimension(
        Dimension,
        OutError);
}

bool FOGCivilizationLogisticsService::SaveLogisticsRoute(
    const FOGLogisticsRouteRecord& Route,
    int64 WorldTick,
    const FOGLogisticsCapabilityValidator& CapabilityValidator,
    FString& OutError)
{
    OutError.Reset();

    if (WorldTick < 0 ||
        !CapabilityValidator)
    {
        OutError =
            TEXT("Logistics route requires a valid world tick and capability validator.");
        return false;
    }

    // Capability checks and publication share the canonical write frame.
    if (!Store.BeginTransaction(OutError)) return false;
    const auto Rollback = [&]()
    {
        FString RollbackError;
        if (!Store.RollbackTransaction(RollbackError))
            OutError += TEXT(" | Rollback error: ") + RollbackError;
        return false;
    };

    if (!CapabilityValidator(
            Route.OwnerEntityId,
            Route.TransportCapabilityId,
            Route.OriginLocationId,
            Route.OriginRealityId,
            Route.DestinationLocationId,
            Route.DestinationRealityId,
            OutError))
    {
        if (OutError.IsEmpty())
        {
            OutError =
                TEXT("Transport capability cannot establish this Logistics route.");
        }
        return Rollback();
    }

    if (!Store.UpsertLogisticsRoute(Route, WorldTick, OutError) ||
        !Store.CommitTransaction(OutError)) return Rollback();
    return true;
}
