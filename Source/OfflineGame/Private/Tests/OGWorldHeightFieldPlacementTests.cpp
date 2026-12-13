#include "World/OGWorldConstruction.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGWorldExactHeightFieldPlacementTest,"OfflineGame.World.Construction.ExactHeightFieldPlacement",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGWorldExactHeightFieldPlacementTest::RunTest(const FString& Parameters)
{
    FOGWorldSurfaceDefinition Surface;
    Surface.Topology=EOGWorldSurfaceTopology::HeightField;
    Surface.Columns=2; Surface.Rows=2; Surface.CellSizeCentimeters=FVector2D(100,100);
    Surface.HeightSamples={0,100,100,0};
    Surface.UVWorldSizeCentimeters=100;
    double Z=0,Slope=0;
    TestTrue(TEXT("first triangle"),FOGWorldSurfaceBuilder::SampleHeightField(Surface,7,FTransform::Identity,FVector2D(25,25),Z,&Slope));
    TestTrue(TEXT("Exact native face grade"),FMath::IsNearlyEqual(Slope,54.735610317,0.00001));
    TestEqual(TEXT("triangle, not bilinear height"),Z,50.0);
    TestTrue(TEXT("second triangle"),FOGWorldSurfaceBuilder::SampleHeightField(Surface,7,FTransform::Identity,FVector2D(75,75),Z));
    TestEqual(TEXT("other triangle"),Z,50.0);
    TestTrue(TEXT("shared diagonal"),FOGWorldSurfaceBuilder::SampleHeightField(Surface,7,FTransform::Identity,FVector2D(50,50),Z));
    TestEqual(TEXT("native shared edge"),Z,100.0);
    TestTrue(TEXT("outer vertex"),FOGWorldSurfaceBuilder::SampleHeightField(Surface,7,FTransform::Identity,FVector2D(100,100),Z));
    TestEqual(TEXT("outer vertex height"),Z,0.0);
    TestFalse(TEXT("outside footprint"),FOGWorldSurfaceBuilder::SampleHeightField(Surface,7,FTransform::Identity,FVector2D(101,50),Z));

    FOGWorldConstructionPlanInput Input;
    Input.Request.RequestId=FOGEntityId::NewId(); Input.Request.ParentLocationId=FOGEntityId::NewId(); Input.Request.Seed=7;
    FOGWorldConstructionPlanningArchetype Terrain; Terrain.Key=TEXT("terrain"); Terrain.Surface=Surface;
    FOGWorldConstructionPlanningArchetype Site; Site.Key=TEXT("site");
    Input.Archetypes={Terrain,Site};
    FOGWorldConstructionLayer Parent; Parent.Key=TEXT("terrain"); Parent.MinimumCountPerParent=Parent.MaximumCountPerParent=1;
    Parent.PlacementAttemptsPerNode=1; Parent.Anchors={FTransform(FVector(1000,2000,300))};
    FOGWorldConstructionChoice TerrainChoice; TerrainChoice.Archetype=Terrain.Key; TerrainChoice.Weight=1; Parent.Choices={TerrainChoice};
    FOGWorldConstructionLayer Child; Child.Key=TEXT("sites"); Child.ParentLayer=Parent.Key;
    Child.MinimumCountPerParent=Child.MaximumCountPerParent=1; Child.PlacementAttemptsPerNode=1;
    Child.Placement=EOGWorldPlacement::ParentHeightFieldAnchors; Child.Anchors={FTransform(FVector(25,25,10))};
    FOGWorldConstructionChoice SiteChoice; SiteChoice.Archetype=Site.Key; SiteChoice.Weight=1; Child.Choices={SiteChoice};
    Input.Layers={Parent,Child};
    FString Error; FOGWorldConstructionPlanProgress Sliced,Whole;
    if (!TestTrue(TEXT("first bounded slice"),FOGWorldConstructionService::BuildSlice(Input,Sliced,1,Error))) return false;
    // Simulate process recovery: rebuild all derived cache state from cursor.
    Sliced.Cache.Reset();
    for (int32 I=0;I<3 && !Sliced.bComplete;++I)
        if (!TestTrue(TEXT("resume bounded slice"),FOGWorldConstructionService::BuildSlice(Input,Sliced,1,Error))) return false;
    if (!TestTrue(TEXT("whole plan"),FOGWorldConstructionService::BuildSlice(Input,Whole,10,Error))) return false;
    if (!TestTrue(TEXT("both plans complete"),Sliced.bComplete && Whole.bComplete && Sliced.Nodes.Num()==2 && Whole.Nodes.Num()==2)) return false;
    TestTrue(TEXT("exact root transformed placement"),Sliced.Nodes[1].RootLocalTransform.GetTranslation().Equals(FVector(1025,2025,360)));
    TestTrue(TEXT("resumed identity"),Sliced.Nodes[1].LocationId==Whole.Nodes[1].LocationId);
    TestTrue(TEXT("resumed transform"),Sliced.Nodes[1].RootLocalTransform.Equals(Whole.Nodes[1].RootLocalTransform));
    Input.Layers[1].bRequireParentSurfaceSuitability=true;
    Input.Layers[1].MinimumParentSurfaceElevationCentimeters=349;
    Input.Layers[1].MaximumParentSurfaceElevationCentimeters=351;
    Input.Layers[1].MinimumParentSurfaceSlopeDegrees=54;
    Input.Layers[1].MaximumParentSurfaceSlopeDegrees=55;
    FOGWorldConstructionPlanProgress Suitable;
    TestTrue(TEXT("Actual face satisfies authored elevation and grade"),FOGWorldConstructionService::BuildSlice(Input,Suitable,10,Error) && Suitable.bComplete);
    Input.Layers[1].MaximumParentSurfaceSlopeDegrees=54.5;
    FOGWorldConstructionPlanProgress TooSteep;
    TestFalse(TEXT("Ineligible face is never published"),FOGWorldConstructionService::BuildSlice(Input,TooSteep,10,Error));
    Input.Layers[1].bRequireParentSurfaceSuitability=false;
    Input.Layers[1].Anchors={FTransform(FVector(101,50,0))};
    FOGWorldConstructionPlanProgress Invalid;
    TestFalse(TEXT("outside footprint rejects plan"),FOGWorldConstructionService::BuildSlice(Input,Invalid,10,Error));
    return true;
}
#endif
