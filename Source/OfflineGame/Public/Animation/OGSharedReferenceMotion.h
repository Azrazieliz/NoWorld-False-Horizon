#pragma once

#include "CoreMinimal.h"
#include "Animation/OGSharedMotionLibrary.h"

class USkeletalMeshComponent;
class USkeletalMesh;

/** A source track shared by every connected character; no target Skeleton or wardrobe. */
struct OFFLINEGAME_API FOGReferenceMotionTrack
{
    FName Bone;
    FName CalibrationBone; // Original decoder's measured native target identity.
    TArray<FName> Aliases;
    TArray<FQuat> Rotations;
    TArray<FVector> Translations;
    TArray<FVector> Scales;
};
struct OFFLINEGAME_API FOGReferenceMotionClip
{
    FName Id;
    float Rate = 0;
    float Duration = 0;
    int32 Frames = 0;
    TArray<FOGReferenceMotionTrack> Tracks;
    int64 ResidentBytes = 0;
    /** Exact checked payload identity. This is a consistency witness, not a
     * rights receipt, source qualification or substitute for admission. */
    FString PayloadDigest;
    /** Declared bundle and exact signed object coordinate, cross-checked
     * against both the stable source ID and the installed manifest. */
    FString SourceBundleSha256,SourcePathId;
    bool bRelativePoseOnly=false;
    /** Sample original reference-local deltas. Missing channels preserve the target reference pose. */
    FTransform Sample(int32 Track, double Seconds) const;
};

/** Shared canonical component-space reference orientations from the actual calibration Skeleton. */
struct OFFLINEGAME_API FOGReferenceCalibrationBasis
{
    TMap<FName, int32> Bones;
    TArray<int32> Parents;
    TArray<FQuat> ComponentRotations;
};
struct OFFLINEGAME_API FOGReferenceBoneConnection
{
    int32 Bone = INDEX_NONE;
    FQuat RotationBasis = FQuat::Identity;
    FQuat TranslationBasis = FQuat::Identity;
    bool bScaleAxesMatch = true;
    double TranslationScale = 1.;
    // Explicit, part-scoped authored omission; never a failed mapping fallback.
    bool bExcluded = false;
};

/** One adapter per actual character part/rig. Clips never contain character indices. */
struct OFFLINEGAME_API FOGReferenceRigAdapter
{
    TWeakObjectPtr<USkeletalMesh> Mesh;
    TMap<FName, int32> Bones;
    TArray<FTransform> ReferencePose;
    TArray<int32> Parents;
    TArray<FQuat> ComponentRotations;
    mutable TSharedPtr<const FOGReferenceCalibrationBasis, ESPMode::ThreadSafe> Calibration;
    bool Bind(USkeletalMeshComponent* Part, FString& Error);
    bool Map(const FOGReferenceMotionClip& Clip, const TMap<FName, FName>& Aliases,
        TArray<FOGReferenceBoneConnection>& OutConnections,FString& Error,FOGOptionalPackageHost* Host=nullptr,
        const TMap<FName,double>* SourceLengths=nullptr,const TArray<FName>* ExcludedTracks=nullptr) const;
    bool Evaluate(const FOGReferenceMotionClip& Clip, const TArray<FOGReferenceBoneConnection>& Connections,
        double Seconds, TArray<FTransform>& OutPose) const;
    /** Value-only counterpart for native feature construction workers. The
     * caller already owns the exact mapped source and native reference pose. */
    static bool EvaluateMapped(const FOGReferenceMotionClip& Clip,const TArray<FOGReferenceBoneConnection>& Connections,
        const TArray<FTransform>& Reference,double Seconds,TArray<FTransform>& OutPose);
};

/** Offline shared source registry, lazy bounded cache and semantic routing.
 * Source files are loaded once globally, independently of actor/Version/outfit. */
class OFFLINEGAME_API FOGSharedReferenceLibrary
{
public:
    /** Read independent, exact original reference-pose provenance without loading character assets. */
    static bool DecodeCalibration(const FString& Json,const FString& ExpectedSource,
        FOGReferenceCalibrationBasis& Out,FString& Error);
    static bool ValidateManifestJson(const FString& Json,FString& Error,bool RequireInstalledPackets=false);
    /** Installer hook after original source packets or their mounted catalog become available. */
    static void RefreshInstalledSources(FOGOptionalPackageHost* Host=nullptr);
    static uint64 GetSourceRevision(FOGOptionalPackageHost* Host=nullptr);
    static TSharedPtr<const FOGReferenceMotionClip, ESPMode::ThreadSafe> Load(FName Id, FString& Error,
        FOGOptionalPackageHost* Host=nullptr,TUniquePtr<FOGDefinitionConsumerLease>* OutLease=nullptr);
    static TSharedPtr<const FOGReferenceMotionClip, ESPMode::ThreadSafe> Decode(
        const TArray<uint8>& Bytes, FString& Error);
    static TArray<FOGSharedMotionEntry> Find(FName Action, FName Context, FName Rig,
        FName Anatomy, const TArray<FName>& Capabilities,int32 Count,FName Role,FOGOptionalPackageHost* Host=nullptr);
    static TArray<FName> GetClipIds(FOGOptionalPackageHost* Host=nullptr);
    static FName CanonicalId(FName ExistingSourceId,FOGOptionalPackageHost* Host=nullptr);
    static void TrimCache(int64 BudgetBytes = 128ll * 1024 * 1024);
};
