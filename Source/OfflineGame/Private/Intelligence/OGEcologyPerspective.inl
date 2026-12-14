// A source member, its donor, a surveying actor and the affected habitat are
// different authorities. Route just the habitat author to the actual site.
// This is not a survey for an individual and establishes no player's knowledge.
namespace EcologyPerspective
{
using FResolution=TMap<FOGEntityId,TArray<TSharedPtr<FJsonValue>>>;
bool Handles(const UOGIntelligenceDefinition& D,const FOGWorldEvent& Event)
{
    if (D.Perspective!=EOGIntelligencePerspective::WorldAuthor || D.Responsibility!=TEXT("world_ecology") ||
        D.PerspectiveEntityKind!=TEXT("location")) return false;
    const auto Type=Event.EventType;
    return Type==TEXT("ecology.source_surveyed") || Type==TEXT("ecology.source_harvested") ||
        Type==TEXT("ecology.source_extracted") || Type==TEXT("ecology.source_reintroduced") ||
        Type==TEXT("ecology.source_migrated") || Type==TEXT("ecology.source_predated") ||
        Type==TEXT("ecology.population_changed") || Type==TEXT("ecology.source_established") ||
        Type==TEXT("ecology.source_vacancy_created") || Type==TEXT("ecology.source_recovered");
}

bool Read(IOGWorldStore& Store,const FOGWorldEvent& Event,int64 Tick,FResolution& Result,FString& Error)
{
    Result.Reset();
    const auto Type=Event.EventType;
    FObject Body; FString Ignored;
    if (Event.WorldTick<0 || Event.WorldTick>Tick || !Event.PrimaryEntity.IsValid() ||
        !Parse(Event.PayloadJson,Body,Ignored)) return true;
    const bool Migration=Type==TEXT("ecology.source_migrated");
    const bool Survey=Type==TEXT("ecology.source_surveyed");
    const bool Sponsored=Survey || Type==TEXT("ecology.source_harvested") ||
        Type==TEXT("ecology.source_extracted") || Type==TEXT("ecology.source_reintroduced");
    auto Resolve=[&](bool Destination) -> bool
    {
        FString Name;
        FOGEntityId Entity=Id(Body,Destination?TEXT("destination_source_entity_id"):TEXT("source_entity_id"));
        const auto Site=Id(Body,Destination?TEXT("destination_location_id"):TEXT("location_id"));
        if (Survey)
        {
            const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
            if (!Body->TryGetArrayField(TEXT("knowledge_facts"),Rows) || !Rows || Rows->Num()!=1 ||
                !(*Rows)[0] || (*Rows)[0]->Type!=EJson::Object) return true;
            const auto Fact=(*Rows)[0]->AsObject(); FString Key;
            if (Id(Fact,TEXT("owner_id"))!=Event.PrimaryEntity || !Fact->TryGetStringField(TEXT("fact_key"),Key) ||
                Key!=TEXT("ecology.source_surveyed")) return true;
            Entity=Id(Fact,TEXT("subject_id"));
            if (!Entity.IsValid() || !Event.RelatedEntities.Contains(Entity)) return true;
            bool Found=false; FName Kind; FString Text; int64 Revision=0; FObject State;
            if (!Store.TryReadEntity(Entity,Found,Kind,Text,Revision,Error)) return false;
            if (!Found || !Parse(Text,State,Ignored) || !State->TryGetStringField(TEXT("original_source_id"),Name)) return true;
        }
        else if (!Body->TryGetStringField(Destination?TEXT("destination_source_id"):TEXT("source_id"),Name)) return true;
        const auto Exact=FOGEcologySourceState::SourceId(Name);
        if (!Exact.IsValid() || (Entity.IsValid() && Entity!=Exact) ||
            ((!Sponsored || Destination) && !Entity.IsValid()) ||
            ((!Sponsored && !Destination) ? Event.PrimaryEntity!=Exact : !Event.RelatedEntities.Contains(Exact))) return true;
        FOGEcologySourceState Source;
        if (!Source.Read(Store,Name,Error)) return false;
        if (!Source.bReadFound || Source.Id!=Exact || !Source.Location.IsValid() || !Source.HarvestRule.IsValid() ||
            !Event.RelatedEntities.Contains(Source.Location) || (Site.IsValid() && Source.Location!=Site) ||
            ((!Sponsored || Survey) && !Site.IsValid())) return true;
        FString Rule;
        if (Body->TryGetStringField(TEXT("harvest_rule_id"),Rule) && Rule!=Source.HarvestRule.ToString()) return true;
        if (!Source.RequirePopulationStateAt(Tick,Error)) return false;
        bool Found=false; FOGLocationRecord Habitat;
        if (!Store.TryReadLocation(Source.Location,Found,Habitat,Error)) return false;
        if (!Found || Habitat.CreatedWorldTick>Event.WorldTick || Habitat.LatestGeometryWorldTick>Tick) return true;
        auto Current=MakeShared<FJsonObject>();
        Current->SetStringField(TEXT("source_id"),Name);
        Current->SetStringField(TEXT("source_entity_id"),Exact.ToString());
        Current->SetStringField(TEXT("location_id"),Source.Location.ToString());
        Current->SetStringField(TEXT("harvest_rule_id"),Source.HarvestRule.ToString());
        Current->SetStringField(TEXT("current_population_revision"),LexToString(Source.PopulationRevision));
        Current->SetStringField(TEXT("event_side"),Destination?TEXT("migration_destination"):
            (Migration?TEXT("migration_origin"):TEXT("source")));
        Current->SetBoolField(TEXT("currently_occupied"),!Source.bRemoved);
        Current->SetBoolField(TEXT("quantified"),Source.IsQuantified());
        if (Source.IsQuantified())
        {
            // A legacy occupancy bit carries no estimate of group size or
            // reserves. Only the canonical quantified record has these.
            Current->SetStringField(TEXT("current_population_exact"),LexToString(Source.Count));
            Current->SetStringField(TEXT("carrying_capacity_exact"),LexToString(Source.Capacity));
            Current->SetStringField(TEXT("current_energy_exact"),LexToString(Source.Energy));
            Current->SetStringField(TEXT("energy_capacity_exact"),LexToString(Source.EnergyCapacity));
            Current->SetStringField(TEXT("occupation_epoch_exact"),LexToString(Source.OccupationEpoch));
            if (Source.PopulationParent.IsValid()) Current->SetStringField(TEXT("population_parent_id"),Source.PopulationParent.ToString());
            if (Source.NetworkRoot.IsValid()) Current->SetStringField(TEXT("population_network_root_id"),Source.NetworkRoot.ToString());
        }
        Current->SetBoolField(TEXT("physically_accessible"),Habitat.bPhysicallyAccessible);
        const TCHAR* AtEvent=Destination?TEXT("destination_population_revision_after"):TEXT("source_population_revision_after");
        if (Body->HasField(AtEvent))
        {
            FString Text; int64 Historical=-1;
            if (!Body->TryGetStringField(AtEvent,Text) || !LexTryParseString(Historical,*Text) ||
                Text!=LexToString(Historical) || Historical<0 || Historical>Source.PopulationRevision) return true;
            Current->SetStringField(TEXT("population_revision_at_receipt"),Text);
            Current->SetBoolField(TEXT("changed_since_receipt"),Historical!=Source.PopulationRevision);
        }
        Result.FindOrAdd(Source.Location).Add(MakeShared<FJsonValueObject>(Current));
        return true;
    };
    if (!Resolve(false) || (Migration && !Resolve(true))) return false;
    if (Migration)
    {
        int32 Count=0; for (const auto& Pair:Result) Count+=Pair.Value.Num();
        if (Count!=2 || Id(Body,TEXT("source_entity_id"))==Id(Body,TEXT("destination_source_entity_id"))) Result.Reset();
    }
    return true;
}
}
