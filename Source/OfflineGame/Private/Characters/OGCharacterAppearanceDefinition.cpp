#include "Characters/OGCharacterAppearanceDefinition.h"
#include "OGNativeArticulation.h"
#include "OGNativeCharacterDetail.h"
#include "OGNativeCharacterSurface.h"

#include "Misc/PackageName.h"

namespace
{
bool FailAppearanceContract(FString& Error, const TCHAR* Message)
{
    Error = Message;
    return false;
}

bool IsGameAsset(const FSoftObjectPath& Path)
{
    const FString Package = Path.GetLongPackageName();
    return Path.IsValid() && Path.GetSubPathString().IsEmpty() &&
        Package.StartsWith(TEXT("/Game/"), ESearchCase::CaseSensitive) &&
        FPackageName::IsValidLongPackageName(Package) && !Package.Contains(TEXT("..")) &&
        Path.GetAssetName() == FPackageName::GetShortName(Package);
}

bool ValidTransform(const FTransform& Value)
{
    const FVector Scale = Value.GetScale3D();
    return !Value.ContainsNaN() && Value.GetRotation().IsNormalized() &&
        FMath::Abs(Scale.X) > SMALL_NUMBER && FMath::Abs(Scale.Y) > SMALL_NUMBER &&
        FMath::Abs(Scale.Z) > SMALL_NUMBER;
}
}

const FOGCharacterAppearanceWardrobe* UOGCharacterAppearanceDefinition::FindWardrobe(FName Id) const
{
    const FOGCharacterAppearanceWardrobe* Match = nullptr;
    for (const FOGCharacterAppearanceWardrobe& Row : Wardrobes)
    {
        if (Row.WardrobeId != Id) continue;
        if (Match) return nullptr;
        Match = &Row;
    }
    return Match;
}

bool UOGCharacterAppearanceDefinition::ValidateContract(FString& OutError) const
{
    OutError.Reset();
    if (!IdentityId.IsValid() || !VersionId.IsValid() || WardrobeStateJsonField.IsNone() ||
        Wardrobes.IsEmpty() || !IsGameAsset(SharedMotionLibrary.ToSoftObjectPath()))
        return FailAppearanceContract(OutError, TEXT("Appearance needs exact Identity/Version, JSON field, wardrobes and a /Game/ motion library."));

    TSet<FName> WardrobeIds;
    for (const FOGCharacterAppearanceWardrobe& Row : Wardrobes)
    {
        if (Row.WardrobeId.IsNone() || WardrobeIds.Contains(Row.WardrobeId) ||
            Row.ExpectedPartCount <= 0 || Row.Parts.Num() != Row.ExpectedPartCount ||
            Row.RigProfile.IsNone() || Row.AnatomyProfile.IsNone() || Row.OutfitProfile.IsNone())
            return FailAppearanceContract(OutError, TEXT("Duplicate/invalid wardrobe, exact part count or authored motion profiles."));
        WardrobeIds.Add(Row.WardrobeId);
        TSet<FName> Capabilities;
        for (FName Capability : Row.Capabilities)
        {
            if (Capability.IsNone() || Capabilities.Contains(Capability))
                return FailAppearanceContract(OutError, TEXT("Motion capabilities must be explicit, nonempty names without duplicates."));
            Capabilities.Add(Capability);
        }
        TSet<FName> AliasTargets;
        for (const auto& Pair:Row.SourceBoneAliases)
        {
            if (Pair.Key.IsNone() || Pair.Value.IsNone() || AliasTargets.Contains(Pair.Value))
                return FailAppearanceContract(OutError,TEXT("The motion rig needs distinct source and native joint bindings."));
            AliasTargets.Add(Pair.Value);
        }
        for (const auto& Pair:Row.SourceSegmentLengths)
            if (!Row.SourceBoneAliases.Contains(Pair.Key) || !FMath::IsFinite(Pair.Value) || Pair.Value<=SMALL_NUMBER)
                return FailAppearanceContract(OutError,TEXT("Proportional motion requires a bound joint and positive source rest length."));
        TSet<FName> PartIds;
        TSet<FSoftObjectPath> MeshPaths;
        for (const FOGCharacterAppearancePart& Part : Row.Parts)
        {
            if (Part.PartId.IsNone() || PartIds.Contains(Part.PartId) ||
                !IsGameAsset(Part.Mesh.ToSoftObjectPath()) ||
                !IsGameAsset(Part.NativeSkeleton.ToSoftObjectPath()) ||
                MeshPaths.Contains(Part.Mesh.ToSoftObjectPath()) || !ValidTransform(Part.ComponentTransform) ||
                Part.BoneNames.IsEmpty() || Part.BoneNames.Num() != Part.BoneParentIndices.Num() ||
                (!Part.ReferenceLocalTransforms.IsEmpty() && Part.ReferenceLocalTransforms.Num() != Part.BoneNames.Num()))
                return FailAppearanceContract(OutError, TEXT("Invalid part ID, native asset path, transform or complete bone contract."));
            if ((!Part.ParentPartId.IsNone() && !PartIds.Contains(Part.ParentPartId)) ||
                (Part.ParentPartId.IsNone() && !Part.ParentSocket.IsNone()))
                return FailAppearanceContract(OutError,TEXT("A composed part needs an earlier exact parent; root parts cannot declare a part socket."));
            for (const auto& Pair:Part.MaterialOverrides)
                if (Pair.Key.IsNone() || !IsGameAsset(Pair.Value.ToSoftObjectPath()))
                    return FailAppearanceContract(OutError,TEXT("Material override needs a named slot and exact native asset."));
            if ((!Part.PhysicsAsset.IsNull() && !IsGameAsset(Part.PhysicsAsset.ToSoftObjectPath())) ||
                (!Part.QueryBlockingChannels.IsEmpty() && Part.PhysicsAsset.IsNull()) || Part.QueryObjectType>=ECC_MAX)
                return FailAppearanceContract(OutError,TEXT("Body queries require an exact source physics asset and valid object type."));
            if (Part.NativeClothMaxLOD<INDEX_NONE || (!Part.bRequireNativeCloth &&
                (Part.NativeClothMaxLOD!=INDEX_NONE || Part.bSuspendClothInThermalProfile)))
                return FailAppearanceContract(OutError,TEXT("Native cloth fidelity requires an explicit imported cloth consumer and valid LOD."));
            TSet<ECollisionChannel> Channels;
            for (const auto Channel:Part.QueryBlockingChannels)
            {
                if (Channel>=ECC_MAX || Channels.Contains(Channel.GetValue()))
                    return FailAppearanceContract(OutError,TEXT("Authored collision channels must be distinct and valid."));
                Channels.Add(Channel.GetValue());
            }
            PartIds.Add(Part.PartId);
            MeshPaths.Add(Part.Mesh.ToSoftObjectPath());
            TSet<FName> Bones;
            for (int32 Index = 0; Index < Part.BoneNames.Num(); ++Index)
            {
                const int32 Parent = Part.BoneParentIndices[Index];
                if (Part.BoneNames[Index].IsNone() || Bones.Contains(Part.BoneNames[Index]) ||
                    (Index == 0 ? Parent != INDEX_NONE : Parent < 0 || Parent >= Index) ||
                    (!Part.ReferenceLocalTransforms.IsEmpty() && !ValidTransform(Part.ReferenceLocalTransforms[Index])))
                    return FailAppearanceContract(OutError, TEXT("Bone names/parents/rest transforms do not form an exact ordered native hierarchy."));
                Bones.Add(Part.BoneNames[Index]);
            }
            if (!Part.bUsePartSourceRig && (!Part.PartSourceBoneAliases.IsEmpty() || !Part.PartSourceSegmentLengths.IsEmpty() || !Part.ExcludedSourceTracks.IsEmpty()))
                return FailAppearanceContract(OutError,TEXT("Part-scoped source metadata requires explicit activation."));
            if (!FOGNativeArticulation::Validate(Part,nullptr,OutError) ||
                !FOGNativeCharacterDetail::Validate(Part,OutError)) return false;
            const auto& Aliases=Part.bUsePartSourceRig?Part.PartSourceBoneAliases:Row.SourceBoneAliases;
            const auto& Lengths=Part.bUsePartSourceRig?Part.PartSourceSegmentLengths:Row.SourceSegmentLengths;
            TSet<FName> Omitted,Targets;
            for (FName Name:Part.ExcludedSourceTracks)
            {
                if (Name.IsNone() || Omitted.Contains(Name) || Aliases.Contains(Name) || Lengths.Contains(Name))
                    return FailAppearanceContract(OutError,TEXT("Part source exclusions must be distinct and cannot also be mapped."));
                Omitted.Add(Name);
            }
            for (const auto& Pair:Lengths)
                if (!Aliases.Contains(Pair.Key) || !FMath::IsFinite(Pair.Value) || Pair.Value<=SMALL_NUMBER)
                    return FailAppearanceContract(OutError,TEXT("Part segment length requires a measured mapped joint."));
            for (const auto& Pair:Aliases)
            {
                const int32 Target=Part.BoneNames.IndexOfByKey(Pair.Value);
                if (Pair.Key.IsNone() || Targets.Contains(Pair.Value) || Target==INDEX_NONE || (Lengths.Contains(Pair.Key) &&
                    (Part.BoneParentIndices[Target]==INDEX_NONE || (!Part.ReferenceLocalTransforms.IsEmpty() &&
                    Part.ReferenceLocalTransforms[Target].GetTranslation().Size()<=SMALL_NUMBER))))
                    return FailAppearanceContract(OutError,TEXT("An authored motion joint or proportional segment is absent from a native part."));
                Targets.Add(Pair.Value);
            }
            TSet<FName> MotionTags;
            for (FName Tag:Part.MotionTags)
            {
                if (Tag.IsNone() || MotionTags.Contains(Tag))
                    return FailAppearanceContract(OutError,TEXT("Motion selectors require distinct nonempty part tags."));
                MotionTags.Add(Tag);
            }
            TSet<FName> Morphs;
            for (FName Morph : Part.MorphTargets)
            {
                if (Morph.IsNone() || Morphs.Contains(Morph))
                    return FailAppearanceContract(OutError, TEXT("Part morph inventory contains an empty or duplicate name."));
                Morphs.Add(Morph);
            }
            if (!FOGNativeCharacterSurface::Validate(Part,OutError)) return false;
        }
        TSet<FName> PreviewSurfaces;
        for (const auto& Cue:Row.PreviewPerformances)
        {
            if ((Cue.Surface!=TEXT("Lobby") && Cue.Surface!=TEXT("Inspection") && Cue.Surface!=TEXT("Acquisition")) ||
                PreviewSurfaces.Contains(Cue.Surface) || Cue.Action.IsNone() || Cue.MotionContext.IsNone() ||
                Cue.SourceClipId.IsNone() || Cue.RestAction.IsNone()!=Cue.RestSourceClipId.IsNone())
                return FailAppearanceContract(OutError,TEXT("Each live preview surface requires one exact original action and an optional paired rest source."));
            PreviewSurfaces.Add(Cue.Surface);
        }
        for (int32 I=0;I<Row.Equipment.Num();++I)
        {
            const auto& Entry=Row.Equipment[I];
            if (!Entry.SlotId.IsValid() || !Entry.ItemDefinitionId.IsValid() ||
                (!Entry.RankId.IsEmpty() && !Entry.RankId.IsValid()) ||
                (!Entry.QualityId.IsEmpty() && !Entry.QualityId.IsValid()) ||
                !PartIds.Contains(Entry.PartId) || Entry.Socket.IsNone() ||
                !ValidTransform(Entry.SocketTransform) || !IsGameAsset(Entry.Mesh.ToSoftObjectPath()))
                return FailAppearanceContract(OutError,TEXT("A worn accessory requires exact item and slot selectors, a real part/socket, mesh and transform."));
            const auto& Motion=Entry.Suspension;
            const auto Angle=[](float Value){return FMath::IsFinite(Value) && Value>=0.f && Value<=180.f;};
            if ((!Motion.bEnabled && !(Motion==FOGCharacterAccessorySuspension())) ||
                (Motion.bEnabled && (!IsGameAsset(Motion.PhysicalMaterial.ToSoftObjectPath()) ||
                    !Angle(Motion.Swing1Degrees) || !Angle(Motion.Swing2Degrees) || !Angle(Motion.TwistDegrees) ||
                    (Motion.Swing1Degrees==0.f && Motion.Swing2Degrees==0.f && Motion.TwistDegrees==0.f) ||
                    !FMath::IsFinite(Motion.LinearDamping) || Motion.LinearDamping<0.f ||
                    !FMath::IsFinite(Motion.AngularDamping) || Motion.AngularDamping<0.f ||
                    !FMath::IsFinite(Motion.MaximumPinTravelCm) || Motion.MaximumPinTravelCm<=0.f ||
                    Motion.MaximumLOD<INDEX_NONE)))
                return FailAppearanceContract(OutError,TEXT("Wearable suspension needs a pinned physical material, angular limits, damping and a finite support envelope."));
            for (int32 Prior=0;Prior<I;++Prior)
            {
                const auto& Other=Row.Equipment[Prior];
                if (Other.SlotId==Entry.SlotId && Other.ItemDefinitionId==Entry.ItemDefinitionId &&
                    Other.RankId==Entry.RankId && Other.QualityId==Entry.QualityId &&
                    Other.PartId==Entry.PartId && Other.Socket==Entry.Socket)
                    return FailAppearanceContract(OutError,TEXT("A worn accessory has two conflicting visual definitions on the same socket."));
            }
        }
        TSet<FName> MappedMorphs;
        for (const auto& Pair:Row.SourceMorphAliases)
        {
            if (Pair.Key.IsNone() || Pair.Value.IsNone() || MappedMorphs.Contains(Pair.Value) ||
                !Row.Parts.ContainsByPredicate([&](const auto& Part){return Part.MorphTargets.Contains(Pair.Value);}))
                return FailAppearanceContract(OutError,TEXT("Source facial channels require distinct actual native morphs."));
            MappedMorphs.Add(Pair.Value);
        }
        // A joint has one anatomy even when several independent performances
        // contribute to it. Never write the root or a directly simulated body.
        TMap<FName,TMap<FName,FOGSharedPoseJointLimit>> Limits;
        const auto AdmitJoint=[&](FName PartId,const FOGSharedPoseJointLimit& Limit)
        {
            const auto* Part=Row.Parts.FindByPredicate([&](const auto& P){return P.PartId==PartId;});
            FQuat Rest=FQuat::Identity;
            if (!Part || Limit.Bone.IsNone() || Part->BoneNames.IndexOfByKey(Limit.Bone)<=0 ||
                Part->ArticulatedBranches.ContainsByPredicate([&](const auto& B){return B.DrivenBodies.Contains(Limit.Bone);}) ||
                !FOGSharedPoseMath::ConstrainRotation(FQuat::Identity,Limit,Rest,OutError) ||
                !Rest.Equals(FQuat::Identity)) return false;
            auto& Bound=Limits.FindOrAdd(PartId);
            if (const auto* Other=Bound.Find(Limit.Bone))
                return Other->TwistAxis.Equals(Limit.TwistAxis) && Other->MaximumSwingDegrees==Limit.MaximumSwingDegrees &&
                    Other->MinimumTwistDegrees==Limit.MinimumTwistDegrees && Other->MaximumTwistDegrees==Limit.MaximumTwistDegrees;
            Bound.Add(Limit.Bone,Limit);
            return true;
        };
        TMap<FName,TSet<FName>> Eyes;
        for (const auto& Gaze:Row.GazeJoints)
        {
            if (!AdmitJoint(Gaze.PartId,Gaze.Limit) || !Gaze.LocalAimAxis.IsFinite() ||
                !Gaze.LocalAimAxis.IsNormalized() || !FMath::IsFinite(Gaze.Weight) || Gaze.Weight<=0 || Gaze.Weight>1 ||
                Eyes.FindOrAdd(Gaze.PartId).Contains(Gaze.Limit.Bone))
                return FailAppearanceContract(OutError,TEXT("A gaze effector requires a unique supported joint, axis and anatomical limit."));
            Eyes.FindOrAdd(Gaze.PartId).Add(Gaze.Limit.Bone);
        }
        TSet<FName> Semantics;
        for (const FOGCharacterSemanticExpression& Expression : Row.Expressions)
        {
            if (Expression.Semantic.IsNone() || Semantics.Contains(Expression.Semantic) ||
                (Expression.Morphs.IsEmpty() && Expression.Joints.IsEmpty()))
                return FailAppearanceContract(OutError, TEXT("Expression semantics require unique names and explicit mappings."));
            Semantics.Add(Expression.Semantic);
            TMap<FName,TSet<FName>> Joints;
            for (const auto& Joint:Expression.Joints)
            {
                if (!AdmitJoint(Joint.PartId,Joint.Limit) || !Joint.LocalDelta.IsValid() ||
                    !Joint.LocalDelta.GetScale3D().Equals(FVector::OneVector) ||
                    Joint.LocalDelta.Equals(FTransform::Identity) ||
                    Joints.FindOrAdd(Joint.PartId).Contains(Joint.Limit.Bone))
                    return FailAppearanceContract(OutError,TEXT("A facial performance requires a unique, compatible nonroot joint and measured local offset."));
                Joints.FindOrAdd(Joint.PartId).Add(Joint.Limit.Bone);
            }
            TMap<FName, TSet<FName>> Targets;
            for (const FOGCharacterExpressionMorph& Binding : Expression.Morphs)
            {
                const FOGCharacterAppearancePart* Part = Row.Parts.FindByPredicate(
                    [&Binding](const FOGCharacterAppearancePart& Candidate) { return Candidate.PartId == Binding.PartId; });
                if (!Part || !Part->MorphTargets.Contains(Binding.Morph) ||
                    !FMath::IsFinite(Binding.Scale) || Binding.Scale < -1.f || Binding.Scale > 1.f ||
                    Targets.FindOrAdd(Binding.PartId).Contains(Binding.Morph))
                    return FailAppearanceContract(OutError, TEXT("Expression mapping references a missing/duplicate exact part morph or invalid scale."));
                Targets.FindOrAdd(Binding.PartId).Add(Binding.Morph);
            }
        }
    }
    const FOGCharacterAppearanceWardrobe* Default = FindWardrobe(SafeDefaultWardrobe);
    if (!Default || Default->bMatureAppearance)
        return FailAppearanceContract(OutError, TEXT("Safe default must identify a non-mature row in the same wardrobe array."));
    for (const FOGCharacterAppearanceWardrobe& Row : Wardrobes)
    {
        const FOGCharacterAppearanceWardrobe* Fallback = FindWardrobe(Row.SafePrivacyFallback);
        if (!Fallback || Fallback->bMatureAppearance)
            return FailAppearanceContract(OutError, TEXT("Every wardrobe needs a direct non-mature privacy fallback in the same array."));
    }
    return true;
}

const FOGCharacterAppearanceWardrobe* UOGCharacterAppearanceDefinition::ResolveRenderedWardrobe(
    FName Requested, bool bSfw, FString& OutError) const
{
    if (!ValidateContract(OutError)) return nullptr;
    const FOGCharacterAppearanceWardrobe* Row = FindWardrobe(Requested);
    if (!Row)
    {
        OutError = TEXT("Requested wardrobe was not authored for this exact Identity/Version.");
        return nullptr;
    }
    return bSfw && Row->bMatureAppearance ? FindWardrobe(Row->SafePrivacyFallback) : Row;
}
