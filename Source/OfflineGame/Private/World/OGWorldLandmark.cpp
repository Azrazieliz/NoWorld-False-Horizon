#include "OGWorldLandmark.h"
#include "OGSovereigntyJson.h"
#include "OGWorldCatchment.h"
#include "JsonObjectConverter.h"
#include "Misc/SecureHash.h"

bool UOGWorldLandmarkDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    const bool Returning=Approach==EOGWorldLandmarkApproach::ReturnToParent ||
        Approach==EOGWorldLandmarkApproach::ReturnToConstructionRoot;
    const bool Travel=ActionKind==TEXT("traverse");
    if (SiteArchetype.IsNone() || !bRequiresNativeWitness || OriginLocationId.IsValid() ||
        DestinationLocationId.IsValid() || TargetEntityId.IsValid() || !InteractionPivotCm.IsFinite() ||
        InteractionRotation.ContainsNaN() || !ContactHalfExtentCm.IsFinite() || ContactHalfExtentCm.GetMin()<=0 ||
        (!bActivateOnEntry && ActionPrompt.IsEmpty()) || (DeadlineTicks>0 && DeadlineTicks<DurationTicks) ||
        (!Returning && Approach!=EOGWorldLandmarkApproach::AtSite &&
         Approach!=EOGWorldLandmarkApproach::FromParent && Approach!=EOGWorldLandmarkApproach::FromConstructionRoot) ||
        (Returning && !Travel) || (Travel && (Approach==EOGWorldLandmarkApproach::AtSite ||
         !Outcomes.ContainsByPredicate([](const auto& O){ return O.bMoveToDestination; }))))
    { Error=TEXT("Landmarks require a physical site, a real approach, source-local contact and no fixed geographic substitutes."); return false; }
    if (bActivateOnEntry && (ActionKind!=TEXT("exposure") || !Costs.IsEmpty() || AdmissionRequestedIrreversibleLossBps!=0))
    { Error=TEXT("Only passive exposure may start on entry. Paid or deliberate landmark actions require player input."); return false; }
    for (const auto& O:Outcomes)
        if (O.bMoveToDestination && O.State!=TEXT("completed"))
        { Error=TEXT("Only a completed landmark crossing may hand a body to its destination."); return false; }
    return true;
}

namespace OGWorldLandmark
{
using namespace OGSovereigntyJson;
bool Fingerprint(const UOGWorldExplorationDefinition& Definition,FString& Out,FString& Error)
{
    FString Json;
    if (!FJsonObjectConverter::UStructToJsonObjectString(Definition.GetClass(),&Definition,Json,0,0))
    { Error=TEXT("The installed exploration source cannot be retained."); return false; }
    Out=FMD5::HashAnsiString(*Json);
    return true;
}

bool Validate(const FOGWorldConstructionArchetype& Archetype,const FOGDefinitionResolver& Resolve,FString& Error)
{
    TSet<FOGContentId> Actions;
    for (const auto& Ref:Archetype.OperationalDefinitions)
    {
        if (Ref.System!=UOGWorldExplorationDefinition::SystemId()) continue;
        const auto* D=Cast<UOGWorldLandmarkDefinition>(Resolve(Ref.System,Ref.Id));
        if (!D) continue; // Authored, fixed-location exploration remains separate.
        if (!D->ValidateDefinition(Error)) return false;
        if (D->DefinitionId!=Ref.Id || D->SiteArchetype!=Archetype.Key || Actions.Contains(Ref.Id) ||
            !Archetype.bPhysicallyAccessible || Archetype.EcologyDefinitionId.IsValid() ||
            (Archetype.Mesh.IsNull() && Archetype.Surface.Topology==EOGWorldSurfaceTopology::None))
        { Error=TEXT("Each landmark verb must name this exact, accessible, stationary physical constituent once."); return false; }
        Actions.Add(Ref.Id);
    }
    return true;
}

bool Capture(const UOGWorldConstructionDefinition& Definition,TMap<FName,TSharedPtr<FJsonObject>>& Actions,FString& Error)
{
    Actions.Reset();
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Library) { Error=TEXT("Construction requires its installed operational definitions."); return false; }
    const FOGDefinitionResolver Resolve=[Library](FName System,const FOGContentId& Id){return Library->Resolve(System,Id);};
    for (const auto& Archetype:Definition.Archetypes)
    {
        if (!Validate(Archetype,Resolve,Error)) return false;
        for (const auto& Ref:Archetype.OperationalDefinitions)
        {
            if (Ref.System!=UOGWorldExplorationDefinition::SystemId()) continue;
            const auto* D=Cast<UOGWorldLandmarkDefinition>(Resolve(Ref.System,Ref.Id));
            if (!D) continue;
            FString Hash;
            if (!Fingerprint(*D,Hash,Error)) return false;
            auto& Bucket=Actions.FindOrAdd(Archetype.Key);
            if (!Bucket) Bucket=MakeShared<FJsonObject>();
            Bucket->SetStringField(Ref.Id.ToString(),Hash);
        }
    }
    return true;
}

void Retain(const TMap<FName,TSharedPtr<FJsonObject>>& Actions,const FOGConstructedWorldNode& Node,
    const FOGEntityId& Anchor,const TSharedPtr<FJsonObject>& Site)
{
    // Archetype costs are independent of the number of instances. Keep
    // compact references on the existing site, not another event registry.
    const auto* Entries=Actions.Find(Node.Archetype);
    if (!Entries) return;
    Site->SetObjectField(TEXT("landmark_actions_v1"),*Entries);
    Site->SetStringField(TEXT("landmark_parent_id"),Node.ParentLocationId.ToString());
    Site->SetStringField(TEXT("landmark_anchor_id"),Anchor.ToString());
}

bool ReadBinding(IOGWorldStore& Store,const UOGWorldLandmarkDefinition& D,
    const FOGEntityId& Site,int64 Tick,FOGLandmarkBinding& Out,FString& Error)
{
    Out={};
    bool Found=false;
    TSharedPtr<FJsonObject> Record;
    if (!Site.IsValid() || Tick<0 ||
        !Load(Store,StableId(TEXT("constructed_site"),Site.ToString()),TEXT("constructed_site"),Found,Record,Error)) return false;
    FString Archetype,Retained,Current;
    const TSharedPtr<FJsonObject>* Actions=nullptr;
    if (!Found || !Id(Record,TEXT("location_id"),Out.Site) || Out.Site!=Site ||
        !Id(Record,TEXT("construction_id"),Out.Construction) || !Id(Record,TEXT("receipt_id"),Out.Receipt) ||
        Out.Receipt!=StableId(TEXT("world_construction_receipt"),Out.Construction.ToString()) ||
        !Id(Record,TEXT("landmark_parent_id"),Out.Parent) || !Id(Record,TEXT("landmark_anchor_id"),Out.Anchor) ||
        Out.Site==Out.Anchor || Out.Site==Out.Parent ||
        !Record->TryGetStringField(TEXT("archetype"),Archetype) || FName(*Archetype)!=D.SiteArchetype ||
        !Record->TryGetObjectField(TEXT("landmark_actions_v1"),Actions) || !Actions || !*Actions ||
        !(*Actions)->TryGetStringField(D.DefinitionId.ToString(),Retained) ||
        !Fingerprint(D,Current,Error) || Current!=Retained)
    { if (Error.IsEmpty()) Error=TEXT("The actual constructed site does not retain this exact landmark action."); return false; }
    FName Type; FOGEntityId Primary; int64 Built=-1;
    if (!Store.TryReadWorldEventIdentity(Out.Receipt,Found,Type,Primary,Built,Error)) return false;
    if (!Found || Type!=TEXT("world.construction_completed") || Primary!=Out.Construction || Built>Tick)
    { Error=TEXT("The landmark is missing its committed construction."); return false; }
    // The full atlas is validated on native publication. Thereafter the
    // existing site and actual parent chain are the small local witnesses.
    FOGEntityId Cursor=Site;
    TSet<FOGEntityId> Visited;
    Out.bSupported=true;
    while (true)
    {
        FOGLocationRecord Location;
        if (!Store.TryReadLocation(Cursor,Found,Location,Error)) return false;
        if (!Found || Visited.Contains(Cursor) || Location.LocationId!=Cursor ||
            Location.CreatedWorldTick>Built || Location.LatestGeometryWorldTick>Tick ||
            (Cursor==Site && (Location.ParentLocationId!=Out.Parent || Location.CreatedWorldTick!=Built)))
        { Error=TEXT("The retained landmark does not belong to this current construction path."); return false; }
        const bool ViaParent=D.Approach==EOGWorldLandmarkApproach::FromParent || D.Approach==EOGWorldLandmarkApproach::ReturnToParent;
        const bool ViaRoot=D.Approach==EOGWorldLandmarkApproach::FromConstructionRoot || D.Approach==EOGWorldLandmarkApproach::ReturnToConstructionRoot;
        if (Cursor==Site || (ViaRoot && Cursor==Out.Anchor) || (ViaParent && Cursor==Out.Parent))
            Out.bSupported&=Location.bPhysicallyAccessible;
        if (Cursor==Out.Anchor) break;
        Visited.Add(Cursor); Cursor=Location.ParentLocationId;
        if (!Cursor.IsValid()) { Error=TEXT("The landmark has lost its construction root."); return false; }
    }
    Out.Origin=Site; Out.Destination=Site;
    switch (D.Approach)
    {
    case EOGWorldLandmarkApproach::AtSite: break;
    case EOGWorldLandmarkApproach::FromParent: Out.Origin=Out.Parent; break;
    case EOGWorldLandmarkApproach::FromConstructionRoot: Out.Origin=Out.Anchor; break;
    case EOGWorldLandmarkApproach::ReturnToParent: Out.Destination=Out.Parent; break;
    case EOGWorldLandmarkApproach::ReturnToConstructionRoot: Out.Destination=Out.Anchor; break;
    default: Error=TEXT("Unrecognized landmark approach."); return false;
    }
    FOGWorldSiteGround Ground; FOGSiteEnvironment Environment;
    if (!FOGWorldSurfaceService::ReadGround(Store,Out.Construction,Site,Tick,Ground,Error) ||
        !OGWorldCatchment::ReadSite(Store,Site,Tick,Environment,Error)) return false;
    Out.Ground=Ground.Receipt; Out.Environment=Environment.Epoch;
    Out.bSupported&=Ground.CanRealize();
    return true;
}

bool Same(const FOGLandmarkBinding& A,const FOGLandmarkBinding& B)
{
    return A.Site==B.Site && A.Construction==B.Construction && A.Receipt==B.Receipt &&
        A.Origin==B.Origin && A.Destination==B.Destination && A.Parent==B.Parent && A.Anchor==B.Anchor &&
        A.Ground==B.Ground && A.Environment==B.Environment && A.bSupported==B.bSupported;
}

void Attach(const FOGLandmarkBinding& Binding,const TSharedPtr<FJsonObject>& State)
{
    State->SetStringField(TEXT("landmark_location_id"),Binding.Site.ToString());
    State->SetStringField(TEXT("landmark_construction_id"),Binding.Construction.ToString());
    State->SetStringField(TEXT("landmark_receipt_id"),Binding.Receipt.ToString());
    State->SetStringField(TEXT("landmark_origin_id"),Binding.Origin.ToString());
    State->SetStringField(TEXT("landmark_destination_id"),Binding.Destination.ToString());
    if (Binding.Ground.IsValid()) State->SetStringField(TEXT("landmark_ground_id"),Binding.Ground.ToString());
    if (Binding.Environment.IsValid()) State->SetStringField(TEXT("landmark_environment_id"),Binding.Environment.ToString());
}

bool Matches(const FOGLandmarkBinding& Binding,const TSharedPtr<FJsonObject>& State)
{
    FOGEntityId Actual;
    return Id(State,TEXT("landmark_location_id"),Actual) && Actual==Binding.Site &&
        Id(State,TEXT("landmark_construction_id"),Actual) && Actual==Binding.Construction &&
        Id(State,TEXT("landmark_receipt_id"),Actual) && Actual==Binding.Receipt &&
        Id(State,TEXT("landmark_origin_id"),Actual) && Actual==Binding.Origin &&
        Id(State,TEXT("landmark_destination_id"),Actual) && Actual==Binding.Destination &&
        Id(State,TEXT("landmark_ground_id"),Actual,false) && Actual==Binding.Ground &&
        Id(State,TEXT("landmark_environment_id"),Actual,false) && Actual==Binding.Environment;
}
}
