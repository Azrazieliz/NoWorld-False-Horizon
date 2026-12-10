#include "Progression/OGCharacterProgressionService.h"

bool FOGCharacterProgressionService::ValidateManifestationExists(
    const FOGEntityId& ManifestationId,
    FString& OutError) const
{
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

    if (!bFound || !Manifestation.IsLiveLifecycle())
    {
        OutError =
            TEXT("Character progression requires a live canonical Manifestation.");
        return false;
    }

    return true;
}

bool FOGCharacterProgressionService::LearnSkill(
    const FOGEntitySkillRecord& Skill,
    const TArray<FOGSkillProvenanceRecord>& Provenance,
    FString& OutError)
{
    OutError.Reset();
    if (!Skill.OwnerEntityId.IsValid() || !Skill.SkillId.IsValid() ||
        Skill.LearnedWorldTick < 0 || Skill.CurrentState.IsNone())
    {
        OutError = TEXT("Skill-learning request is invalid.");
        return false;
    }

    if (!Store.BeginTransaction(OutError)) return false;
    const auto Rollback = [&]()
    {
        FString Ignored;
        Store.RollbackTransaction(Ignored);
        return false;
    };

    TArray<FOGEntitySkillRecord> Existing;
    if (!Store.ListEntitySkills(Skill.OwnerEntityId, Existing, OutError)) return Rollback();
    const auto* Previous = Existing.FindByPredicate([&](const auto& Row)
        { return Row.SkillId == Skill.SkillId; });
    const FString RequestedState = Skill.DevelopmentStateJson.IsEmpty() ? TEXT("{}") : Skill.DevelopmentStateJson;
    const bool bStateChanged = !Previous || Previous->CurrentState != Skill.CurrentState ||
        Previous->DevelopmentStateJson != RequestedState;
    if (bStateChanged && Provenance.IsEmpty())
    {
        OutError = TEXT("New learning or a skill-state change requires explicit causal provenance.");
        return Rollback();
    }
    for (const auto& Source : Provenance)
    {
        if (Source.OwnerEntityId != Skill.OwnerEntityId || Source.SkillId != Skill.SkillId ||
            Source.SourceKind.IsNone() || Source.SourceContentOrEntityId.TrimStartAndEnd().IsEmpty() ||
            Source.SourceWorldTick < 0 || (!Previous && Source.SourceWorldTick > Skill.LearnedWorldTick))
        {
            OutError = TEXT("Skill provenance must match the canonical learner and technique, with a valid causal source and time.");
            return Rollback();
        }
    }

    TArray<FOGSkillProvenanceRecord> Recorded;
    if (Previous && !Store.ListSkillProvenance(Skill.OwnerEntityId, Skill.SkillId, Recorded, OutError))
        return Rollback();
    int64 LatestEvidenceTick = Previous ? Previous->LearnedWorldTick : 0;
    for (const auto& Source : Recorded)
        LatestEvidenceTick = FMath::Max(LatestEvidenceTick, Source.SourceWorldTick);
    const auto AlreadyRecorded = [&](const FOGSkillProvenanceRecord& Source)
    {
        return Recorded.ContainsByPredicate([&](const auto& Row)
        {
            return Row.SourceKind == Source.SourceKind &&
                Row.SourceContentOrEntityId.Equals(Source.SourceContentOrEntityId, ESearchCase::CaseSensitive);
        });
    };
    if (Previous && bStateChanged && !Provenance.ContainsByPredicate([&](const auto& Source)
        { return !AlreadyRecorded(Source) && Source.SourceWorldTick >= LatestEvidenceTick; }))
    {
        OutError = TEXT("Changing an existing technique requires a new causal source at or after the recorded evidence.");
        return Rollback();
    }

    // A replayed acquisition cannot overwrite a subsequent seal or evolution.
    // Preserve the original source record and acquisition date on replay.
    if (bStateChanged && !Store.UpsertEntitySkill(Skill, OutError)) return Rollback();
    for (const auto& Source : Provenance)
    {
        if (AlreadyRecorded(Source)) continue;
        if (!Store.UpsertSkillProvenance(Source, OutError)) return Rollback();
        Recorded.Add(Source);
    }
    if (!Store.CommitTransaction(OutError)) return Rollback();
    return true;
}

bool FOGCharacterProgressionService::SetRouteNode(
    const FOGManifestationRouteNodeRecord& Node,
    FString& OutError)
{
    if (!ValidateManifestationExists(
            Node.ManifestationId,
            OutError))
    {
        return false;
    }

    return Store.UpsertManifestationRouteNode(
        Node,
        OutError);
}

bool FOGCharacterProgressionService::UnlockOrUpdateForm(
    const FOGManifestationFormRecord& Form,
    FString& OutError)
{
    if (!ValidateManifestationExists(
            Form.ManifestationId,
            OutError))
    {
        return false;
    }

    return Store.UpsertManifestationForm(
        Form,
        OutError);
}

bool FOGCharacterProgressionService::SetReinforcement(
    const FOGManifestationReinforcementRecord& Reinforcement,
    FString& OutError)
{
    if (!ValidateManifestationExists(
            Reinforcement.ManifestationId,
            OutError))
    {
        return false;
    }

    return Store.UpsertManifestationReinforcement(
        Reinforcement,
        OutError);
}
