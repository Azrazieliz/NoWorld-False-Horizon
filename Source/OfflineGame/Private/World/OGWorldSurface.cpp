#include "World/OGWorldSurface.h"
#include <cmath>

namespace
{
bool Fail(FString& Error,const TCHAR* Detail) { Error=Detail; return false; }
bool Cancelled(const FThreadSafeBool* Flag,FString& Error)
{ if (Flag && static_cast<bool>(*Flag)) { Error=TEXT("Native surface construction was cancelled."); return true; } return false; }
bool Finite(const FVector2D& Value) { return FMath::IsFinite(Value.X) && FMath::IsFinite(Value.Y); }
uint64 Mix(uint64 Value)
{
    Value^=Value>>30; Value*=0xbf58476d1ce4e5b9ull;
    Value^=Value>>27; Value*=0x94d049bb133111ebull;
    return Value^(Value>>31);
}
double Lattice(int64 X,int64 Y,uint64 Seed)
{
    const uint64 Bits=Mix(Mix(static_cast<uint64>(X))^Mix(static_cast<uint64>(Y)+0x9e3779b97f4a7c15ull)^Mix(Seed));
    return static_cast<double>(Bits>>11)*(1.0/9007199254740992.0)*2.0-1.0;
}
double Smooth(double T) { return T*T*T*(T*(T*6.0-15.0)+10.0); }
bool Sample(const FOGWorldSurfaceDefinition& D,int64 Seed,const FVector& RootPosition,double& Height)
{
    Height=D.BaseElevationCentimeters;
    for (const auto& Band:D.HeightBands)
    {
        const double X=RootPosition.X/Band.WavelengthCentimeters,Y=RootPosition.Y/Band.WavelengthCentimeters;
        // Adjacent lattice coordinates must remain exactly representable.
        // Larger Worlds use local regions, not a gameplay size limit.
        constexpr double ExactLattice=4503599627370496.0;
        if (!FMath::IsFinite(X) || !FMath::IsFinite(Y) || FMath::Abs(X)>=ExactLattice || FMath::Abs(Y)>=ExactLattice) return false;
        const int64 IX=static_cast<int64>(std::floor(X)),IY=static_cast<int64>(std::floor(Y));
        const double TX=Smooth(X-IX),TY=Smooth(Y-IY);
        const uint64 S=static_cast<uint64>(Seed)^Mix(static_cast<uint64>(Band.SeedOffset));
        const double A=FMath::Lerp(Lattice(IX,IY,S),Lattice(IX+1,IY,S),TX);
        const double B=FMath::Lerp(Lattice(IX,IY+1,S),Lattice(IX+1,IY+1,S),TX);
        Height+=FMath::Lerp(A,B,TY)*Band.AmplitudeCentimeters;
    }
    const FVector2D P(RootPosition.X,RootPosition.Y);
    for (const auto& Path:D.ElevationPaths)
    {
        double Best=MAX_dbl,Target=0;
        for (int32 I=1;I<Path.Points.Num();++I)
        {
            const auto& A=Path.Points[I-1]; const auto& B=Path.Points[I];
            const FVector2D Start(A.X,A.Y),Delta(B.X-A.X,B.Y-A.Y);
            const double T=FMath::Clamp(FVector2D::DotProduct(P-Start,Delta)/Delta.SizeSquared(),0.0,1.0);
            const double Distance=(P-(Start+T*Delta)).SizeSquared();
            if (Distance<Best) { Best=Distance; Target=FMath::Lerp(A.Z,B.Z,T); }
        }
        const double Distance=FMath::Sqrt(Best);
        if (Distance>=Path.OuterWidthCentimeters) continue;
        const double Blend=Distance<=Path.InnerWidthCentimeters?1.0:
            1.0-Smooth((Distance-Path.InnerWidthCentimeters)/(Path.OuterWidthCentimeters-Path.InnerWidthCentimeters));
        Height=FMath::Lerp(Height,Target,Blend);
    }
    return FMath::IsFinite(Height);
}
double Weight(const FOGWorldSurfacePatch& Patch,const FVector& Source)
{
    const FVector Relative=(Source-Patch.Center)/Patch.Extent;
    const double Radius=Relative.Size();
    if (Radius>=1.0) return 0.0;
    return Patch.bSmoothBoundary?1.0-Smooth(Radius):1.0;
}
struct FSectionKey
{
    int32 X=0,Y=0,Material=0;
    bool operator==(const FSectionKey& B) const { return X==B.X && Y==B.Y && Material==B.Material; }
    friend uint32 GetTypeHash(const FSectionKey& A)
    { return HashCombine(HashCombine(::GetTypeHash(A.X),::GetTypeHash(A.Y)),::GetTypeHash(A.Material)); }
};
}

bool FOGWorldSurfaceBuilder::Validate(const FOGWorldSurfaceDefinition& D,int32 Materials,FString& Error)
{
    if (D.Topology==EOGWorldSurfaceTopology::None)
    {
        if (D.Columns || D.Rows || !D.Vertices.IsEmpty() || !D.Indices.IsEmpty() || !D.HeightSamples.IsEmpty() ||
            !D.HeightBands.IsEmpty() || !D.ElevationPaths.IsEmpty() || !D.UVs.IsEmpty() || !D.TriangleMaterialSlots.IsEmpty() ||
            !D.MaterialRegions.IsEmpty()) return Fail(Error,TEXT("Absent native surface cannot contain unused geographic topology."));
        return true;
    }
    if (Materials<=0 || D.DefaultMaterialSlot<0 || D.DefaultMaterialSlot>=Materials ||
        !FMath::IsFinite(D.UVWorldSizeCentimeters) || D.UVWorldSizeCentimeters<=0 || D.QuadsPerNativeSection<1)
        return Fail(Error,TEXT("Native surface requires actual materials, source UV scale and a representable section partition."));
    int64 Faces=0;
    if (D.Topology==EOGWorldSurfaceTopology::HeightField)
    {
        if (D.Columns<2 || D.Rows<2 || !Finite(D.CellSizeCentimeters) || D.CellSizeCentimeters.X<=0 || D.CellSizeCentimeters.Y<=0 ||
            !FMath::IsFinite(D.BaseElevationCentimeters) || static_cast<int64>(D.Columns)*D.Rows>MAX_int32 ||
            static_cast<int64>(D.Columns-1)*(D.Rows-1)>MAX_int32/6 || !D.Vertices.IsEmpty() || !D.Indices.IsEmpty() || !D.UVs.IsEmpty())
            return Fail(Error,TEXT("Height-field topology must have explicit finite spacing and fit its native indexed representation."));
        if (!D.HeightSamples.IsEmpty() && (D.HeightSamples.Num()!=static_cast<int64>(D.Columns)*D.Rows ||
            !D.HeightBands.IsEmpty() || !D.ElevationPaths.IsEmpty()))
            return Fail(Error,TEXT("Exact height samples cannot also contain an unused procedural height program."));
        for (double Height:D.HeightSamples) if (!FMath::IsFinite(Height)) return Fail(Error,TEXT("Source terrain samples must be finite."));
        for (const auto& Band:D.HeightBands)
            if (!FMath::IsFinite(Band.WavelengthCentimeters) || Band.WavelengthCentimeters<=0 || !FMath::IsFinite(Band.AmplitudeCentimeters))
                return Fail(Error,TEXT("Terrain frequency and amplitude must be authored finite geometric measurements."));
        for (const auto& Path:D.ElevationPaths)
        {
            if (Path.Points.Num()<2 || !FMath::IsFinite(Path.InnerWidthCentimeters) || Path.InnerWidthCentimeters<0 ||
                !FMath::IsFinite(Path.OuterWidthCentimeters) || Path.OuterWidthCentimeters<=Path.InnerWidthCentimeters)
                return Fail(Error,TEXT("Elevation constraints require a continuous source path and ordered finite widths."));
            for (int32 I=0;I<Path.Points.Num();++I)
                if (Path.Points[I].ContainsNaN() || (I>0 && FVector2D(Path.Points[I].X-Path.Points[I-1].X,
                    Path.Points[I].Y-Path.Points[I-1].Y).SizeSquared()<=0))
                    return Fail(Error,TEXT("Elevation paths cannot have nonfinite or vertically degenerate XY segments."));
        }
        Faces=static_cast<int64>(D.Columns-1)*(D.Rows-1)*2;
    }
    else if (D.Topology==EOGWorldSurfaceTopology::IndexedSurface)
    {
        if (D.Vertices.Num()<3 || D.Indices.IsEmpty() || D.Indices.Num()%3 || D.UVs.Num()!=D.Vertices.Num() ||
            D.Columns || D.Rows || !D.HeightSamples.IsEmpty() || !D.HeightBands.IsEmpty() || !D.ElevationPaths.IsEmpty())
            return Fail(Error,TEXT("Indexed surface requires original vertices, triangular indices and matching UVs without a second height program."));
        for (int32 I=0;I<D.Vertices.Num();++I) if (D.Vertices[I].ContainsNaN() || !Finite(D.UVs[I]))
            return Fail(Error,TEXT("Source topology coordinates must be finite."));
        for (int32 I:D.Indices) if (!D.Vertices.IsValidIndex(I)) return Fail(Error,TEXT("Source surface face references a missing vertex."));
        for (int32 I=0;I<D.Indices.Num();I+=3)
            if (FVector::CrossProduct(D.Vertices[D.Indices[I+1]]-D.Vertices[D.Indices[I]],
                D.Vertices[D.Indices[I+2]]-D.Vertices[D.Indices[I]]).SizeSquared()<=0)
                return Fail(Error,TEXT("Source topology contains a degenerate face."));
        Faces=D.Indices.Num()/3;
    }
    else return Fail(Error,TEXT("This surface topology has no native constructor."));
    if (!D.TriangleMaterialSlots.IsEmpty() && D.TriangleMaterialSlots.Num()!=Faces)
        return Fail(Error,TEXT("Surface material slots must correspond to exact source faces."));
    for (int32 Slot:D.TriangleMaterialSlots) if (Slot<0 || Slot>=Materials)
        return Fail(Error,TEXT("A source face names an unavailable material slot."));
    for (const auto& R:D.MaterialRegions)
        if (!FMath::IsFinite(R.MinimumElevation) || !FMath::IsFinite(R.MaximumElevation) || R.MinimumElevation>R.MaximumElevation ||
            !FMath::IsFinite(R.MinimumSlopeDegrees) || !FMath::IsFinite(R.MaximumSlopeDegrees) ||
            R.MinimumSlopeDegrees<0 || R.MaximumSlopeDegrees>180 || R.MinimumSlopeDegrees>R.MaximumSlopeDegrees ||
            R.MaterialSlot<0 || R.MaterialSlot>=Materials)
            return Fail(Error,TEXT("Surface material regions require valid authored elevation/slope ranges and actual materials."));
    return true;
}

bool FOGWorldSurfaceBuilder::ValidatePatch(const FOGWorldSurfacePatch& P,FString& Error)
{
    if (P.Center.ContainsNaN() || P.Extent.ContainsNaN() || P.Extent.GetMin()<=0 || P.Displacement.ContainsNaN())
        return Fail(Error,TEXT("Surface changes require a finite nondegenerate source mask and displacement."));
    if (P.Operation!=EOGWorldSurfaceChange::Displace && P.Operation!=EOGWorldSurfaceChange::RestoreGeometry &&
        P.Operation!=EOGWorldSurfaceChange::RemoveFaces && P.Operation!=EOGWorldSurfaceChange::RestoreFaces)
        return Fail(Error,TEXT("Surface change has no native geometric operation."));
    if (P.Operation!=EOGWorldSurfaceChange::Displace && !P.Displacement.IsZero())
        return Fail(Error,TEXT("Restoration and face changes cannot contain unused displacement."));
    return true;
}

bool FOGWorldSurfaceBuilder::SampleHeightField(const FOGWorldSurfaceDefinition& D,int64 Seed,
    const FTransform& Root,const FVector2D& XY,double& OutLocalZ,double* OutRootSlopeDegrees)
{
    OutLocalZ=0;
    if (OutRootSlopeDegrees) *OutRootSlopeDegrees=0;
    if (D.Topology!=EOGWorldSurfaceTopology::HeightField || D.Columns<2 || D.Rows<2 || Seed<0 ||
        !Root.IsValid() || Root.GetScale3D().GetMin()<=0 || !Finite(XY) || !Finite(D.CellSizeCentimeters) ||
        D.CellSizeCentimeters.X<=0 || D.CellSizeCentimeters.Y<=0 ||
        static_cast<int64>(D.Columns)*D.Rows>MAX_int32 ||
        (!D.HeightSamples.IsEmpty() && D.HeightSamples.Num()!=static_cast<int64>(D.Columns)*D.Rows)) return false;
    if (D.HeightSamples.IsEmpty() && !Root.GetUnitAxis(EAxis::Z).Equals(FVector::UpVector)) return false;
    const double X=XY.X/D.CellSizeCentimeters.X,Y=XY.Y/D.CellSizeCentimeters.Y;
    if (!FMath::IsFinite(X) || !FMath::IsFinite(Y) || X<0 || Y<0 || X>D.Columns-1 || Y>D.Rows-1) return false;
    const int32 IX=FMath::Min(static_cast<int32>(std::floor(X)),D.Columns-2);
    const int32 IY=FMath::Min(static_cast<int32>(std::floor(Y)),D.Rows-2);
    const double U=X-IX,V=Y-IY;
    const auto Vertex=[&](int32 CX,int32 CY,double& Z)
    {
        if (!D.HeightSamples.IsEmpty()) Z=D.HeightSamples[CY*D.Columns+CX];
        else
        {
            const FVector Domain=Root.TransformPosition(FVector(CX*D.CellSizeCentimeters.X,CY*D.CellSizeCentimeters.Y,0));
            if (Domain.ContainsNaN() || !Sample(D,Seed,Domain,Z)) return false;
            Z=(Z-Domain.Z)/Root.GetScale3D().Z;
        }
        return FMath::IsFinite(Z);
    };
    double B=0,C=0;
    if (!Vertex(IX+1,IY,B) || !Vertex(IX,IY+1,C)) return false;
    double DX=0,DY=0;
    if (U+V<=1.0)
    {
        double A=0; if (!Vertex(IX,IY,A)) return false;
        OutLocalZ=(1.0-U-V)*A+U*B+V*C;
        DX=B-A; DY=C-A;
    }
    else
    {
        double D0=0; if (!Vertex(IX+1,IY+1,D0)) return false;
        OutLocalZ=(1.0-V)*B+(1.0-U)*C+(U+V-1.0)*D0;
        DX=D0-C; DY=D0-B;
    }
    if (!FMath::IsFinite(OutLocalZ)) return false;
    if (OutRootSlopeDegrees)
    {
        // The native triangle's transformed tangents include nonuniform
        // source scale and tilt. Do not infer the normal from smooth noise.
        const FVector XEdge=Root.TransformVector(FVector(D.CellSizeCentimeters.X,0,DX));
        const FVector YEdge=Root.TransformVector(FVector(0,D.CellSizeCentimeters.Y,DY));
        const FVector Normal=FVector::CrossProduct(XEdge,YEdge).GetSafeNormal();
        if (Normal.ContainsNaN() || Normal.IsNearlyZero()) return false;
        *OutRootSlopeDegrees=FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Normal.Z,-1.0,1.0)));
        if (!FMath::IsFinite(*OutRootSlopeDegrees)) return false;
    }
    return true;
}

bool FOGWorldSurfaceBuilder::Build(const FOGWorldSurfaceDefinition& D,int64 Seed,const FTransform& Root,
    FOGWorldSurfaceGeometry& Out,FString& Error,const FThreadSafeBool* Cancellation)
{
    Out={};
    if (Seed<0 || !Root.IsValid() || Root.GetScale3D().GetMin()<=0 || !Validate(D,MAX_int32,Error)) return false;
    if (D.Topology==EOGWorldSurfaceTopology::None) return true;
    FOGWorldSurfaceGeometry G;
    if (D.Topology==EOGWorldSurfaceTopology::IndexedSurface)
    { G.Vertices=D.Vertices; G.Indices=D.Indices; G.UVs=D.UVs; }
    else
    {
        if (D.HeightSamples.IsEmpty() && !Root.GetUnitAxis(EAxis::Z).Equals(FVector::UpVector))
            return Fail(Error,TEXT("Procedural elevations use the construction root's vertical axis; tilted topology requires explicit indexed geometry or exact local samples."));
        G.Vertices.Reserve(D.Columns*D.Rows); G.UVs.Reserve(D.Columns*D.Rows);
        G.Indices.Reserve((D.Columns-1)*(D.Rows-1)*6);
        for (int32 Y=0;Y<D.Rows;++Y) for (int32 X=0;X<D.Columns;++X)
        {
            if (Cancelled(Cancellation,Error)) return false;
            const FVector Local(X*D.CellSizeCentimeters.X,Y*D.CellSizeCentimeters.Y,0);
            const FVector Domain=Root.TransformPosition(Local); double Height=0;
            if (Local.ContainsNaN() || Domain.ContainsNaN()) return Fail(Error,TEXT("Terrain tile coordinates exceed the native geometric representation."));
            if (!D.HeightSamples.IsEmpty()) Height=D.HeightSamples[Y*D.Columns+X];
            else
            {
                if (!Sample(D,Seed,Domain,Height)) return Fail(Error,TEXT("Terrain elevation cannot be represented in this region's numeric domain."));
                // Every tile samples one common elevation domain. Translation
                // and source art scale must not create cracks at shared edges.
                Height=(Height-Domain.Z)/Root.GetScale3D().Z;
                if (!FMath::IsFinite(Height)) return Fail(Error,TEXT("The procedural height cannot be expressed in its source local frame."));
            }
            G.Vertices.Add(FVector(Local.X,Local.Y,Height));
            const FVector2D UV(Domain.X/D.UVWorldSizeCentimeters,Domain.Y/D.UVWorldSizeCentimeters);
            if (!Finite(UV)) return Fail(Error,TEXT("Terrain source UV coordinates exceed their native representation."));
            G.UVs.Add(UV);
        }
        for (int32 Y=0;Y<D.Rows-1;++Y) for (int32 X=0;X<D.Columns-1;++X)
        {
            const int32 A=Y*D.Columns+X,B=A+1,C=A+D.Columns,D0=C+1;
            G.Indices.Append({A,B,C,B,D0,C});
        }
    }
    G.SourceVertices=G.Vertices; G.FacePresent.Init(true,G.Indices.Num()/3);
    Out=MoveTemp(G); return true;
}

bool FOGWorldSurfaceBuilder::Apply(const TArray<FOGWorldSurfacePatch>& Patches,FOGWorldSurfaceGeometry& Geometry,FString& Error,
    const FThreadSafeBool* Cancellation)
{
    if (Geometry.SourceVertices.Num()!=Geometry.Vertices.Num() || Geometry.Indices.Num()%3 ||
        Geometry.FacePresent.Num()!=Geometry.Indices.Num()/3) return Fail(Error,TEXT("Surface change lost its original topology."));
    for (int32 I:Geometry.Indices) if (!Geometry.Vertices.IsValidIndex(I)) return Fail(Error,TEXT("Surface change references missing native topology."));
    for (const auto& P:Patches) if (!ValidatePatch(P,Error)) return false;
    auto Candidate=Geometry;
    for (const auto& P:Patches)
    {
        if (P.Operation==EOGWorldSurfaceChange::Displace || P.Operation==EOGWorldSurfaceChange::RestoreGeometry)
        {
            for (int32 I=0;I<Candidate.Vertices.Num();++I)
            {
                if (Cancelled(Cancellation,Error)) return false;
                const double W=Weight(P,Candidate.SourceVertices[I]); if (W==0) continue;
                if (P.Operation==EOGWorldSurfaceChange::Displace) Candidate.Vertices[I]+=P.Displacement*W;
                else Candidate.Vertices[I]=FMath::Lerp(Candidate.Vertices[I],Candidate.SourceVertices[I],W);
                if (Candidate.Vertices[I].ContainsNaN()) return Fail(Error,TEXT("Authored surface displacement exceeds the native representation."));
            }
        }
        else for (int32 Face=0;Face<Candidate.FacePresent.Num();++Face)
        {
            if (Cancelled(Cancellation,Error)) return false;
            const int32 Base=Face*3;
            const FVector Center=(Candidate.SourceVertices[Candidate.Indices[Base]]+
                Candidate.SourceVertices[Candidate.Indices[Base+1]]+Candidate.SourceVertices[Candidate.Indices[Base+2]])/3.0;
            if (Weight(P,Center)>0) Candidate.FacePresent[Face]=P.Operation==EOGWorldSurfaceChange::RestoreFaces;
        }
    }
    for (int32 Face=0;Face<Candidate.FacePresent.Num();++Face) if (Candidate.FacePresent[Face])
    {
        const int32 Base=Face*3;
        const FVector Normal=FVector::CrossProduct(Candidate.Vertices[Candidate.Indices[Base+1]]-Candidate.Vertices[Candidate.Indices[Base]],
            Candidate.Vertices[Candidate.Indices[Base+2]]-Candidate.Vertices[Candidate.Indices[Base]]);
        if (Normal.ContainsNaN() || Normal.SizeSquared()<=0) return Fail(Error,TEXT("Authored surface alteration collapses a retained face; use explicit sourced face removal."));
    }
    Geometry=MoveTemp(Candidate); return true;
}

bool FOGWorldSurfaceBuilder::Sections(const FOGWorldSurfaceDefinition& D,const FOGWorldSurfaceGeometry& G,
    TArray<FOGWorldSurfaceSection>& Out,FString& Error,const FThreadSafeBool* Cancellation)
{
    Out.Reset();
    if (G.Vertices.Num()!=G.UVs.Num() || G.Indices.Num()%3 || G.FacePresent.Num()!=G.Indices.Num()/3 || D.QuadsPerNativeSection<1)
        return Fail(Error,TEXT("Native terrain section lost source topology, UVs or its authored partition."));
    TArray<FVector> Normals; Normals.Init(FVector::ZeroVector,G.Vertices.Num());
    for (int32 Face=0;Face<G.FacePresent.Num();++Face) if (G.FacePresent[Face])
    {
        if (Cancelled(Cancellation,Error)) return false;
        const int32 A=G.Indices[Face*3],B=G.Indices[Face*3+1],C=G.Indices[Face*3+2];
        if (!G.Vertices.IsValidIndex(A) || !G.Vertices.IsValidIndex(B) || !G.Vertices.IsValidIndex(C)) return Fail(Error,TEXT("Native terrain face references missing vertices."));
        const FVector N=FVector::CrossProduct(G.Vertices[B]-G.Vertices[A],G.Vertices[C]-G.Vertices[A]);
        if (N.ContainsNaN() || N.SizeSquared()<=0) return Fail(Error,TEXT("Native terrain cannot publish a nonfinite or degenerate face."));
        Normals[A]+=N; Normals[B]+=N; Normals[C]+=N;
    }
    for (auto& N:Normals) N.Normalize();
    TMap<FSectionKey,int32> Groups; TArray<TMap<int32,int32>> Vertices;
    for (int32 Face=0;Face<G.FacePresent.Num();++Face) if (G.FacePresent[Face])
    {
        if (Cancelled(Cancellation,Error)) return false;
        const int32 A=G.Indices[Face*3],B=G.Indices[Face*3+1],C=G.Indices[Face*3+2];
        const FVector Center=(G.Vertices[A]+G.Vertices[B]+G.Vertices[C])/3.0;
        const FVector N=FVector::CrossProduct(G.Vertices[B]-G.Vertices[A],G.Vertices[C]-G.Vertices[A]).GetSafeNormal();
        const double Slope=FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(N.Z,-1.0,1.0)));
        int32 Material=D.TriangleMaterialSlots.IsEmpty()?D.DefaultMaterialSlot:D.TriangleMaterialSlots[Face];
        for (const auto& Region:D.MaterialRegions)
            if (Center.Z>=Region.MinimumElevation && Center.Z<=Region.MaximumElevation &&
                Slope>=Region.MinimumSlopeDegrees && Slope<=Region.MaximumSlopeDegrees) { Material=Region.MaterialSlot; break; }
        FSectionKey Key; Key.Material=Material;
        if (D.Topology==EOGWorldSurfaceTopology::HeightField)
        { const int32 Quad=Face/2; Key.X=(Quad%(D.Columns-1))/D.QuadsPerNativeSection; Key.Y=(Quad/(D.Columns-1))/D.QuadsPerNativeSection; }
        else Key.X=Face/D.QuadsPerNativeSection;
        int32 Section=INDEX_NONE;
        if (const auto* Existing=Groups.Find(Key)) Section=*Existing;
        else { Section=Out.AddDefaulted(); Out[Section].MaterialSlot=Material; Groups.Add(Key,Section); Vertices.AddDefaulted(); }
        auto& S=Out[Section]; auto& Map=Vertices[Section];
        for (int32 Original:{A,B,C})
        {
            int32 Index=INDEX_NONE;
            if (const auto* Existing=Map.Find(Original)) Index=*Existing;
            else { Index=S.Vertices.Add(G.Vertices[Original]); S.Normals.Add(Normals[Original]); S.UVs.Add(G.UVs[Original]); Map.Add(Original,Index); }
            S.Indices.Add(Index);
        }
        S.SourceFaces.Add(Face);
    }
    return true;
}

bool UOGWorldSurfaceAlterationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) || System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        !ConstructionDefinitionId.IsValid() || Archetypes.IsEmpty() || AllowedCauseEventTypes.IsEmpty() || Patches.IsEmpty() ||
        !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error))
    { if (Error.IsEmpty()) Error=TEXT("Surface alteration needs its original source, exact construction, causal eligibility and executable patches."); return false; }
    TSet<FName> Seen;
    for (FName A:Archetypes) { if (A.IsNone() || Seen.Contains(A)) return Fail(Error,TEXT("Surface alteration requires distinct actual archetypes.")); Seen.Add(A); }
    for (FName Event:AllowedCauseEventTypes) if (Event.IsNone()) return Fail(Error,TEXT("Surface alteration requires actual allowed canonical cause types."));
    for (const auto& Patch:Patches) if (!FOGWorldSurfaceBuilder::ValidatePatch(Patch,Error)) return false;
    return true;
}
void UOGWorldSurfaceAlterationDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    FOGDefinitionReference Ref; Ref.System=TEXT("world_construction"); Ref.Id=ConstructionDefinitionId; Out.Add(Ref);
}
