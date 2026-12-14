#include "OGWorldCatchment.h"
#include "OGSovereigntyJson.h"

namespace
{
bool CatchmentError(FString& Error,const TCHAR* Message)
{ Error=Message; return false; }
bool SourceFields(const FJsonObject& Object,const TSet<FString>& Allowed)
{
    for (const auto& Pair:Object.Values) if (!Allowed.Contains(Pair.Key)) return false;
    return true;
}
bool SourceNumber(const TSharedPtr<FJsonValue>& Value,double& Out)
{ return Value && Value->Type==EJson::Number && Value->TryGetNumber(Out) && FMath::IsFinite(Out); }
bool SourceNumber(const FJsonObject& Object,const TCHAR* Key,double& Out)
{ return SourceNumber(Object.Values.FindRef(Key),Out); }
bool SiteName(const FJsonObject& Object,const TCHAR* Key,FString& Out)
{
    return Object.HasTypedField<EJson::String>(Key) && Object.TryGetStringField(Key,Out) && !Out.IsEmpty() && Out==Out.TrimStartAndEnd();
}
bool CaptureCatchment(const FOGWorldConstructionArchetype& A,const FJsonObject& Row,
    FOGWorldTerrainProfile& P,FString& Error)
{
    if (A.Surface.Topology!=EOGWorldSurfaceTopology::HeightField || A.bWaterSurface ||
        !SourceFields(Row,{TEXT("network"),TEXT("biome"),TEXT("seam_tolerance_cm"),TEXT("rain_cm_s"),
            TEXT("infiltration_cm_s"),TEXT("evaporation_cm_s"),TEXT("reference_height_cm"),
            TEXT("reference_temperature_c"),TEXT("thermal_gradient_c_cm"),TEXT("require_connected"),
            TEXT("outlet_faces"),TEXT("springs")}) ||
        !SiteName(Row,TEXT("network"),P.Network) || !SiteName(Row,TEXT("biome"),P.Biome) ||
        !SourceNumber(Row,TEXT("seam_tolerance_cm"),P.Seam) || P.Seam<=0 || !FMath::IsFinite(P.Seam*P.Seam) ||
        !SourceNumber(Row,TEXT("rain_cm_s"),P.Rain) || P.Rain<0 ||
        !SourceNumber(Row,TEXT("infiltration_cm_s"),P.Infiltration) || P.Infiltration<0 ||
        !SourceNumber(Row,TEXT("evaporation_cm_s"),P.Evaporation) || P.Evaporation<0 ||
        !SourceNumber(Row,TEXT("reference_height_cm"),P.DatumZ) ||
        !SourceNumber(Row,TEXT("reference_temperature_c"),P.DatumTemperature) ||
        !SourceNumber(Row,TEXT("thermal_gradient_c_cm"),P.Gradient) ||
        !Row.HasTypedField<EJson::Boolean>(TEXT("require_connected")) ||
        !Row.TryGetBoolField(TEXT("require_connected"),P.RequireConnected))
        return CatchmentError(Error,TEXT("A catchment requires real height-field terrain, a network, biome and explicit climate, loss, seam and connectivity inputs."));
    const int64 Count=2LL*(A.Surface.Columns-1)*(A.Surface.Rows-1);
    const auto ReadFace=[&](const TSharedPtr<FJsonValue>& Value,int32& Face)
    {
        double V=0;
        if (!SourceNumber(Value,V) || V<0 || V>=Count || V>MAX_int32 || V!=FMath::FloorToDouble(V)) return false;
        Face=static_cast<int32>(V); return true;
    };
    const TArray<TSharedPtr<FJsonValue>>* Entries=nullptr;
    if (!Row.TryGetArrayField(TEXT("outlet_faces"),Entries) || !Entries)
        return CatchmentError(Error,TEXT("Declare actual exit faces or an explicit closed catchment."));
    for (const auto& Value:*Entries)
    {
        int32 Face=INDEX_NONE;
        if (!ReadFace(Value,Face) || P.Outlets.Contains(Face))
            return CatchmentError(Error,TEXT("A drainage exit must identify a distinct source face."));
        P.Outlets.Add(Face);
    }
    if (!Row.HasField(TEXT("springs"))) return true;
    if (!Row.TryGetArrayField(TEXT("springs"),Entries) || !Entries)
        return CatchmentError(Error,TEXT("Spring contributions must be face-bound source flows."));
    for (const auto& Value:*Entries)
    {
        const auto Spring=Value && Value->Type==EJson::Object?Value->AsObject():nullptr;
        int32 Face=INDEX_NONE; double Flow=0;
        if (!Spring || !SourceFields(*Spring,{TEXT("face"),TEXT("flow_cm3_s")}) ||
            !ReadFace(Spring->Values.FindRef(TEXT("face")),Face) || P.Springs.Contains(Face) ||
            !SourceNumber(*Spring,TEXT("flow_cm3_s"),Flow) || Flow<=0)
            return CatchmentError(Error,TEXT("A spring needs one exact source face and positive flow."));
        P.Springs.Add(Face,Flow);
    }
    return true;
}
bool CaptureTerrainDependency(const FOGWorldConstructionArchetype& A,const FJsonObject& Row,
    FOGWorldTerrainProfile& P,FString& Error)
{
    if (!SourceFields(Row,{TEXT("ranges"),TEXT("open_outlet"),TEXT("adjacent_biomes"),TEXT("current_width_cm")}))
        return CatchmentError(Error,TEXT("Unknown sampled terrain condition."));
    if (Row.HasField(TEXT("ranges")))
    {
        const TSharedPtr<FJsonObject>* Ranges=nullptr;
        if (!Row.TryGetObjectField(TEXT("ranges"),Ranges) || !Ranges || !*Ranges ||
            !SourceFields(**Ranges,{TEXT("elevation_cm"),TEXT("temperature_c"),TEXT("rain_cm_s"),TEXT("net_rain_cm_s"),
                TEXT("flow_cm3_s"),TEXT("upstream_area_cm2"),TEXT("spill_depth_cm"),TEXT("relief_above_cm"),
                TEXT("relief_below_cm"),TEXT("runoff_temperature_c"),TEXT("outlet_distance_cm")}))
            return CatchmentError(Error,TEXT("Terrain bands must measure actual sampled climate or drainage values."));
        for (const auto& Pair:(*Ranges)->Values)
        {
            const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
            double Min=0,Max=0;
            if (!Pair.Value || !Pair.Value->TryGetArray(Values) || !Values || Values->Num()!=2 ||
                !SourceNumber((*Values)[0],Min) || !SourceNumber((*Values)[1],Max) || Min>Max)
                return CatchmentError(Error,TEXT("Sampled terrain bands require ordered finite inclusive bounds."));
            P.Ranges.Add(Pair.Key,FVector2D(Min,Max));
        }
    }
    if (Row.HasField(TEXT("open_outlet")))
    {
        bool Value=false;
        if (!Row.HasTypedField<EJson::Boolean>(TEXT("open_outlet")) || !Row.TryGetBoolField(TEXT("open_outlet"),Value))
            return CatchmentError(Error,TEXT("Drainage outlet admission must be a boolean."));
        P.OpenOutlet=Value;
    }
    if (Row.HasField(TEXT("adjacent_biomes")))
    {
        const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
        if (!Row.TryGetArrayField(TEXT("adjacent_biomes"),Values) || !Values || Values->IsEmpty())
            return CatchmentError(Error,TEXT("An ecotone requires actual neighboring biome names."));
        for (const auto& Value:*Values)
        {
            FString Name;
            if (!Value || Value->Type!=EJson::String || !Value->TryGetString(Name) || Name.IsEmpty() || Name.TrimStartAndEnd()!=Name || P.AdjacentBiomes.Contains(Name))
                return CatchmentError(Error,TEXT("Adjacent biome references require distinct source names."));
            P.AdjacentBiomes.Add(Name);
        }
    }
    if (Row.HasField(TEXT("current_width_cm")))
    {
        if (!A.bWaterSurface || A.WaterDepthCentimeters<=0 || A.WaterCurrentResponsePerSecond<=0 ||
            !SourceNumber(Row,TEXT("current_width_cm"),P.CurrentWidth) || P.CurrentWidth<=0 ||
            !FMath::IsFinite(P.CurrentWidth*A.WaterDepthCentimeters) || P.CurrentWidth*A.WaterDepthCentimeters<=0)
            return CatchmentError(Error,TEXT("Drainage-driven current needs physical water, depth, width and an authored response."));
        P.WaterDepth=A.WaterDepthCentimeters;
    }
    return true;
}
}

bool OGWorldCatchment::Capture(const FOGWorldConstructionArchetype& A,
    TSharedPtr<const FOGWorldTerrainProfile>& Out,FString& Error)
{
    Out.Reset();
    TSharedPtr<FJsonObject> Properties;
    if (!OGSovereigntyJson::Read(A.PropertiesJson,Properties,Error)) return false;
    const bool Catchment=Properties->HasField(TEXT("catchment_v1"));
    const bool Site=Properties->HasField(TEXT("terrain_dependency_v1"));
    if (!Catchment && !Site) return true;
    const TSharedPtr<FJsonObject>* Row=nullptr;
    if ((Catchment && Site) || !Properties->TryGetObjectField(Catchment?TEXT("catchment_v1"):TEXT("terrain_dependency_v1"),Row) ||
        !Row || !*Row)
        return CatchmentError(Error,TEXT("A constituent must distinguish its landscape source from a dependent site."));
    auto Profile=MakeShared<FOGWorldTerrainProfile>();
    if (Catchment?!CaptureCatchment(A,**Row,*Profile,Error):!CaptureTerrainDependency(A,**Row,*Profile,Error)) return false;
    Out=Profile; return true;
}

bool OGWorldCatchment::Validate(const UOGWorldConstructionDefinition& Definition,FString& Error)
{
    TMap<FName,TSharedPtr<const FOGWorldTerrainProfile>> Profiles;
    for (const auto& Type:Definition.Archetypes)
    {
        TSharedPtr<const FOGWorldTerrainProfile> Profile;
        if (!Capture(Type,Profile,Error)) return false;
        if (Profile) Profiles.Add(Type.Key,Profile);
    }
    if (Profiles.IsEmpty()) return true;
    for (const auto& Layer:Definition.Layers)
    {
        TMap<FString,const FOGWorldTerrainProfile*> Networks;
        for (const auto& Choice:Layer.Choices)
        {
            const auto P=Profiles.FindRef(Choice.Archetype);
            if (!P) continue;
            if (P->IsSurface())
            {
                const auto* Existing=Networks.FindRef(P->Network);
                if (Existing && (Existing->Seam!=P->Seam || Existing->RequireConnected!=P->RequireConnected))
                    return CatchmentError(Error,TEXT("Tiles of one drainage network disagree about seam or connection authority."));
                Networks.Add(P->Network,P.Get()); continue;
            }
            const auto* Parent=Definition.Layers.FindByPredicate([&](const auto& L){return L.Key==Layer.ParentLayer;});
            if (!Parent || (Layer.Placement!=EOGWorldPlacement::ParentHeightFieldAnchors &&
                Layer.Placement!=EOGWorldPlacement::ParentHeightFieldVolume))
                return CatchmentError(Error,TEXT("Terrain-dependent sites must attach to actual parent source triangles."));
            if (!Parent->Choices.ContainsByPredicate([&](const auto& C)
                {const auto Source=Profiles.FindRef(C.Archetype); return Source && Source->IsSurface();}))
                return CatchmentError(Error,TEXT("A terrain-dependent site lacks a parent drainage source."));
        }
    }
    return true;
}
