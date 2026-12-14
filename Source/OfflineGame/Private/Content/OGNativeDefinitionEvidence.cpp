#include "OGNativeDefinitionEvidence.h"
#if WITH_EDITOR
#include "Characters/OGCharacterAppearanceDefinition.h"
#include "Runtime/OGNarrativePresentation.h"
#include "UI/OGNativePresentationBackdrop.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "Dom/JsonObject.h"

namespace
{
using FRows=TArray<TSharedPtr<FJsonValue>>;
void Add(FRows& Out,const TSharedPtr<FJsonObject>& Object) { Out.Add(MakeShared<FJsonValueObject>(Object)); }
FRows Names(const TArray<FName>& Values)
{ FRows Out; for (const auto Value:Values) Out.Add(MakeShared<FJsonValueString>(Value.ToString())); return Out; }
FRows FacialVector(const FVector& V)
{
    return { MakeShared<FJsonValueNumber>(V.X),MakeShared<FJsonValueNumber>(V.Y),MakeShared<FJsonValueNumber>(V.Z) };
}
TSharedPtr<FJsonObject> FacialLimit(FName PartId,const FOGSharedPoseJointLimit& Limit)
{
    auto Entry=MakeShared<FJsonObject>();
    Entry->SetStringField(TEXT("part_id"),PartId.ToString());
    Entry->SetStringField(TEXT("bone"),Limit.Bone.ToString());
    Entry->SetArrayField(TEXT("twist_axis"),FacialVector(Limit.TwistAxis));
    Entry->SetNumberField(TEXT("maximum_swing_degrees"),Limit.MaximumSwingDegrees);
    Entry->SetNumberField(TEXT("minimum_twist_degrees"),Limit.MinimumTwistDegrees);
    Entry->SetNumberField(TEXT("maximum_twist_degrees"),Limit.MaximumTwistDegrees);
    return Entry;
}
TSharedPtr<FJsonObject> Fields(const UDataAsset* Asset)
{
    auto Out=MakeShared<FJsonObject>();
    if (const auto* Definition=Cast<UOGReusableDefinition>(Asset))
    {
        FName Slot;
        if (const auto* Base=Definition->GetPinnedEditionBase(Slot))
        {
            auto Projection=MakeShared<FJsonObject>();
            Projection->SetStringField(TEXT("system"),Base->System.ToString().ToLower());
            Projection->SetStringField(TEXT("id"),Base->Id.ToString());
            Projection->SetNumberField(TEXT("version"),Base->MinimumVersion);
            Projection->SetStringField(TEXT("slot"),Slot.ToString().ToLower());
            Out->SetObjectField(TEXT("standard_edition"),Projection);
        }
    }
    if (const auto* Scene=Cast<UOGNativePresentationDefinition>(Asset); Scene && !Scene->BackgroundMasterSha256.IsEmpty())
    {
        Out->SetStringField(TEXT("background"),Scene->Background.ToSoftObjectPath().ToString());
        Out->SetStringField(TEXT("background_master_sha256"),Scene->BackgroundMasterSha256);
        Out->SetNumberField(TEXT("background_max_edge"),Scene->BackgroundMaxEdge);
        Out->SetStringField(TEXT("purpose"),Scene->Purpose.ToString().ToLower());
        Out->SetNumberField(TEXT("priority"),Scene->Priority);
        Out->SetBoolField(TEXT("privacy_safe"),Scene->bSafeForPrivacyPresentation);
    }
    if (const auto* Voice=Cast<UOGNarrativePresentationDefinition>(Asset); Voice && Voice->StandardEdition.Id.IsValid())
    {
        Out->SetStringField(TEXT("original_source_reference"),Voice->OriginalSourceReference);
        Out->SetNumberField(TEXT("recorded_cues"),Voice->Cues.Num());
    }
    if (const auto* Visual=Cast<UOGGate12CharacterVisualCatalog>(Asset))
    {
        FRows Rows;
        for (const auto& Entry:Visual->Entries)
        {
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("identity_id"),Entry.IdentityId.ToString());
            Row->SetStringField(TEXT("version_id"),Entry.VersionId.ToString());
            Row->SetStringField(TEXT("original_artwork_2d"),Entry.OriginalArtwork2D.ToSoftObjectPath().ToString());
            Row->SetStringField(TEXT("approved_sfw_artwork_2d"),Entry.ApprovedSfwArtwork2D.ToSoftObjectPath().ToString());
            Row->SetStringField(TEXT("genuine_character_preview_class"),Entry.GenuineCharacterPreviewClass.ToSoftObjectPath().ToString());
            Row->SetStringField(TEXT("approved_world_playable_class"),Entry.ApprovedWorldPlayableClass.ToSoftObjectPath().ToString());
            Row->SetStringField(TEXT("wardrobe_state_json_field"),Entry.WardrobeStateJsonField.ToString());
            Row->SetArrayField(TEXT("approved_wardrobe_choices"),Names(Entry.ApprovedWardrobeChoices)); Add(Rows,Row);
        }
        Out->SetArrayField(TEXT("entries"),Rows);
    }
    if (const auto* Appearance=Cast<UOGCharacterAppearanceDefinition>(Asset))
    {
        Out->SetStringField(TEXT("identity_id"),Appearance->IdentityId.ToString());
        Out->SetStringField(TEXT("version_id"),Appearance->VersionId.ToString());
        Out->SetStringField(TEXT("wardrobe_state_json_field"),Appearance->WardrobeStateJsonField.ToString());
        Out->SetStringField(TEXT("safe_default_wardrobe"),Appearance->SafeDefaultWardrobe.ToString());
        Out->SetStringField(TEXT("shared_motion_library"),Appearance->SharedMotionLibrary.ToSoftObjectPath().ToString());
        FRows Wardrobes;
        for (const auto& Wardrobe:Appearance->Wardrobes)
        {
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("wardrobe_id"),Wardrobe.WardrobeId.ToString());
            Row->SetNumberField(TEXT("expected_part_count"),Wardrobe.ExpectedPartCount);
            Row->SetBoolField(TEXT("mature_appearance"),Wardrobe.bMatureAppearance);
            Row->SetStringField(TEXT("safe_privacy_fallback"),Wardrobe.SafePrivacyFallback.ToString());
            Row->SetStringField(TEXT("rig_profile"),Wardrobe.RigProfile.ToString());
            Row->SetStringField(TEXT("anatomy_profile"),Wardrobe.AnatomyProfile.ToString());
            Row->SetStringField(TEXT("outfit_profile"),Wardrobe.OutfitProfile.ToString());
            Row->SetArrayField(TEXT("capabilities"),Names(Wardrobe.Capabilities)); FRows Parts,Expressions;
            for (const auto& Part:Wardrobe.Parts)
            {
                auto Item=MakeShared<FJsonObject>();
                Item->SetStringField(TEXT("part_id"),Part.PartId.ToString());
                Item->SetStringField(TEXT("mesh"),Part.Mesh.ToSoftObjectPath().ToString());
                Item->SetStringField(TEXT("native_skeleton"),Part.NativeSkeleton.ToSoftObjectPath().ToString());
                // Optional evidence keys preserve old measured receipt shapes for legacy assets.
                if (Part.bUsePartSourceRig)
                {
                    auto Rig=MakeShared<FJsonObject>(); auto Aliases=MakeShared<FJsonObject>(); auto Lengths=MakeShared<FJsonObject>();
                    for (const auto& Pair:Part.PartSourceBoneAliases) Aliases->SetStringField(Pair.Key.ToString(),Pair.Value.ToString());
                    for (const auto& Pair:Part.PartSourceSegmentLengths) Lengths->SetNumberField(Pair.Key.ToString(),Pair.Value);
                    Rig->SetObjectField(TEXT("aliases"),Aliases); Rig->SetObjectField(TEXT("measured_segment_lengths_cm"),Lengths);
                    Rig->SetArrayField(TEXT("excluded_tracks"),Names(Part.ExcludedSourceTracks)); Item->SetObjectField(TEXT("part_source_rig"),Rig);
                }
                if (!Part.ParentPartId.IsNone())
                {
                    Item->SetStringField(TEXT("parent_part_id"),Part.ParentPartId.ToString());
                    Item->SetStringField(TEXT("parent_socket"),Part.ParentSocket.ToString());
                }
                if (!Part.MaterialOverrides.IsEmpty())
                {
                    auto Material=MakeShared<FJsonObject>();
                    for (const auto& Pair:Part.MaterialOverrides) Material->SetStringField(Pair.Key.ToString(),Pair.Value.ToSoftObjectPath().ToString());
                    Item->SetObjectField(TEXT("material_overrides"),Material);
                }
                if (!Part.SurfaceChannels.IsEmpty())
                {
                    FRows Channels;
                    for (const auto& Channel:Part.SurfaceChannels)
                    {
                        auto Source=MakeShared<FJsonObject>();
                        Source->SetStringField(TEXT("signal"),StaticEnum<EOGCharacterSurfaceSignal>()->GetNameStringByValue(static_cast<int64>(Channel.Signal)));
                        Source->SetStringField(TEXT("state"),Channel.StateId.ToString());
                        Source->SetStringField(TEXT("slot"),Channel.SlotId.ToString());
                        Source->SetStringField(TEXT("material_slot"),Channel.MaterialSlot.ToString());
                        Source->SetStringField(TEXT("scalar"),Channel.Scalar.ToString());
                        Source->SetStringField(TEXT("morph"),Channel.Morph.ToString());
                        Source->SetNumberField(TEXT("at_zero"),Channel.AtZero);
                        Source->SetNumberField(TEXT("at_full"),Channel.AtFull);
                        Add(Channels,Source);
                    }
                    Item->SetArrayField(TEXT("surface_channels"),MoveTemp(Channels));
                }
                if (!Part.ImportedDetail.Levels.IsEmpty())
                {
                    const auto& Import=Part.ImportedDetail;
                    const auto& Budget=Part.PhoneDetail;
                    auto Detail=MakeShared<FJsonObject>();
                    Detail->SetStringField(TEXT("scope"),TEXT("imported_native_render_data_not_android_cook"));
                    Detail->SetArrayField(TEXT("attachment_offset_cm"),FacialVector(Part.ComponentTransform.GetTranslation()));
                    Detail->SetArrayField(TEXT("attachment_scale"),FacialVector(Part.ComponentTransform.GetScale3D()));
                    const auto Rotation=Part.ComponentTransform.GetRotation();
                    Detail->SetArrayField(TEXT("attachment_xyzw"),{MakeShared<FJsonValueNumber>(Rotation.X),
                        MakeShared<FJsonValueNumber>(Rotation.Y),MakeShared<FJsonValueNumber>(Rotation.Z),
                        MakeShared<FJsonValueNumber>(Rotation.W)});
                    Detail->SetArrayField(TEXT("bounds_origin_cm"),FacialVector(Import.BoundsOriginCm));
                    Detail->SetArrayField(TEXT("bounds_extent_cm"),FacialVector(Import.BoundsExtentCm));
                    FRows Materials,Textures,Levels;
                    for (const auto& Source:Import.Materials) Materials.Add(MakeShared<FJsonValueString>(Source));
                    for (const auto& Source:Import.Textures) Textures.Add(MakeShared<FJsonValueString>(Source));
                    Detail->SetArrayField(TEXT("materials"),MoveTemp(Materials));
                    Detail->SetArrayField(TEXT("textures"),MoveTemp(Textures));
                    Detail->SetNumberField(TEXT("largest_texture_2d_side"),Import.LargestTexture2DSide);
                    Detail->SetStringField(TEXT("unique_texture_2d_texels"),LexToString(Import.UniqueTexture2DTexels));
                    for (const auto& MeshLevel:Import.Levels)
                    {
                        auto Source=MakeShared<FJsonObject>();
                        Source->SetNumberField(TEXT("level"),MeshLevel.Level);
                        Source->SetNumberField(TEXT("vertices"),MeshLevel.Vertices);
                        Source->SetNumberField(TEXT("triangles"),MeshLevel.Triangles);
                        Source->SetNumberField(TEXT("sections"),MeshLevel.Sections);
                        Source->SetNumberField(TEXT("max_section_bones"),MeshLevel.BonesPerSection);
                        Source->SetNumberField(TEXT("max_influences"),MeshLevel.Influences);
                        Source->SetNumberField(TEXT("required_bones"),MeshLevel.RequiredBones);
                        Source->SetNumberField(TEXT("cloth_sections"),MeshLevel.ClothSections);
                        Source->SetNumberField(TEXT("morph_channels"),MeshLevel.MorphChannels);
                        Source->SetBoolField(TEXT("retains_bindings"),MeshLevel.bRetainsBindings);
                        Source->SetStringField(TEXT("layout_witness"),MeshLevel.LayoutDigest);
                        Add(Levels,Source);
                    }
                    Detail->SetArrayField(TEXT("levels"),MoveTemp(Levels));
                    if (Budget.HasBudget())
                    {
                        auto Limit=MakeShared<FJsonObject>();
                        Limit->SetStringField(TEXT("max_vertices"),LexToString(Budget.MaximumVertices));
                        Limit->SetStringField(TEXT("max_triangles"),LexToString(Budget.MaximumTriangles));
                        Limit->SetNumberField(TEXT("max_sections"),Budget.MaximumSections);
                        Limit->SetNumberField(TEXT("max_section_bones"),Budget.MaximumBonesPerSection);
                        Limit->SetNumberField(TEXT("max_influences"),Budget.MaximumInfluences);
                        Limit->SetBoolField(TEXT("reduce_offscreen"),Budget.bReduceOffscreen);
                        Limit->SetNumberField(TEXT("recovery_seconds"),Budget.RecoverySeconds);
                        Detail->SetObjectField(TEXT("pressure_budget"),Limit);
                    }
                    Item->SetObjectField(TEXT("measured_detail"),Detail);
                }
                if (Part.bRequireNativeCloth)
                {
                    Item->SetBoolField(TEXT("requires_native_cloth"),true);
                    Item->SetNumberField(TEXT("native_cloth_max_lod"),Part.NativeClothMaxLOD);
                    Item->SetBoolField(TEXT("suspend_cloth_offscreen"),Part.bSuspendClothOffscreen);
                    if (Part.bSuspendClothInThermalProfile) Item->SetBoolField(TEXT("suspend_cloth_thermal"),true);
                }
                if (!Part.ArticulatedBranches.IsEmpty())
                {
                    FRows Branches;
                    for (const auto& Branch:Part.ArticulatedBranches)
                    {
                        auto Source=MakeShared<FJsonObject>();
                        Source->SetStringField(TEXT("root"),Branch.RootBone.ToString());
                        Source->SetStringField(TEXT("anchor"),Branch.AnchorBody.ToString());
                        Source->SetArrayField(TEXT("bodies"),Names(Branch.DrivenBodies));
                        Source->SetArrayField(TEXT("constraints"),Names(Branch.Constraints));
                        Source->SetNumberField(TEXT("weight"),Branch.PhysicsWeight);
                        Source->SetNumberField(TEXT("blend_seconds"),Branch.BlendSeconds);
                        Source->SetNumberField(TEXT("maximum_lod"),Branch.MaximumLOD);
                        Source->SetBoolField(TEXT("suspend_offscreen"),Branch.bSuspendOffscreen);
                        Source->SetBoolField(TEXT("suspend_thermal"),Branch.bSuspendInThermalProfile);
                        Branches.Add(MakeShared<FJsonValueObject>(Source));
                    }
                    Item->SetArrayField(TEXT("articulated_branches"),MoveTemp(Branches));
                }
                if (!Part.PhysicsAsset.IsNull())
                {
                    Item->SetStringField(TEXT("physics_asset"),Part.PhysicsAsset.ToSoftObjectPath().ToString());
                    FRows Channels; for (const auto Channel:Part.QueryBlockingChannels) Channels.Add(MakeShared<FJsonValueNumber>(static_cast<int32>(Channel.GetValue())));
                    Item->SetArrayField(TEXT("query_blocking_channels"),Channels);
                    Item->SetNumberField(TEXT("query_object_type"),static_cast<int32>(Part.QueryObjectType.GetValue()));
                }
                Item->SetArrayField(TEXT("bone_names"),Names(Part.BoneNames));
                Item->SetArrayField(TEXT("morph_targets"),Names(Part.MorphTargets)); FRows Parents;
                for (const auto Parent:Part.BoneParentIndices) Parents.Add(MakeShared<FJsonValueNumber>(Parent));
                Item->SetArrayField(TEXT("bone_parent_indices"),Parents); Add(Parts,Item);
            }
            if (!Wardrobe.Equipment.IsEmpty())
            {
                FRows Accessories;
                for (const auto& Attachment:Wardrobe.Equipment)
                {
                    auto Item=MakeShared<FJsonObject>();
                    Item->SetStringField(TEXT("slot_id"),Attachment.SlotId.ToString());
                    Item->SetStringField(TEXT("item_definition_id"),Attachment.ItemDefinitionId.ToString());
                    Item->SetStringField(TEXT("rank_id"),Attachment.RankId.ToString());
                    Item->SetStringField(TEXT("quality_id"),Attachment.QualityId.ToString());
                    Item->SetStringField(TEXT("part_id"),Attachment.PartId.ToString());
                    Item->SetStringField(TEXT("socket"),Attachment.Socket.ToString());
                    Item->SetStringField(TEXT("mesh"),Attachment.Mesh.ToSoftObjectPath().ToString());
                    const auto T=Attachment.SocketTransform.GetTranslation();
                    const auto Q=Attachment.SocketTransform.GetRotation();
                    const auto S=Attachment.SocketTransform.GetScale3D();
                    FRows Placement;
                    for (const double V:{T.X,T.Y,T.Z,Q.X,Q.Y,Q.Z,Q.W,S.X,S.Y,S.Z})
                        Placement.Add(MakeShared<FJsonValueNumber>(V));
                    const auto& Suspend=Attachment.Suspension;
                    if (Suspend.bEnabled)
                    {
                        auto Options=MakeShared<FJsonObject>();
                        Options->SetStringField(TEXT("physical_material"),Suspend.PhysicalMaterial.ToSoftObjectPath().ToString());
                        Options->SetNumberField(TEXT("swing1_degrees"),Suspend.Swing1Degrees);
                        Options->SetNumberField(TEXT("swing2_degrees"),Suspend.Swing2Degrees);
                        Options->SetNumberField(TEXT("twist_degrees"),Suspend.TwistDegrees);
                        Options->SetNumberField(TEXT("linear_damping"),Suspend.LinearDamping);
                        Options->SetNumberField(TEXT("angular_damping"),Suspend.AngularDamping);
                        Options->SetNumberField(TEXT("maximum_pin_travel_cm"),Suspend.MaximumPinTravelCm);
                        Options->SetBoolField(TEXT("collide_world_static"),Suspend.bCollideWorldStatic);
                        Options->SetNumberField(TEXT("maximum_lod"),Suspend.MaximumLOD);
                        Options->SetBoolField(TEXT("suspend_offscreen"),Suspend.bSuspendOffscreen);
                        Options->SetBoolField(TEXT("suspend_thermal"),Suspend.bSuspendInThermalProfile);
                        Item->SetObjectField(TEXT("native_suspension"),Options);
                    }
                    Item->SetArrayField(TEXT("local_xyz_quat_xyzw_scale_xyz"),Placement); Add(Accessories,Item);
                }
                Row->SetArrayField(TEXT("equipment_attachments"),Accessories);
            }
            if (!Wardrobe.PreviewPerformances.IsEmpty())
            {
                FRows Performances;
                for (const auto& Cue:Wardrobe.PreviewPerformances)
                {
                    auto Item=MakeShared<FJsonObject>();
                    Item->SetStringField(TEXT("surface"),Cue.Surface.ToString());
                    Item->SetStringField(TEXT("action"),Cue.Action.ToString());
                    Item->SetStringField(TEXT("motion_context"),Cue.MotionContext.ToString());
                    Item->SetStringField(TEXT("source_clip_id"),Cue.SourceClipId.ToString());
                    if (!Cue.RestAction.IsNone())
                    {
                        Item->SetStringField(TEXT("rest_action"),Cue.RestAction.ToString());
                        Item->SetStringField(TEXT("rest_source_clip_id"),Cue.RestSourceClipId.ToString());
                    }
                    Add(Performances,Item);
                }
                Row->SetArrayField(TEXT("preview_performances"),Performances);
            }
            for (const auto& Expression:Wardrobe.Expressions)
            {
                auto Item=MakeShared<FJsonObject>(); Item->SetStringField(TEXT("semantic"),Expression.Semantic.ToString()); FRows Morphs;
                for (const auto& Morph:Expression.Morphs)
                {
                    auto Mapping=MakeShared<FJsonObject>();
                    Mapping->SetStringField(TEXT("part_id"),Morph.PartId.ToString());
                    Mapping->SetStringField(TEXT("morph"),Morph.Morph.ToString());
                    Mapping->SetNumberField(TEXT("scale"),Morph.Scale); Add(Morphs,Mapping);
                }
                if (!Expression.Joints.IsEmpty())
                {
                    FRows Joints;
                    for (const auto& Joint:Expression.Joints)
                    {
                        auto Source=FacialLimit(Joint.PartId,Joint.Limit);
                        Source->SetArrayField(TEXT("local_translation"),FacialVector(Joint.LocalDelta.GetTranslation()));
                        const auto Q=Joint.LocalDelta.GetRotation();
                        auto Rotation=FacialVector(FVector(Q.X,Q.Y,Q.Z)); Rotation.Add(MakeShared<FJsonValueNumber>(Q.W));
                        Source->SetArrayField(TEXT("local_rotation_xyzw"),MoveTemp(Rotation));
                        Add(Joints,Source);
                    }
                    Item->SetArrayField(TEXT("joints"),MoveTemp(Joints));
                }
                Item->SetArrayField(TEXT("morphs"),Morphs); Add(Expressions,Item);
            }
            if (!Wardrobe.GazeJoints.IsEmpty())
            {
                FRows Gaze;
                for (const auto& Joint:Wardrobe.GazeJoints)
                {
                    auto Source=FacialLimit(Joint.PartId,Joint.Limit);
                    Source->SetArrayField(TEXT("local_axis"),FacialVector(Joint.LocalAimAxis));
                    Source->SetNumberField(TEXT("weight"),Joint.Weight);
                    Add(Gaze,Source);
                }
                Row->SetArrayField(TEXT("gaze_joints"),MoveTemp(Gaze));
            }
            Row->SetArrayField(TEXT("parts"),Parts); Row->SetArrayField(TEXT("expressions"),Expressions); Add(Wardrobes,Row);
        }
        Out->SetArrayField(TEXT("wardrobes"),Wardrobes);
    }
    return Out;
}
}
TSharedPtr<FJsonObject> OGExportProducedBundle(const UOGDefinitionBundle& Bundle,
    const TMap<FString,TArray<FOGDefinitionReference>>& Required,
    const TMap<FString,TArray<FOGDefinitionReference>>& Observed,const TArray<FString>& NativeReferences)
{
    auto Out=MakeShared<FJsonObject>(); auto Description=MakeShared<FJsonObject>(); FRows Bundles,Entries,Dependencies,Catalogs;
    Description->SetStringField(TEXT("asset"),Bundle.GetPathName());
    Description->SetStringField(TEXT("bundle_id"),Bundle.BundleId.ToString()); Description->SetNumberField(TEXT("version"),Bundle.Version);
    for (const auto& Dependency:Bundle.Dependencies)
    {
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("bundle_id"),Dependency.BundleId.ToString());
        Row->SetNumberField(TEXT("minimum_version"),Dependency.MinimumVersion); Add(Dependencies,Row);
    }
    FRows Native;
    for (const auto& Path:NativeReferences) if (Path.StartsWith(TEXT("/Game/"))) Native.Add(MakeShared<FJsonValueString>(Path));
    for (const auto& Entry:Bundle.Assets)
    {
        const auto* Asset=Entry.Asset.Get(); if (!Asset) return {};
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("asset"),Asset->GetPathName()); Row->SetStringField(TEXT("class"),Asset->GetClass()->GetName());
        Row->SetStringField(TEXT("system"),Entry.System.ToString().ToLower()); Row->SetStringField(TEXT("id"),Entry.Id.ToString());
        Row->SetNumberField(TEXT("version"),Entry.Version); Row->SetObjectField(TEXT("fields"),Fields(Asset));
        Row->SetArrayField(TEXT("native_references"),Native);
        for (int32 Kind=0;Kind<2;++Kind)
        {
            const auto* References=(Kind?Observed:Required).Find(Entry.System.ToString().ToLower()+TEXT("|")+Entry.Id.ToString());
            if (!References) return {};
            TMap<FString,FOGDefinitionReference> Unique;
            for (const auto& Reference:*References)
            {
                const FString Key=Reference.System.ToString().ToLower()+TEXT("|")+Reference.Id.ToString();
                if (const auto* Existing=Unique.Find(Key); !Existing || Existing->MinimumVersion<Reference.MinimumVersion) Unique.Add(Key,Reference);
            }
            TArray<FString> Keys; Unique.GetKeys(Keys); Keys.Sort(); FRows Edges;
            for (const auto& Key:Keys)
            {
                const auto& Reference=Unique.FindChecked(Key); auto Edge=MakeShared<FJsonObject>();
                Edge->SetStringField(TEXT("system"),Reference.System.ToString().ToLower()); Edge->SetStringField(TEXT("id"),Reference.Id.ToString());
                Edge->SetNumberField(TEXT("minimum_version"),Reference.MinimumVersion); Add(Edges,Edge);
            }
            Row->SetArrayField(Kind?TEXT("observed_dependencies"):TEXT("dependencies"),Edges);
        }
        Add(Entries,Row);
    }
    for (const auto& Catalog:Bundle.Catalogs)
    {
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("system"),Catalog.System.ToString());
        Row->SetStringField(TEXT("json"),Catalog.Json); Add(Catalogs,Row);
    }
    Description->SetArrayField(TEXT("assets"),Entries); Description->SetArrayField(TEXT("dependencies"),Dependencies);
    Description->SetArrayField(TEXT("catalogs"),Catalogs); Add(Bundles,Description); Out->SetArrayField(TEXT("bundles"),Bundles); return Out;
}
#endif
