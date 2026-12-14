#include "World/OGTerritoryControlService.h"
#include "Runtime/OGReportService.h"

#include "Events/OGWorldEvent.h"
#include "Misc/ScopeExit.h"
#include "OGSovereigntyJson.h"
#include "World/OGSovereigntyService.h"

namespace
{
bool CurrentClaimCanProveAt(const FOGTerritoryClaimRecord& Claim, int64 WorldTick)
{
    // A current row cannot reconstruct a pre-update historical control state.
    // In particular it must not grant control before a newer reaffirmation.
    return Claim.ClaimStartWorldTick <= WorldTick &&
        Claim.UpdatedWorldTick <= WorldTick &&
        (!Claim.bHasEffectiveControlStart || Claim.EffectiveControlStartWorldTick <= WorldTick);
}
}

bool FOGTerritoryControlService::IsEffectiveState(
    FName ControlState)
{
    return ControlState == FName(TEXT("effective")) ||
        ControlState == FName(TEXT("controlled"));
}

bool FOGTerritoryControlService::EvaluateEffectiveControl(
    const FOGEntityId& TerritoryId,
    int64 WorldTick,
    FOGTerritoryEffectiveControlResult& OutResult,
    FString& OutError) const
{
    OutResult = FOGTerritoryEffectiveControlResult();
    OutResult.TerritoryId = TerritoryId;
    OutError.Reset();

    if (!TerritoryId.IsValid() ||
        WorldTick < 0)
    {
        OutError =
            TEXT("Effective-control evaluation requires a valid Territory ID and non-negative world tick.");
        return false;
    }

    TArray<FOGTerritoryClaimRecord> Claims;
    if (!Store.ListTerritoryClaimsByTerritory(
            TerritoryId,
            Claims,
            OutError))
    {
        return false;
    }

    TSet<FOGEntityId> EffectiveRulers;
    for (const FOGTerritoryClaimRecord& Claim :
         Claims)
    {
        if (!IsEffectiveState(Claim.ControlState) || !CurrentClaimCanProveAt(Claim, WorldTick))
        {
            continue;
        }

        OutResult.EffectiveClaimIds.Add(
            Claim.ClaimId);

        if (!EffectiveRulers.Contains(
                Claim.RulerId))
        {
            EffectiveRulers.Add(
                Claim.RulerId);
            OutResult.EffectiveRulerIds.Add(
                Claim.RulerId);
        }
    }

    FString JointIdentity;
    bool bSharedSovereignty=true;
    for (const auto& Claim:Claims)
    {
        if (!IsEffectiveState(Claim.ControlState) || !CurrentClaimCanProveAt(Claim,WorldTick)) continue;
        TSharedPtr<FJsonObject> State; FString Joint,Ignored;
        if (!OGSovereigntyJson::Read(Claim.StateJson,State,Ignored) ||
            !State->TryGetStringField(TEXT("co_sovereignty_id"),Joint) || Joint.TrimStartAndEnd().IsEmpty())
        { bSharedSovereignty=false; break; }
        if (JointIdentity.IsEmpty()) JointIdentity=Joint;
        else if (JointIdentity!=Joint) { bSharedSovereignty=false; break; }
    }
    OutResult.bContested=OutResult.EffectiveRulerIds.Num()>1 && !bSharedSovereignty;
    return true;
}

bool FOGTerritoryControlService::BeginDisplacement(
    const FOGEntityId& ClaimId,
    int64 WorldTick,
    int64 FiveDayReclaimDeadlineWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!ClaimId.IsValid() ||
        WorldTick < 0 ||
        FiveDayReclaimDeadlineWorldTick <= WorldTick)
    {
        OutError =
            TEXT("Displacement requires a valid claim, non-negative tick, and a future five-day reclamation deadline.");
        return false;
    }

    if (!Store.BeginTransaction(OutError)) return false;
    auto Rollback = [&]()
    {
        FString Ignored;
        Store.RollbackTransaction(Ignored);
        return false;
    };
    bool bFound = false;
    FOGTerritoryClaimRecord Claim;
    if (!Store.TryReadTerritoryClaim(
            ClaimId,
            bFound,
            Claim,
            OutError))
    {
        return Rollback();
    }

    if (!bFound)
    {
        OutError =
            TEXT("Cannot displace an unknown Territory claim.");
        return Rollback();
    }

    if (!IsEffectiveState(
            Claim.ControlState) || !CurrentClaimCanProveAt(Claim,WorldTick))
    {
        OutError =
            TEXT("Only an effectively controlled Territory claim can enter displacement.");
        return Rollback();
    }

    Claim.ControlState =
        FName(TEXT("displaced"));
    Claim.bHasDisplacedWorldTick = true;
    Claim.DisplacedWorldTick =
        WorldTick;
    Claim.bHasReclaimDeadline = true;
    Claim.ReclaimDeadlineWorldTick =
        FiveDayReclaimDeadlineWorldTick;
    Claim.UpdatedWorldTick =
        WorldTick;

    if (!Store.UpsertTerritoryClaim(Claim, Claim.ClaimStartWorldTick, OutError) ||
        !RefreshTerritoryProjection(Claim.TerritoryId,WorldTick,OutError)) return Rollback();

    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId();
    Event.EventType =
        FName(TEXT("territory.displaced"));
    Event.WorldTick = WorldTick;
    Event.PrimaryEntity = Claim.TerritoryId;
    Event.RelatedEntities.Add(
        Claim.ClaimId);
    Event.RelatedEntities.Add(
        Claim.RulerId);
    Event.bChronicleEligible = true;
    Event.PayloadJson = FString::Printf(
        TEXT("{\"reclaim_deadline_world_tick\":%lld}"),
        static_cast<long long>(
            FiveDayReclaimDeadlineWorldTick));

    FOGEntityId ReportId;
    const FString ReportPayload = TEXT("{\"summary\":\"Control of a territory was displaced.\"}");
    if (!Store.AppendWorldEvent(Event, OutError) ||
        !FOGReportService(Store).CreateReport(Claim.RulerId, Event.EventId, TEXT("territory"),
            FOGReportService::UrgentPriority, WorldTick, ReportPayload, ReportId, OutError) ||
        !Store.CommitTransaction(OutError)) return Rollback();
    return true;
}

bool FOGTerritoryControlService::ReclaimTerritory(
    const FOGEntityId& ClaimId,
    int64 WorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!ClaimId.IsValid() ||
        WorldTick < 0)
    {
        OutError =
            TEXT("Territory reclamation requires a valid claim and non-negative world tick.");
        return false;
    }

    // Lock the canonical state used to authorize this change through commit.
    if (!Store.BeginTransaction(OutError))
    {
        return false;
    }
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            Store.RollbackTransaction(RollbackError);
        }
    };

    bool bFound = false;
    FOGTerritoryClaimRecord Claim;
    if (!Store.TryReadTerritoryClaim(
            ClaimId,
            bFound,
            Claim,
            OutError))
    {
        return false;
    }

    if (!bFound)
    {
        OutError =
            TEXT("Cannot reclaim an unknown Territory claim.");
        return false;
    }

    if (Claim.ControlState !=
            FName(TEXT("displaced")) ||
        !Claim.bHasReclaimDeadline ||
        !Claim.bHasDisplacedWorldTick)
    {
        OutError =
            TEXT("Territory claim is not inside a reclamation window.");
        return false;
    }

    if (WorldTick < Claim.DisplacedWorldTick || Claim.UpdatedWorldTick>WorldTick)
    {
        OutError = TEXT("Territory reclamation cannot predate the displacement.");
        return false;
    }

    // "By the end of the window" means the exact deadline is still reclaimable.
    if (WorldTick >
        Claim.ReclaimDeadlineWorldTick)
    {
        OutError =
            TEXT("Territory reclamation deadline has expired.");
        return false;
    }

    Claim.ControlState =
        FName(TEXT("controlled"));
    if (!Claim.bHasEffectiveControlStart)
    {
        Claim.bHasEffectiveControlStart = true;
        Claim.EffectiveControlStartWorldTick =
            Claim.ClaimStartWorldTick;
    }

    Claim.bHasDisplacedWorldTick = false;
    Claim.DisplacedWorldTick = 0;
    Claim.bHasReclaimDeadline = false;
    Claim.ReclaimDeadlineWorldTick = 0;
    Claim.UpdatedWorldTick =
        WorldTick;

    if (!Store.UpsertTerritoryClaim(
            Claim,
            Claim.ClaimStartWorldTick,
            OutError))
    {
        return false;
    }

    if (!RefreshTerritoryProjection(Claim.TerritoryId,WorldTick,OutError)) return false;
    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId();
    Event.EventType =
        FName(TEXT("territory.reclaimed"));
    Event.WorldTick = WorldTick;
    Event.PrimaryEntity =
        Claim.TerritoryId;
    Event.RelatedEntities.Add(
        Claim.ClaimId);
    Event.RelatedEntities.Add(
        Claim.RulerId);
    Event.bChronicleEligible = true;

    if (!Store.AppendWorldEvent(
            Event,
            OutError))
    {
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        return false;
    }
    bCommitted = true;

    return true;
}

bool FOGTerritoryControlService::ExpireReclamationIfDue(
    const FOGEntityId& ClaimId,
    int64 WorldTick,
    bool& bOutExpired,
    FString& OutError)
{
    bOutExpired = false;
    OutError.Reset();

    if (!ClaimId.IsValid() ||
        WorldTick < 0)
    {
        OutError =
            TEXT("Reclamation expiry requires a valid claim and non-negative world tick.");
        return false;
    }

    // Lock the canonical state used to authorize this change through commit.
    if (!Store.BeginTransaction(OutError))
    {
        return false;
    }
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            Store.RollbackTransaction(RollbackError);
        }
    };

    bool bFound = false;
    FOGTerritoryClaimRecord Claim;
    if (!Store.TryReadTerritoryClaim(
            ClaimId,
            bFound,
            Claim,
            OutError))
    {
        return false;
    }

    if (!bFound)
    {
        OutError =
            TEXT("Cannot evaluate reclamation expiry for an unknown Territory claim.");
        return false;
    }

    if (Claim.ControlState !=
            FName(TEXT("displaced")) ||
        !Claim.bHasReclaimDeadline)
    {
        return true;
    }

    if (WorldTick <=
        Claim.ReclaimDeadlineWorldTick)
    {
        return true;
    }
    if (Claim.UpdatedWorldTick>WorldTick)
    {
        OutError=TEXT("Reclamation cannot expire before the latest claim observation.");
        return false;
    }

    Claim.ControlState =
        FName(TEXT("lost"));
    Claim.UpdatedWorldTick =
        WorldTick;

    if (!Store.UpsertTerritoryClaim(
            Claim,
            Claim.ClaimStartWorldTick,
            OutError))
    {
        return false;
    }

    if (!RefreshTerritoryProjection(Claim.TerritoryId,WorldTick,OutError)) return false;
    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId();
    Event.EventType =
        FName(TEXT("territory.reclamation_expired"));
    Event.WorldTick = WorldTick;
    Event.PrimaryEntity =
        Claim.TerritoryId;
    Event.RelatedEntities.Add(
        Claim.ClaimId);
    Event.RelatedEntities.Add(
        Claim.RulerId);
    Event.bChronicleEligible = true;

    if (!Store.AppendWorldEvent(
            Event,
            OutError))
    {
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        return false;
    }
    bCommitted = true;

    bOutExpired = true;
    return true;
}

bool FOGTerritoryControlService::ListActiveClaimsForLocation(
    const FOGEntityId& LocationId,
    TArray<FOGTerritoryClaimRecord>& OutClaims,
    FString& OutError, int64 AsOfWorldTick) const
{
    return Store.ListActiveClaimsForLocation(
        LocationId,
        OutClaims,
        OutError, AsOfWorldTick);
}

bool FOGTerritoryControlService::HasSecuredControlAtLocation(
    const FOGEntityId& LocationId, const FOGEntityId& RulerId,
    const FOGEntityId& RequiredTerritoryId, int64 WorldTick, bool& bOutSecured, FString& OutError) const
{
    bOutSecured = false;
    OutError.Reset();
    if (!LocationId.IsValid() || !RulerId.IsValid() || WorldTick < 0)
    {
        OutError = TEXT("Secured control requires canonical Location/Ruler IDs and a nonnegative tick.");
        return false;
    }

    TArray<FOGTerritoryClaimRecord> Claims;
    if (!ListActiveClaimsForLocation(LocationId, Claims, OutError, WorldTick)) return false;
    bool bHasOwnedClaim = false;
    TMap<FOGEntityId,TSet<FString>> JointByTerritory;
    TSet<FOGEntityId> Unshared;
    for (const auto& Claim:Claims)
    {
        if (Claim.RulerId!=RulerId || !IsEffectiveState(Claim.ControlState) || !CurrentClaimCanProveAt(Claim,WorldTick)) continue;
        TSharedPtr<FJsonObject> State; FString Joint,Ignored;
        auto& JointSovereignties=JointByTerritory.FindOrAdd(Claim.TerritoryId);
        if (OGSovereigntyJson::Read(Claim.StateJson,State,Ignored) && State->TryGetStringField(TEXT("co_sovereignty_id"),Joint) &&
            !Joint.TrimStartAndEnd().IsEmpty()) JointSovereignties.Add(Joint);
        else Unshared.Add(Claim.TerritoryId);
    }
    for (const FOGTerritoryClaimRecord& Claim : Claims)
    {
        if (!IsEffectiveState(Claim.ControlState) || !CurrentClaimCanProveAt(Claim, WorldTick))
            continue;
        // A different Territory membership does not make a rival's control
        // irrelevant to the exact place where this action will take effect.
        if (Claim.RulerId != RulerId)
        {
            // A joint claim has to cover this very Territory. A matching
            // string on another overlapping holding grants no such right.
            const auto& JointSovereignties=JointByTerritory.FindOrAdd(Claim.TerritoryId);
            TSharedPtr<FJsonObject> State; FString Joint,Ignored;
            if (Unshared.Contains(Claim.TerritoryId) || JointSovereignties.Num()!=1 ||
                !OGSovereigntyJson::Read(Claim.StateJson,State,Ignored) || !State->TryGetStringField(TEXT("co_sovereignty_id"),Joint) ||
                !JointSovereignties.Contains(Joint)) return true;
            continue;
        }
        if (!RequiredTerritoryId.IsValid() || Claim.TerritoryId == RequiredTerritoryId)
            bHasOwnedClaim = true;
    }
    bool bUnproven = false;
    if (!Store.HasUnprovenLocationClaimState(LocationId, WorldTick, RulerId, RequiredTerritoryId,
            bHasOwnedClaim, bUnproven, OutError)) return false;
    if (bUnproven)
    { OutError = TEXT("Older Location control cannot be settled from a newer covered claim."); return false; }
    bOutSecured = bHasOwnedClaim;
    return true;
}

bool FOGTerritoryControlService::FindUniqueEffectiveTerritoryAtLocation(
    const FOGEntityId& LocationId, const FOGEntityId& RulerId,
    int64 WorldTick, FOGEntityId& OutTerritoryId, FString& OutError) const
{
    OutTerritoryId = FOGEntityId();
    OutError.Reset();
    if (!LocationId.IsValid() || !RulerId.IsValid() || WorldTick < 0)
    {
        OutError = TEXT("Location control requires canonical Location/Ruler IDs and a nonnegative tick.");
        return false;
    }
    TArray<FOGTerritoryClaimRecord> Claims;
    if (!ListActiveClaimsForLocation(LocationId, Claims, OutError, WorldTick)) return false;
    const FOGTerritoryClaimRecord* Effective = nullptr;
    for (const auto& Claim : Claims)
    {
        if (!IsEffectiveState(Claim.ControlState) || !CurrentClaimCanProveAt(Claim, WorldTick))
            continue;
        if (Claim.RulerId!=RulerId) continue;
        if (Effective && Effective->TerritoryId!=Claim.TerritoryId) return true;
        Effective = &Claim;
    }
    if (Effective && Effective->RulerId == RulerId)
    {
        bool Secured=false;
        if (!HasSecuredControlAtLocation(LocationId,RulerId,Effective->TerritoryId,WorldTick,Secured,OutError)) return false;
        if (!Secured) return true;
        bool bUnproven = false;
        if (!Store.HasUnprovenLocationClaimState(LocationId, WorldTick, FOGEntityId(), FOGEntityId(),
                false, bUnproven, OutError)) return false;
        // A position can still be saved; it just cannot establish first return.
        if (bUnproven) return true;
        OutTerritoryId = Effective->TerritoryId;
    }
    return true;
}

bool FOGTerritoryControlService::FindPreferredEffectiveTerritoryForRuler(
    const FOGEntityId& RulerId,
    int64 WorldTick,
    FOGEntityId& OutTerritoryId,
    FString& OutError) const
{
    OutTerritoryId = FOGEntityId();
    OutError.Reset();

    if (!RulerId.IsValid() ||
        WorldTick < 0)
    {
        OutError =
            TEXT("Preferred Territory lookup requires a valid Ruler and non-negative world tick.");
        return false;
    }

    TArray<FOGTerritoryClaimRecord> Claims;
    FOGEntityId AuthoredMain;
    if (!ListRetainedHoldings(RulerId,WorldTick,Claims,AuthoredMain,OutError)) return false;
    bool bHaveBest = false;
    bool bBestMain = false;
    int64 BestStart = 0;
    FString BestId;
    for (const FOGTerritoryClaimRecord& Claim :
         Claims)
    {
        if (!IsEffectiveState(Claim.ControlState) || !CurrentClaimCanProveAt(Claim, WorldTick))
        {
            continue;
        }

        bool bTerritoryFound = false;
        FOGTerritoryRecord Territory;
        if (!Store.TryReadTerritory(
                Claim.TerritoryId,
                bTerritoryFound,
                Territory,
                OutError))
        {
            return false;
        }

        if (!bTerritoryFound)
        {
            OutError =
                TEXT("Effective Territory claim references a missing Territory.");
            return false;
        }

        const FString CandidateId =
            Claim.TerritoryId.ToString();
        const bool bCandidateMain=Claim.TerritoryId==AuthoredMain;

        const bool bBetter =
            !bHaveBest ||
            (bCandidateMain &&
             !bBestMain) ||
            (bCandidateMain ==
                 bBestMain &&
             (Claim.ClaimStartWorldTick <
                  BestStart ||
              (Claim.ClaimStartWorldTick ==
                   BestStart &&
               CandidateId.Compare(
                   BestId,
                   ESearchCase::CaseSensitive) < 0)));

        if (bBetter)
        {
            bHaveBest = true;
            bBestMain =
                bCandidateMain;
            BestStart =
                Claim.ClaimStartWorldTick;
            BestId =
                CandidateId;
            OutTerritoryId =
                Claim.TerritoryId;
        }
    }

    return true;
}

bool FOGTerritoryControlService::AnchorManifestationForWorldMode(
    const FOGEntityId& RulerId,
    const FOGEntityId& ManifestationId,
    int64 WorldTick,
    FOGEntityId& OutTerritoryId,
    FString& OutError)
{
    return AnchorManifestation(RulerId, ManifestationId, nullptr, WorldTick, OutTerritoryId, OutError);
}

bool FOGTerritoryControlService::AnchorManifestationAtWorldLocation(
    const FOGEntityId& RulerId, const FOGEntityId& ManifestationId,
    const FOGEntityId& LocationId, int64 WorldTick,
    FOGEntityId& OutTerritoryId, FString& OutError)
{
    return AnchorManifestation(RulerId, ManifestationId, &LocationId, WorldTick, OutTerritoryId, OutError);
}

bool FOGTerritoryControlService::AnchorManifestation(
    const FOGEntityId& RulerId, const FOGEntityId& ManifestationId,
    const FOGEntityId* PhysicalLocationId, int64 WorldTick,
    FOGEntityId& OutTerritoryId, FString& OutError)
{
    OutTerritoryId = FOGEntityId();
    OutError.Reset();

    if (!RulerId.IsValid() ||
        !ManifestationId.IsValid() ||
        WorldTick < 0)
    {
        OutError =
            TEXT("World Mode anchoring requires valid Ruler/Manifestation IDs and a non-negative world tick.");
        return false;
    }

    bool bFound = false;
    FOGCharacterManifestationRecord Manifestation;
    if (!Store.TryReadCharacterManifestation(
            ManifestationId,
            bFound,
            Manifestation,
            OutError))
    {
        return false;
    }

    if (!bFound)
    {
        OutError =
            TEXT("Cannot anchor an unknown Manifestation.");
        return false;
    }

    bool Commandable=false;
    if (!FOGSovereigntyService(Store).CanCommandManifestation(RulerId,ManifestationId,WorldTick,NAME_None,Commandable,OutError)) return false;
    if (!Commandable)
    {
        OutError =
            TEXT("Manifestation anchoring requires its actual owner or current superior contract Authority.");
        return false;
    }

    if (!Manifestation.IsLiveLifecycle() || WorldTick < Manifestation.AcquisitionWorldTick)
    {
        OutError =
            TEXT("Only an already-acquired live Manifestation may establish a World Mode anchor.");
        return false;
    }

    if (Manifestation.WorldModeAnchorTerritoryId.IsValid())
    {
        OutTerritoryId =
            Manifestation.WorldModeAnchorTerritoryId;
        return true;
    }

    if (PhysicalLocationId)
    {
        FOGWorldPresenceRecord Presence;
        if (!Store.TryReadWorldPresence(RulerId, bFound, Presence, OutError)) return false;
        if (!bFound || Presence.EntityId != RulerId ||
            Presence.LocationId != *PhysicalLocationId || Presence.UpdatedWorldTick != WorldTick)
        {
            OutError = TEXT("First World Mode anchoring requires the owning Ruler's current physical presence.");
            return false;
        }
        if (!FindUniqueEffectiveTerritoryAtLocation(*PhysicalLocationId, RulerId, WorldTick, OutTerritoryId, OutError))
            return false;
    }
    else
    {
        FOGWorldPresenceRecord Presence;
        if (!Store.TryReadWorldPresence(RulerId,bFound,Presence,OutError)) return false;
        if (!bFound || !Presence.LocationId.IsValid() || Presence.UpdatedWorldTick>WorldTick)
        { OutError=TEXT("First World Mode anchoring requires the owning Ruler's actual physical return."); return false; }
        if (!FindUniqueEffectiveTerritoryAtLocation(Presence.LocationId,RulerId,WorldTick,OutTerritoryId,OutError)) return false;
    }

    if (!OutTerritoryId.IsValid())
    {
        OutError =
            TEXT("World Mode anchoring requires the Ruler to have effective controlled Territory.");
        return false;
    }

    return Store.SetManifestationAnchor(
        ManifestationId,
        OutTerritoryId,
        WorldTick,
        OutError);
}
