#pragma once

#include "CoreMinimal.h"

class ACharacter;
class UAnimSequence;
class USkeletalMeshComponent;

namespace OGSharedRoot
{
    bool Ready(const ACharacter* Owner,const USkeletalMeshComponent* Driver,const UAnimSequence* Sequence);
    bool Target(ACharacter* Owner,USkeletalMeshComponent* Driver,UAnimSequence* Sequence,
        double Begin,double End,FTransform& Out);
}
