#include "Characters/OGNativeCharacterDetail.h"
#include "Runtime/OGPerformanceTelemetry.h"

#include "Animation/MorphTarget.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Misc/SecureHash.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#if WITH_EDITOR
#include "Engine/Texture2D.h"
#include "Materials/MaterialInterface.h"
#include "UObject/Package.h"
#endif

namespace
{
bool DetailFailure(FString& Error,const TCHAR* Text) { Error=Text; return false; }
bool FitsDetail(const FOGCharacterMobileDetail& Limit,const FOGCharacterMeshLevel& Row)
{
    return (!Limit.MaximumVertices || Row.Vertices<=Limit.MaximumVertices) &&
        (!Limit.MaximumTriangles || Row.Triangles<=Limit.MaximumTriangles) &&
        (!Limit.MaximumSections || Row.Sections<=Limit.MaximumSections) &&
        (!Limit.MaximumBonesPerSection || Row.BonesPerSection<=Limit.MaximumBonesPerSection) &&
        (!Limit.MaximumInfluences || Row.Influences<=Limit.MaximumInfluences);
}
bool PressureLevel(const FOGCharacterAppearancePart& Part,const TArray<FOGCharacterMeshLevel>& Levels,
    int32& Out,FString& Error)
{
    Out=INDEX_NONE;
    if (Part.bRequireNativeCloth && !Levels.ContainsByPredicate([&](const auto& Row)
        {return Row.ClothSections>0 && (Part.NativeClothMaxLOD==INDEX_NONE || Row.Level<=Part.NativeClothMaxLOD);}))
        return DetailFailure(Error,TEXT("No permitted native level contains an actual bound clothing section."));
    if (!Part.PhoneDetail.HasBudget()) return true;
    // A minimum detail index never forces a distant body back to a denser
    // level. Check the entire coarser tail, including non-monotone source LODs.
    for (int32 I=Levels.Num()-1;I>=0;--I)
    {
        const auto& Row=Levels[I];
        if (!FitsDetail(Part.PhoneDetail,Row)) break;
        if (!Row.bRetainsBindings) continue;
        if (Part.bRequireNativeCloth && !Part.bSuspendClothInThermalProfile &&
            (Part.NativeClothMaxLOD==INDEX_NONE || Row.Level<=Part.NativeClothMaxLOD) && Row.ClothSections==0) continue;
        Out=Row.Level;
    }
    return Out!=INDEX_NONE || DetailFailure(Error,TEXT("No measured native detail satisfies the phone budget and original bindings."));
}
bool MeasureLevels(const FOGCharacterAppearancePart& Part,USkeletalMesh& Mesh,
    TArray<FOGCharacterMeshLevel>& Out,FString& Error)
{
    Out.Reset();
    const auto* Data=Mesh.GetResourceForRendering();
    if (!Data || Data->LODRenderData.IsEmpty())
        return DetailFailure(Error,TEXT("The actual skinned render levels are unavailable for measurement."));
    const auto& Rig=Mesh.GetRefSkeleton();
    TSet<int32> BaselineBones,BaselineMaterials;
    TSet<FName> BaselineMorphs;
    for (int32 Level=0;Level<Data->LODRenderData.Num();++Level)
    {
        const FSkeletalMeshLODRenderData& Native=Data->LODRenderData[Level];
        // Stripped high-detail levels are not invented as empty affordable
        // geometry, and desktop section counts are never copied over them.
        if (Native.RenderSections.IsEmpty() || Native.GetNumVertices()==0)
        {
            if (!Out.IsEmpty()) return DetailFailure(Error,TEXT("A live source detail chain has an empty intermediate level."));
            continue;
        }
        FOGCharacterMeshLevel Row; Row.Level=Level; Row.Vertices=Native.GetNumVertices();
        TSet<int32> Required,Materials;
        TSet<FName> Morphs;
        FString Signature=LexToString(Level)+TEXT(":")+LexToString(Row.Vertices);
        for (const auto Bone:Native.RequiredBones)
        {
            if (static_cast<int32>(Bone)>=Rig.GetNum() || Required.Contains(Bone))
                return DetailFailure(Error,TEXT("Invalid or duplicated required native detail bone."));
            Required.Add(Bone); Signature+=TEXT("b")+LexToString(static_cast<int32>(Bone));
        }
        Row.RequiredBones=Required.Num();
        const auto* Info=Mesh.GetLODInfo(Level);
        for (int32 Index=0;Index<Native.RenderSections.Num();++Index)
        {
            const FSkelMeshRenderSection& Section=Native.RenderSections[Index];
            if (Section.bDisabled || !Section.NumTriangles) continue;
            const int32 Slot=Info && Info->LODMaterialMap.IsValidIndex(Index) && Info->LODMaterialMap[Index]!=INDEX_NONE
                ?Info->LODMaterialMap[Index]:static_cast<int32>(Section.MaterialIndex);
            if (!Mesh.GetMaterials().IsValidIndex(Slot) || Section.MaxBoneInfluences<=0 || Section.BoneMap.IsEmpty())
                return DetailFailure(Error,TEXT("A rendered detail section lost its material or skinning palette."));
            Materials.Add(Slot); ++Row.Sections;
            Row.Triangles+=Section.NumTriangles;
            Row.Influences=FMath::Max(Row.Influences,Section.MaxBoneInfluences);
            Row.BonesPerSection=FMath::Max(Row.BonesPerSection,Section.BoneMap.Num());
            const bool Cloth=Section.HasClothingData();
            if (Cloth)
            {
                if (!Mesh.GetMeshClothingAssets().IsValidIndex(Section.CorrespondClothAssetIndex) ||
                    !Mesh.GetMeshClothingAssets()[Section.CorrespondClothAssetIndex])
                    return DetailFailure(Error,TEXT("A rendered cloth mapping has no corresponding native clothing asset."));
                ++Row.ClothSections;
            }
            Signature+=TEXT("s")+LexToString(Index)+TEXT(":")+LexToString(Slot)+TEXT(":")+
                LexToString(Section.NumTriangles)+TEXT(":")+LexToString(Section.MaxBoneInfluences)+TEXT(":")+
                LexToString(static_cast<int32>(Section.CorrespondClothAssetIndex));
            for (const auto Bone:Section.BoneMap)
            {
                if (static_cast<int32>(Bone)>=Rig.GetNum())
                    return DetailFailure(Error,TEXT("A native section palette references an absent skeletal joint."));
                Signature+=TEXT("p")+LexToString(static_cast<int32>(Bone));
            }
        }
        if (!Row.Sections || !Row.RequiredBones || !Row.Triangles)
            return DetailFailure(Error,TEXT("A native detail contains no measured drawable skinned geometry."));
        for (FName Name:Part.MorphTargets)
        {
            auto* Morph=Mesh.FindMorphTarget(Name);
            if (Morph && Morph->HasDataForLOD(Level))
            {
                Morphs.Add(Name);
                const auto Text=Name.ToString();
                Signature+=TEXT("m")+LexToString(Text.Len())+TEXT(":")+Text;
            }
        }
        Row.MorphChannels=Morphs.Num();
        if (Out.IsEmpty())
        { BaselineBones=Required; BaselineMaterials=Materials; BaselineMorphs=Morphs; }
        Row.bRetainsBindings=true;
        for (const int32 Bone:BaselineBones) if (!Required.Contains(Bone)) Row.bRetainsBindings=false;
        for (const int32 Slot:BaselineMaterials) if (!Materials.Contains(Slot)) Row.bRetainsBindings=false;
        for (const FName Name:BaselineMorphs) if (!Morphs.Contains(Name)) Row.bRetainsBindings=false;
        // A platform with stripped morph evidence cannot authorize a cheaper
        // face merely by observing two empty channel inventories.
        if (!Out.IsEmpty() && Morphs.Num()!=Part.MorphTargets.Num()) Row.bRetainsBindings=false;
        FTCHARToUTF8 Bytes(*Signature); FSHAHash Layout;
        FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Layout.Hash);
        Row.LayoutDigest=Layout.ToString();
        Out.Add(MoveTemp(Row));
    }
    return !Out.IsEmpty() || DetailFailure(Error,TEXT("All skinned geometry is missing or stripped."));
}
}

bool FOGNativeCharacterDetail::Validate(const FOGCharacterAppearancePart& Part,FString& Error)
{
    const auto& Budget=Part.PhoneDetail;
    const auto& Import=Part.ImportedDetail;
    if (Budget.MaximumTriangles<0 || Budget.MaximumVertices<0 || Budget.MaximumSections<0 ||
        Budget.MaximumBonesPerSection<0 || Budget.MaximumInfluences<0 ||
        !FMath::IsFinite(Budget.RecoverySeconds) || Budget.RecoverySeconds<0 ||
        (!Budget.HasBudget() && (Budget.bReduceOffscreen || Budget.RecoverySeconds!=0)))
        return DetailFailure(Error,TEXT("Native detail needs positive authored allowances and finite recovery timing."));
    if (Import.Levels.IsEmpty())
        return !Budget.HasBudget() || DetailFailure(Error,TEXT("Adaptive detail requires native source measurements."));
    if (!Import.BoundsOriginCm.IsFinite() || !Import.BoundsExtentCm.IsFinite() ||
        Import.BoundsExtentCm.GetMin()<0 || Import.BoundsExtentCm.GetMax()<=0 ||
        Import.LargestTexture2DSide<0 || Import.UniqueTexture2DTexels<0)
        return DetailFailure(Error,TEXT("The source mesh has invalid native bounds or texture measurements."));
    int32 Last=INDEX_NONE;
    for (const auto& Row:Import.Levels)
    {
        if (Row.Level<=Last || (Last!=INDEX_NONE && Row.Level!=Last+1) || Row.Vertices<1 || Row.Triangles<1 ||
            Row.Sections<1 || Row.RequiredBones<1 || Row.RequiredBones>Part.BoneNames.Num() ||
            Row.BonesPerSection<1 || Row.Influences<1 || Row.MorphChannels<0 || Row.MorphChannels>Part.MorphTargets.Num() ||
            Row.ClothSections<0 || Row.ClothSections>Row.Sections || Row.LayoutDigest.Len()!=40)
            return DetailFailure(Error,TEXT("The measured native detail chain is incomplete or malformed."));
        for (const TCHAR Char:Row.LayoutDigest) if (!FChar::IsHexDigit(Char))
            return DetailFailure(Error,TEXT("The measured detail layout digest is invalid."));
        Last=Row.Level;
    }
    int32 Floor=INDEX_NONE;
    return PressureLevel(Part,Import.Levels,Floor,Error);
}

#if WITH_EDITOR
bool FOGNativeCharacterDetail::MeasureImport(FOGCharacterAppearancePart& Part,USkeletalMesh& Mesh,FString& Error)
{
    FOGCharacterImportedDetail Measured;
    if (!MeasureLevels(Part,Mesh,Measured.Levels,Error)) return false;
    const auto Bounds=Mesh.GetBounds();
    Measured.BoundsOriginCm=FVector(Bounds.Origin);
    Measured.BoundsExtentCm=FVector(Bounds.BoxExtent);
    TSet<FString> Materials,Textures;
    for (const auto& Slot:Mesh.GetMaterials())
    {
        auto* Material=Slot.MaterialInterface.Get();
        if (const auto* Override=Part.MaterialOverrides.Find(Slot.MaterialSlotName)) Material=Override->LoadSynchronous();
        if (!Material || Material->GetOutermost()->IsDirty())
            return DetailFailure(Error,TEXT("Measuring this mesh needs the actual saved native material for each slot."));
        const FString Path=Material->GetPathName();
        if (Materials.Contains(Path)) continue;
        Materials.Add(Path);
        TArray<UTexture*> Used;
        Material->GetUsedTextures(Used,TOptional<EMaterialQualityLevel::Type>(),TOptional<EShaderPlatform>());
        for (auto* Texture:Used)
        {
            if (!Texture || Texture->GetOutermost()->IsDirty())
                return DetailFailure(Error,TEXT("A measured native material has an unresolved or unsaved texture."));
            const FString Asset=Texture->GetPathName();
            if (Textures.Contains(Asset)) continue;
            Textures.Add(Asset);
            if (const auto* Image=Cast<UTexture2D>(Texture))
            {
                const int32 X=Image->GetSizeX(),Y=Image->GetSizeY();
                if (X<=0 || Y<=0 || int64(X)*Y>MAX_int64-Measured.UniqueTexture2DTexels)
                    return DetailFailure(Error,TEXT("Native texture dimensions are unavailable or invalid."));
                Measured.UniqueTexture2DTexels+=int64(X)*Y;
                Measured.LargestTexture2DSide=FMath::Max(Measured.LargestTexture2DSide,FMath::Max(X,Y));
            }
        }
    }
    Measured.Materials=Materials.Array(); Measured.Materials.Sort();
    Measured.Textures=Textures.Array(); Measured.Textures.Sort();
    Part.ImportedDetail=MoveTemp(Measured);
    return Validate(Part,Error);
}
#endif

bool FOGNativeCharacterDetail::Prepare(const FOGCharacterAppearancePart& Part,USkeletalMesh& Mesh,FString& Error)
{
    auto& Member=Members.AddDefaulted_GetRef();
    Member.Mesh=&Mesh; Member.Policy=Part.PhoneDetail;
    if (!Part.bRequireNativeCloth && !Member.Policy.HasBudget() && Part.ImportedDetail.Levels.IsEmpty()) return true;
    if (!Validate(Part,Error) || !MeasureLevels(Part,Mesh,Member.Levels,Error) ||
        !PressureLevel(Part,Member.Levels,Member.Floor,Error)) return false;
    if (!Part.ImportedDetail.Levels.IsEmpty())
    {
        const auto Bounds=Mesh.GetBounds();
        if (!Part.ImportedDetail.BoundsOriginCm.Equals(FVector(Bounds.Origin),KINDA_SMALL_NUMBER) ||
            !Part.ImportedDetail.BoundsExtentCm.Equals(FVector(Bounds.BoxExtent),KINDA_SMALL_NUMBER))
            return DetailFailure(Error,TEXT("The installed mesh no longer has the measured local pivot-relative bounds."));
    }
    return true;
}
bool FOGNativeCharacterDetail::SamePreparation(const FOGNativeCharacterDetail& Other) const
{
    if (Other.Members.Num()!=Members.Num()) return false;
    for (int32 I=0;I<Members.Num();++I)
        if (!Members[I].Mesh.IsValid() || Members[I].Mesh!=Other.Members[I].Mesh ||
            Members[I].Floor!=Other.Members[I].Floor || !(Members[I].Policy==Other.Members[I].Policy) ||
            Members[I].Levels!=Other.Members[I].Levels) return false;
    return true;
}
bool FOGNativeCharacterDetail::SupportsCloth(int32 PartIndex,int32 PredictedLevel) const
{
    if (!Members.IsValidIndex(PartIndex)) return false;
    for (const auto& Level:Members[PartIndex].Levels)
        if (Level.Level==PredictedLevel) return Level.ClothSections>0;
    return false;
}

void FOGNativeCharacterDetail::FPart::Restore()
{
    auto* Part=Component.Get();
    if (Part && Applied!=INDEX_NONE && Part->GetSkeletalMeshAsset()==Mesh.Get() &&
        Part->bOverrideMinLod && Part->MinLodModel==Applied)
    {
        // We only write a previously unowned floor. Never remove a forced
        // LOD, and never write over a replacement owner's changed setting.
        Part->OverrideMinLOD(Previous);
        Part->bOverrideMinLod=false;
    }
    Applied=INDEX_NONE; StableSeconds=0;
}
void FOGNativeCharacterDetail::Update(const TArray<TObjectPtr<USkeletalMeshComponent>>& Parts,
    const FOGPerformanceTelemetrySnapshot& Performance,float DeltaSeconds,bool bWithheld)
{
    if (Parts.Num()!=Members.Num()) return;
    const double FrameMs=1000./FMath::Max(1,Performance.TargetFps);
    const bool Emergency=Performance.Profile==EOGPerformanceProfile::Thermal30 || Performance.LastFrameMs>2*FrameMs;
    for (int32 I=0;I<Members.Num();++I)
    {
        auto& Scope=Members[I];
        if (Scope.Floor==INDEX_NONE || Scope.bRelinquished) continue;
        auto* Part=Parts[I].Get();
        if (!IsValid(Part) || !Part->IsRegistered() || Part->GetSkeletalMeshAsset()!=Scope.Mesh.Get())
        { Scope.Restore(); Scope.bRelinquished=true; continue; }
        if (Scope.Applied!=INDEX_NONE && (!Part->bOverrideMinLod || Part->MinLodModel!=Scope.Applied ||
            Scope.Component.Get()!=Part))
        { Scope.bRelinquished=true; Scope.Applied=INDEX_NONE; continue; }
        if (bWithheld || !Part->IsVisible() || Part->GetForcedLOD()!=0)
        { Scope.Restore(); continue; }
        const bool Reduce=Emergency || (Scope.Policy.bReduceOffscreen && !Part->WasRecentlyRendered(0.5f));
        if (Reduce)
        {
            Scope.StableSeconds=0;
            if (Scope.Applied!=INDEX_NONE || Part->bOverrideMinLod || Part->ComputeMinLOD()>=Scope.Floor) continue;
            Scope.Component=Part; Scope.Previous=Part->MinLodModel;
            Part->OverrideMinLOD(Scope.Floor);
            if (Part->bOverrideMinLod && Part->MinLodModel==Scope.Floor) Scope.Applied=Scope.Floor;
            else Scope.bRelinquished=true;
        }
        else if (Scope.Applied!=INDEX_NONE)
        {
            if (Performance.LastFrameMs<=FrameMs) Scope.StableSeconds+=FMath::Max(0.f,DeltaSeconds);
            else Scope.StableSeconds=0;
            if (Scope.StableSeconds>=Scope.Policy.RecoverySeconds) Scope.Restore();
        }
    }
}
void FOGNativeCharacterDetail::Release()
{
    for (auto& Member:Members) Member.Restore();
    Members.Reset();
}
