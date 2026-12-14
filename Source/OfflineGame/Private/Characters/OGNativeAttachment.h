#pragma once

#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"

// DoesSocketExist also recognizes bare bone names. A named native socket can
// shadow a bone and survive reimport after its parent disappeared. Never turn
// the component-origin fallback in that case into a valid attachment/contact.
namespace OGNativeAttachment
{
inline bool ValidFrame(const FTransform& Frame)
{
    return !Frame.ContainsNaN() && Frame.GetRotation().IsNormalized() &&
        Frame.GetScale3D().GetAbs().GetMin()>SMALL_NUMBER;
}

inline bool Source(const USkeletalMesh* Mesh,FName Name,FName* AttachedBone=nullptr)
{
    if (!IsValid(Mesh) || Name.IsNone()) return false;
    FName Bone=Name;
    if (const USkeletalMeshSocket* Socket=Mesh->FindSocket(Name))
    {
        if (!IsValid(Socket) || Socket->SocketName!=Name || Socket->BoneName.IsNone() ||
            !ValidFrame(Socket->GetSocketLocalTransform())) return false;
        Bone=Socket->BoneName;
    }
    const auto& Rig=Mesh->GetRefSkeleton();
    const int32 Index=Rig.FindBoneIndex(Bone);
    if (!Rig.GetRefBonePose().IsValidIndex(Index) || !ValidFrame(Rig.GetRefBonePose()[Index])) return false;
    if (AttachedBone) *AttachedBone=Bone;
    return true;
}

inline bool Exists(const USceneComponent* Component,FName Name)
{
    if (!IsValid(Component) || Name.IsNone() || !Component->DoesSocketExist(Name)) return false;
    const auto* Part=Cast<USkeletalMeshComponent>(Component);
    if (!Part) return true;
    FName Bone;
    return Source(Part->GetSkeletalMeshAsset(),Name,&Bone) && Part->GetBoneIndex(Bone)!=INDEX_NONE;
}

inline bool Live(const USceneComponent* Component,FName Name)
{
    return Exists(Component,Name) && Component->IsRegistered() &&
        ValidFrame(Component->GetSocketTransform(Name,RTS_World));
}
}
