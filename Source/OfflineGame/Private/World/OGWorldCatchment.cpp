#include "OGWorldCatchment.h"
#include "OGSovereigntyJson.h"
#include <cmath>

namespace OGDrainage
{
struct FTile
{
    FOGEntityId Location;
    TSharedPtr<const FOGWorldTerrainProfile> Source;
    int32 Columns=0,Rows=0;
    FVector2D Cell=FVector2D::ZeroVector;
    TArray<int32> Faces;
};
struct FCell
{
    int32 Tile=INDEX_NONE,Face=INDEX_NONE;
    FVector Center=FVector::ZeroVector;
    TArray<int32,TInlineAllocator<3>> Neighbors;
    int32 Down=INDEX_NONE,Terminal=INDEX_NONE,Pool=INDEX_NONE;
    double Level=TNumericLimits<double>::Max(),Distance=0;
    double Area=0,Temperature=0,Flow=0,FlowTemperature=0,Loss=0;
    bool Final=false,Open=false;
};
struct FEdge
{
    FVector Start,End;
    int32 Face=INDEX_NONE;
    bool Matched=false;
};
struct FBucket
{
    int64 X=0,Y=0,Z=0;
    bool operator==(const FBucket& Other) const {return X==Other.X && Y==Other.Y && Z==Other.Z;}
    friend uint32 GetTypeHash(const FBucket& Key)
    {return HashCombine(HashCombine(::GetTypeHash(Key.X),::GetTypeHash(Key.Y)),::GetTypeHash(Key.Z));}
};
struct FNetwork
{
    double Tolerance=0;
    bool RequireConnected=false;
    TArray<FEdge> Edges;
    TMap<FBucket,TArray<int32>> Index;
    TArray<int32> Wide;
    TArray<int32> Tiles;

    bool Bucket(const FVector& Point,FBucket& Out) const
    {
        const auto V=Point/(Tolerance*2.);
        // Only the acceleration structure has a representability boundary.
        // Fall back to the same Euclidean test for extreme source positions.
        if (V.ContainsNaN() || V.GetAbsMax()>281474976710656.) return false;
        Out={int64(std::floor(V.X)),int64(std::floor(V.Y)),int64(std::floor(V.Z))}; return true;
    }
};
struct FFrontier
{
    int32 Cell;
    double Level,Distance;
};
bool Priority(const FFrontier& A,const FFrontier& B)
{
    if (A.Level!=B.Level) return A.Level<B.Level;
    if (A.Distance!=B.Distance) return A.Distance<B.Distance;
    return A.Cell<B.Cell;
}
bool Fail(FString& Error,const TCHAR* Message) {Error=Message; return false;}
bool Cancelled(const FThreadSafeBool* Cancellation,FString& Error)
{
    if (!Cancellation || !*Cancellation) return false;
    Error=TEXT("Terrain drainage calculation was cancelled."); return true;
}
}

struct FOGWorldDrainageGraph
{
    TArray<OGDrainage::FTile> Tiles;
    TArray<OGDrainage::FCell> Cells;
    TMap<FOGEntityId,int32> ByLocation;
};

namespace OGDrainage
{
bool Join(TArray<FCell>& Cells,int32 A,int32 B,FString& Error)
{
    if (A==INDEX_NONE || B==INDEX_NONE) return true;
    if (A==B || Cells[A].Neighbors.Num()>=3 || Cells[B].Neighbors.Num()>=3 || Cells[A].Neighbors.Contains(B))
        return Fail(Error,TEXT("A source face has ambiguous or nonmanifold drainage neighbors."));
    Cells[A].Neighbors.Add(B); Cells[B].Neighbors.Add(A); return true;
}

// Only real boundary edges with both endpoints coincident and opposing
// winding join tiles. Proximity to a center, a common tag, or touching one
// vertex never jumps a missing bridge, a ravine or a vertically stacked site.
bool Seam(FNetwork& Network,TArray<FCell>& Cells,int32 Cell,const FVector& A,const FVector& B,FString& Error)
{
    if (Cell==INDEX_NONE) return true;
    int32 Match=INDEX_NONE;
    const auto Check=[&](int32 Index)
    {
        const auto& Edge=Network.Edges[Index];
        if (Cells[Edge.Face].Tile==Cells[Cell].Tile ||
            FVector::Dist(Edge.Start,B)>Network.Tolerance || FVector::Dist(Edge.End,A)>Network.Tolerance) return true;
        if (Match!=INDEX_NONE || Edge.Matched)
            return Fail(Error,TEXT("A catchment edge matches multiple tiles; the source seam is ambiguous."));
        Match=Index; return true;
    };
    FBucket Key;
    if (Network.Bucket(B,Key))
    {
        for (int32 Index:Network.Wide) if (!Check(Index)) return false;
        for (int32 X=-2;X<=2;++X) for (int32 Y=-2;Y<=2;++Y) for (int32 Z=-2;Z<=2;++Z)
            if (const auto* List=Network.Index.Find({Key.X+X,Key.Y+Y,Key.Z+Z}))
                for (int32 Index:*List) if (!Check(Index)) return false;
    }
    else for (int32 I=0;I<Network.Edges.Num();++I) if (!Check(I)) return false;
    if (Match!=INDEX_NONE)
    {
        auto& Edge=Network.Edges[Match];
        if (!Join(Cells,Edge.Face,Cell,Error)) return false;
        Edge.Matched=true;
    }
    const int32 Index=Network.Edges.Add({A,B,Cell,Match!=INDEX_NONE});
    if (Network.Bucket(A,Key)) Network.Index.FindOrAdd(Key).Add(Index); else Network.Wide.Add(Index);
    return true;
}

bool AddTile(FOGWorldDrainageGraph& Graph,FNetwork& Network,const FOGConstructedWorldNode& Node,
    const FOGWorldConstructionPlanningArchetype& Type,int64 Seed,const FOGWorldTerrainRevision* Revision,
    FString& Error,const FThreadSafeBool* Cancellation)
{
    const auto& D=Type.Surface;
    const auto& P=*Type.Terrain;
    if (D.Topology!=EOGWorldSurfaceTopology::HeightField || D.Columns<2 || D.Rows<2 ||
        !Node.RootLocalTransform.GetUnitAxis(EAxis::Z).Equals(FVector::UpVector) ||
        Graph.ByLocation.Contains(Node.LocationId))
        return Fail(Error,TEXT("Catchment terrain requires distinct upward-aligned height-field Locations."));
    const int32 TileIndex=Graph.Tiles.AddDefaulted();
    auto& Tile=Graph.Tiles[TileIndex];
    Tile.Location=Node.LocationId; Tile.Source=Type.Terrain;
    Tile.Columns=D.Columns; Tile.Rows=D.Rows; Tile.Cell=D.CellSizeCentimeters;
    Graph.ByLocation.Add(Node.LocationId,TileIndex);
    Network.Tiles.Add(TileIndex); Network.Tolerance=P.Seam; Network.RequireConnected=P.RequireConnected;
    if (Revision && !Revision->Supported) return true;

    FOGWorldSurfaceGeometry Geometry;
    if (!FOGWorldSurfaceBuilder::Build(D,Seed,Node.RootLocalTransform,Geometry,Error,Cancellation) ||
        (Revision && !Revision->Patches.IsEmpty() &&
            !FOGWorldSurfaceBuilder::Apply(Revision->Patches,Geometry,Error,Cancellation))) return false;
    if (Geometry.FacePresent.Num()>MAX_int32-Graph.Cells.Num())
        return Fail(Error,TEXT("A drainage layer exceeds native addressability; partition the source into regions."));
    Tile.Faces.Init(INDEX_NONE,Geometry.FacePresent.Num());
    const auto Offset=Revision?Revision->RootOffset:FVector::ZeroVector;
    for (auto& V:Geometry.Vertices)
    {
        V=Node.RootLocalTransform.TransformPosition(V)+Offset;
        if (V.ContainsNaN()) return Fail(Error,TEXT("A catchment vertex exceeds the native physical frame."));
    }
    const int32 Width=D.Columns-1,Height=D.Rows-1;
    for (int32 Face=0;Face<Tile.Faces.Num();++Face)
    {
        if (Cancelled(Cancellation,Error)) return false;
        if (!Geometry.FacePresent[Face]) continue;
        const auto& A=Geometry.Vertices[Geometry.Indices[3*Face]];
        const auto& B=Geometry.Vertices[Geometry.Indices[3*Face+1]];
        const auto& C=Geometry.Vertices[Geometry.Indices[3*Face+2]];
        const double Area=FVector::CrossProduct(B-A,C-A).Z*0.5;
        if (!FMath::IsFinite(Area)) return Fail(Error,TEXT("A catchment has unrepresentable physical area."));
        if (Area<=0) continue; // no upward collection from a folded or vertical triangle
        const int32 Id=Graph.Cells.AddDefaulted();
        auto& Cell=Graph.Cells[Id];
        Tile.Faces[Face]=Id; Cell.Tile=TileIndex; Cell.Face=Face;
        Cell.Center=A+(B-A)/3.+(C-A)/3.;
        Cell.Temperature=P.DatumTemperature+(Cell.Center.Z-P.DatumZ)*P.Gradient;
        Cell.Area=Area;
        Cell.Flow=P.Rain*Area+P.Springs.FindRef(Face); Cell.FlowTemperature=Cell.Temperature;
        Cell.Loss=(P.Infiltration+P.Evaporation)*Area;
        if (Cell.Center.ContainsNaN() || !FMath::IsFinite(Cell.Flow) || !FMath::IsFinite(Cell.Loss) ||
            !FMath::IsFinite(Cell.Temperature))
            return Fail(Error,TEXT("Terrain climate or discharge cannot be represented in the source frame."));
        // Native height-field source winding is A,B,C then B,D,C. Internal
        // links use that exact topology, not a diagonal guessed from height.
        const int32 X=(Face/2)%Width,Y=(Face/2)/Width;
        if (!(Face&1))
        {
            if (Y>0) { if (!Join(Graph.Cells,Id,Tile.Faces[Face-2*Width+1],Error)) return false; }
            else if (!Seam(Network,Graph.Cells,Id,A,B,Error)) return false;
            if (X>0) { if (!Join(Graph.Cells,Id,Tile.Faces[Face-1],Error)) return false; }
            else if (!Seam(Network,Graph.Cells,Id,C,A,Error)) return false;
        }
        else
        {
            if (!Join(Graph.Cells,Id,Tile.Faces[Face-1],Error)) return false;
            if (X==Width-1 && !Seam(Network,Graph.Cells,Id,A,B,Error)) return false;
            if (Y==Height-1 && !Seam(Network,Graph.Cells,Id,B,C,Error)) return false;
        }
    }
    return true;
}

bool ValidateConnections(const FOGWorldDrainageGraph& Graph,const FNetwork& Network,FString& Error,
    const FThreadSafeBool* Cancellation)
{
    if (!Network.RequireConnected || Network.Tiles.IsEmpty()) return true;
    const auto& First=Graph.Tiles[Network.Tiles[0]];
    const auto* Start=First.Faces.FindByPredicate([](int32 I){return I!=INDEX_NONE;});
    if (!Start) return Fail(Error,TEXT("A required catchment network has no receiving surface."));
    TArray<int32> Pending={*Start}; TSet<int32> Seen; Seen.Add(*Start);
    for (int32 I=0;I<Pending.Num();++I)
    {
        if (Cancelled(Cancellation,Error)) return false;
        for (int32 Next:Graph.Cells[Pending[I]].Neighbors)
            if (!Seen.Contains(Next)) {Seen.Add(Next); Pending.Add(Next);}
    }
    for (int32 T:Network.Tiles)
        for (int32 I:Graph.Tiles[T].Faces)
            if (I==INDEX_NONE || !Seen.Contains(I))
                return Fail(Error,TEXT("Required landscape tiles do not share a continuous terrain network."));
    return true;
}

// Minimum-spill priority flood from declared exits. Lower spill, then shorter
// physical route, then stable source order win. Draining only into a settled
// cell keeps flats acyclic. A broken or deliberately closed basin instead
// drains strictly downhill to its own sinks, never to an invented external sea.
bool Drain(FOGWorldDrainageGraph& Graph,FString& Error,const FThreadSafeBool* Cancellation)
{
    auto& Cells=Graph.Cells;
    TArray<int32> Order,Closed;
    TArray<FFrontier> Heap;
    for (int32 I=0;I<Cells.Num();++I)
    {
        auto& Cell=Cells[I];
        if (!Graph.Tiles[Cell.Tile].Source->Outlets.Contains(Cell.Face)) continue;
        Cell.Open=true; Cell.Level=Cell.Center.Z; Cell.Terminal=I;
        Heap.HeapPush(FFrontier{I,Cell.Level,0},Priority);
    }
    while (!Heap.IsEmpty())
    {
        if (Cancelled(Cancellation,Error)) return false;
        FFrontier Front;
        Heap.HeapPop(Front,Priority,EAllowShrinking::No);
        auto& Current=Cells[Front.Cell];
        if (Current.Final || Current.Level!=Front.Level || Current.Distance!=Front.Distance) continue;
        Current.Final=true; Order.Add(Front.Cell);
        for (int32 Index:Current.Neighbors)
        {
            auto& Other=Cells[Index];
            if (Other.Final) continue;
            const double Level=FMath::Max(Current.Level,Other.Center.Z);
            const double Distance=Current.Distance+FVector::Dist(Current.Center,Other.Center);
            if (!FMath::IsFinite(Distance)) return Fail(Error,TEXT("Catchment path exceeds native distance representation."));
            if (Other.Open && (Level>Other.Level || (Level==Other.Level && Distance>=Other.Distance))) continue;
            Other.Level=Level; Other.Distance=Distance; Other.Down=Front.Cell;
            Other.Open=true; Other.Terminal=Current.Terminal;
            Heap.HeapPush(FFrontier{Index,Level,Distance},Priority);
        }
    }
    for (int32 I=0;I<Cells.Num();++I) if (!Cells[I].Open) Closed.Add(I);
    Closed.Sort([&](int32 A,int32 B)
    { return Cells[A].Center.Z!=Cells[B].Center.Z?Cells[A].Center.Z<Cells[B].Center.Z:A<B; });
    for (int32 Index:Closed)
    {
        if (Cancelled(Cancellation,Error)) return false;
        auto& Current=Cells[Index]; Current.Level=Current.Center.Z; Current.Terminal=Index;
        double Best=0;
        for (int32 Adjacent:Current.Neighbors)
        {
            const auto& Other=Cells[Adjacent];
            if (Other.Center.Z>=Current.Center.Z) continue;
            const double Distance=FVector::Dist(Current.Center,Other.Center);
            const double Slope=(Current.Center.Z-Other.Center.Z)/Distance;
            if (!FMath::IsFinite(Distance) || !FMath::IsFinite(Slope)) return Fail(Error,TEXT("Invalid closed-basin drainage edge."));
            if (Slope<Best || (Slope==Best && Current.Down!=INDEX_NONE && Adjacent>=Current.Down)) continue;
            Best=Slope; Current.Down=Adjacent; Current.Terminal=Other.Terminal; Current.Distance=Other.Distance+Distance;
        }
        if (!FMath::IsFinite(Current.Distance)) return Fail(Error,TEXT("Closed drainage path cannot be represented."));
        Order.Add(Index);
    }
    for (int32 I=Order.Num()-1;I>=0;--I)
    {
        if (Cancelled(Cancellation,Error)) return false;
        auto& Cell=Cells[Order[I]];
        Cell.Flow=FMath::Max(0.,Cell.Flow-Cell.Loss);
        if (Cell.Down==INDEX_NONE) continue;
        auto& Next=Cells[Cell.Down];
        Next.Area+=Cell.Area;
        const double Flow=Next.Flow+Cell.Flow;
        if (!FMath::IsFinite(Flow) || !FMath::IsFinite(Next.Area)) return Fail(Error,TEXT("Catchment flow or area overflow."));
        if (Cell.Flow>0) Next.FlowTemperature=Next.FlowTemperature*(Next.Flow/Flow)+Cell.FlowTemperature*(Cell.Flow/Flow);
        if (!FMath::IsFinite(Next.FlowTemperature)) return Fail(Error,TEXT("Catchment thermal mixing overflow."));
        Next.Flow=Flow;
    }
    // A connected depression is a terrain fact. It is not by itself a
    // physical lake: water queries still need a real admitted water surface.
    TArray<int32> Queue;
    for (int32 I=0;I<Cells.Num();++I)
    {
        auto& Cell=Cells[I];
        if (Cell.Pool!=INDEX_NONE || Cell.Level<=Cell.Center.Z) continue;
        Queue.Reset(); Cell.Pool=I; Queue.Add(I);
        for (int32 J=0;J<Queue.Num();++J)
        {
            if (Cancelled(Cancellation,Error)) return false;
            for (int32 Next:Cells[Queue[J]].Neighbors)
            {
                auto& Adjacent=Cells[Next];
                if (Adjacent.Pool==INDEX_NONE && Adjacent.Level==Cell.Level && Adjacent.Level>Adjacent.Center.Z)
                { Adjacent.Pool=I; Queue.Add(Next); }
            }
        }
    }
    return true;
}
}

bool OGWorldCatchment::Solve(const FOGWorldConstructionPlanInput& Input,const TArray<FOGConstructedWorldNode>& Nodes,
    FName Layer,const TMap<FOGEntityId,FOGWorldTerrainRevision>* Revisions,
    TSharedPtr<const FOGWorldDrainageGraph>& Out,FString& Error,const FThreadSafeBool* Cancellation)
{
    Out.Reset();
    auto Graph=MakeShared<FOGWorldDrainageGraph>();
    TMap<FString,OGDrainage::FNetwork> Networks;
    for (const auto& Node:Nodes) if (Node.Layer==Layer && (!Revisions || Revisions->Contains(Node.LocationId)))
    {
        if (OGDrainage::Cancelled(Cancellation,Error)) return false;
        const auto* Type=Input.Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
        if (!Type) return OGDrainage::Fail(Error,TEXT("The landscape lost its original terrain profile."));
        if (!Type->Terrain || !Type->Terrain->IsSurface()) continue;
        auto& Network=Networks.FindOrAdd(Type->Terrain->Network);
        if (!OGDrainage::AddTile(*Graph,Network,Node,*Type,Input.Request.Seed,
            Revisions?Revisions->Find(Node.LocationId):nullptr,Error,Cancellation)) return false;
    }
    // A source must satisfy its declared integrity at publication. A later
    // destructive event is allowed to break that network and strand sites.
    if (!Revisions) for (const auto& Pair:Networks)
        if (!OGDrainage::ValidateConnections(*Graph,Pair.Value,Error,Cancellation)) return false;
    Networks.Reset();
    if (!OGDrainage::Drain(*Graph,Error,Cancellation)) return false;
    Out=Graph; return true;
}

bool OGWorldCatchment::Sample(const FOGWorldDrainageGraph& Graph,const FOGEntityId& Parent,
    const FVector2D& Position,const FOGWorldTerrainProfile& Profile,
    FString& Observation,bool& Suitable,FString& Error)
{
    Observation.Reset(); Suitable=false;
    const auto* TileIndex=Graph.ByLocation.Find(Parent);
    if (!TileIndex || Profile.IsSurface())
        return OGDrainage::Fail(Error,TEXT("Terrain observation needs its actual parent catchment and child profile."));
    const auto& Tile=Graph.Tiles[*TileIndex];
    const auto& Source=*Tile.Source;
    const double X=Position.X/Tile.Cell.X,Y=Position.Y/Tile.Cell.Y;
    if (!FMath::IsFinite(X) || !FMath::IsFinite(Y) || X<0 || Y<0 || X>Tile.Columns-1 || Y>Tile.Rows-1)
        return OGDrainage::Fail(Error,TEXT("The requested drainage observation lies outside its source tile."));
    const int32 IX=FMath::Min(int32(X),Tile.Columns-2),IY=FMath::Min(int32(Y),Tile.Rows-2);
    const int32 Face=2*(IY*(Tile.Columns-1)+IX)+((X-IX)+(Y-IY)<=1.?0:1);
    auto Facts=MakeShared<FJsonObject>();
    Facts->SetStringField(TEXT("terrain_location_id"),Parent.ToString());
    Facts->SetStringField(TEXT("network"),Source.Network);
    Facts->SetStringField(TEXT("biome"),Source.Biome);
    Facts->SetNumberField(TEXT("source_face"),Face);
    const int32 Index=Tile.Faces.IsValidIndex(Face)?Tile.Faces[Face]:INDEX_NONE;
    Facts->SetBoolField(TEXT("surface_present"),Index!=INDEX_NONE);
    if (Index==INDEX_NONE)
    {
        Facts->SetBoolField(TEXT("suitable"),false);
        Observation=OGSovereigntyJson::Write(Facts); return true;
    }
    const auto& Cell=Graph.Cells[Index];
    const auto At=[&](int32 I)
    {
        const auto& Target=Graph.Cells[I];
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("location_id"),Graph.Tiles[Target.Tile].Location.ToString());
        Row->SetNumberField(TEXT("source_face"),Target.Face); return Row;
    };
    Facts->SetObjectField(TEXT("terminal"),At(Cell.Terminal));
    if (Cell.Pool!=INDEX_NONE) Facts->SetObjectField(TEXT("depression"),At(Cell.Pool));
    if (Cell.Down!=INDEX_NONE) Facts->SetObjectField(TEXT("downstream"),At(Cell.Down));
    Facts->SetBoolField(TEXT("open_outlet"),Cell.Open);
    TArray<FString> Adjacent;
    double Above=0,Below=0;
    for (int32 Neighbor:Cell.Neighbors)
    {
        const auto& Other=Graph.Cells[Neighbor];
        Above=FMath::Max(Above,Other.Center.Z-Cell.Center.Z);
        Below=FMath::Max(Below,Cell.Center.Z-Other.Center.Z);
        const auto& Biome=Graph.Tiles[Other.Tile].Source->Biome;
        if (Biome!=Source.Biome) Adjacent.AddUnique(Biome);
    }
    Adjacent.Sort();
    TArray<TSharedPtr<FJsonValue>> Boundaries;
    for (const auto& Biome:Adjacent) Boundaries.Add(MakeShared<FJsonValueString>(Biome));
    Facts->SetArrayField(TEXT("adjacent_biomes"),Boundaries);
    if (!FMath::IsFinite(Above) || !FMath::IsFinite(Below) || !FMath::IsFinite(Cell.Level-Cell.Center.Z) ||
        !FMath::IsFinite(Source.Rain-Source.Infiltration-Source.Evaporation))
        return OGDrainage::Fail(Error,TEXT("Terrain observation exceeds native numeric representation."));
    Facts->SetNumberField(TEXT("elevation_cm"),Cell.Center.Z);
    Facts->SetNumberField(TEXT("temperature_c"),Cell.Temperature);
    Facts->SetNumberField(TEXT("rain_cm_s"),Source.Rain);
    Facts->SetNumberField(TEXT("net_rain_cm_s"),Source.Rain-Source.Infiltration-Source.Evaporation);
    Facts->SetNumberField(TEXT("flow_cm3_s"),Cell.Flow);
    Facts->SetNumberField(TEXT("upstream_area_cm2"),Cell.Area);
    Facts->SetNumberField(TEXT("spill_depth_cm"),Cell.Level-Cell.Center.Z);
    Facts->SetNumberField(TEXT("relief_above_cm"),Above);
    Facts->SetNumberField(TEXT("relief_below_cm"),Below);
    if (Cell.Flow>0) Facts->SetNumberField(TEXT("runoff_temperature_c"),Cell.FlowTemperature);
    if (Cell.Open) Facts->SetNumberField(TEXT("outlet_distance_cm"),Cell.Distance);
    Suitable=!Profile.OpenOutlet.IsSet() || Profile.OpenOutlet.GetValue()==Cell.Open;
    for (const auto& Name:Profile.AdjacentBiomes) if (!Adjacent.Contains(Name)) Suitable=false;
    for (const auto& Range:Profile.Ranges)
    {
        double V=0;
        if (!Facts->TryGetNumberField(Range.Key,V) || V<Range.Value.X || V>Range.Value.Y) Suitable=false;
    }
    Facts->SetBoolField(TEXT("suitable"),Suitable);
    if (Profile.CurrentWidth>0)
    {
        FVector Current=FVector::ZeroVector;
        if (Cell.Down!=INDEX_NONE && Cell.Flow>0)
        {
            const FVector Offset=Graph.Cells[Cell.Down].Center-Cell.Center;
            const double Horizontal=FVector2D(Offset.X,Offset.Y).Size();
            if (Horizontal>0)
                Current=(FVector(Offset.X,Offset.Y,0.)/Horizontal)*(Cell.Flow/(Profile.CurrentWidth*Profile.WaterDepth));
        }
        if (Current.ContainsNaN()) return OGDrainage::Fail(Error,TEXT("Catchment water current is not representable."));
        Facts->SetStringField(TEXT("current_root_x_cm_s"),FString::Printf(TEXT("%.17g"),Current.X));
        Facts->SetStringField(TEXT("current_root_y_cm_s"),FString::Printf(TEXT("%.17g"),Current.Y));
    }
    Observation=OGSovereigntyJson::Write(Facts);
    return true;
}
