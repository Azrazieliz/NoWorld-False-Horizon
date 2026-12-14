#pragma once

#include "Characters/OGCharacterAppearanceDefinition.h"

class USkeletalMeshComponent;
struct FOGPerformanceTelemetrySnapshot;

/** Per-published-assembly render controls, independent of the canonical
 * body, collision, pose, source ownership and gameplay scheduling. */
struct FOGNativeCharacterDetail
{
    static bool Validate(const FOGCharacterAppearancePart& Part,FString& Error);
#if WITH_EDITOR
    static bool MeasureImport(FOGCharacterAppearancePart& Part,USkeletalMesh& Mesh,FString& Error);
#endif
    bool Prepare(const FOGCharacterAppearancePart& Part,USkeletalMesh& Mesh,FString& Error);
    bool SamePreparation(const FOGNativeCharacterDetail& Other) const;
    void Update(const TArray<TObjectPtr<USkeletalMeshComponent>>& Parts,const FOGPerformanceTelemetrySnapshot& Performance,
        float DeltaSeconds,bool bWithheld);
    bool SupportsCloth(int32 PartIndex,int32 PredictedLevel) const;
    void Release();
private:
    struct FPart
    {
        TWeakObjectPtr<USkeletalMesh> Mesh;
        TWeakObjectPtr<USkeletalMeshComponent> Component;
        TArray<FOGCharacterMeshLevel> Levels;
        FOGCharacterMobileDetail Policy;
        int32 Floor=INDEX_NONE;
        int32 Previous=INDEX_NONE;
        int32 Applied=INDEX_NONE;
        double StableSeconds=0;
        bool bRelinquished=false;
        void Restore();
    };
    TArray<FPart> Members;
};
