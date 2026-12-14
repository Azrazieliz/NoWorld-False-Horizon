#include "Interaction/OGInteractionSupportWitness.h"
#include "Characters/OGNativeAttachment.h"
#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/SecureHash.h"
#include "World/OGWorldEntityPresentation.h"

namespace
{
bool QueryableStagingSurface(const UPrimitiveComponent& Native)
{
    const auto Mode=Native.GetCollisionEnabled();
    return Mode==ECollisionEnabled::QueryAndPhysics || Mode==ECollisionEnabled::QueryOnly ||
        Mode==ECollisionEnabled::QueryAndProbe;
}

UObject* StagingGeometry(UPrimitiveComponent* Native)
{
    if (auto* Mesh=Cast<UStaticMeshComponent>(Native)) return Mesh->GetStaticMesh();
    if (auto* Mesh=Cast<USkeletalMeshComponent>(Native)) return Mesh->GetSkeletalMeshAsset();
    return nullptr;
}

bool ObserveStagingSocket(const FOGInteractionActionNode& Node,const FOGInteractionEntry& Entry,
    AActor* Anchor,UPrimitiveComponent* Native,FTransform& Out)
{
    if (!IsValid(Anchor) || !Entry.World.IsValid() || Anchor->GetWorld()!=Entry.World.Get() ||
        Anchor->IsActorBeingDestroyed() || Anchor->IsHidden() || !Anchor->ActorHasTag(TEXT("OGInteractionAnchor")) ||
        !Anchor->ActorHasTag(Node.EnvironmentAnchorTag) || !IsValid(Native) || Native->GetOwner()!=Anchor ||
        !Native->IsRegistered() || !Native->IsPhysicsStateCreated() || !Native->IsVisible() || Native->bHiddenInGame ||
        !Native->ComponentHasTag(Node.SupportBodyTag) || !OGNativeAttachment::Live(Native,Node.SupportSocket)) return false;
    if (!QueryableStagingSurface(*Native)) return false;
    const FTransform Socket=Native->GetSocketTransform(Node.SupportSocket,RTS_World);
    if (!Socket.IsValid() || Socket.GetScale3D().GetMin()<=SMALL_NUMBER) return false;
    // Source offsets are measured in world units. Never scale the actors
    // or their reach by a native environment mesh's import scale.
    Out=FTransform(Socket.GetRotation(),Socket.GetLocation());
    return true;
}
}

TSharedPtr<const FOGInteractionSupportWitness> FOGInteractionSupportWitness::Bind(
    const FOGInteractionActionNode& Node,const FOGInteractionEntry& Entry,AActor& Anchor)
{
    TArray<UPrimitiveComponent*,TInlineAllocator<8>> Parts;
    Anchor.GetComponents(Parts);
    UPrimitiveComponent* Native=nullptr;
    for (auto* Part:Parts)
    {
        if (!IsValid(Part) || !Part->ComponentHasTag(Node.SupportBodyTag)) continue;
        if (Native) return nullptr;
        Native=Part;
    }
    auto Witness=MakeShared<FOGInteractionSupportWitness>();
    if (!ObserveStagingSocket(Node,Entry,&Anchor,Native,Witness->Frame)) return nullptr;
    auto* Mesh=StagingGeometry(Native);
    if (!IsValid(Mesh)) return nullptr;
    Witness->Actor=&Anchor; Witness->Component=Native; Witness->Geometry=Mesh;
    Witness->Channel=Native->GetCollisionObjectType();
    Witness->Responses=Native->GetCollisionResponseToChannels();
    // At least one real participating collision pair, not a hardcoded Pawn
    // response, must be able to interact with this support. This is eligibility
    // only: neither socket alignment nor a response mask proves actual contact.
    bool Compatible=false;
    for (const auto& Participant:Entry.Participants)
    {
        if (!Node.RequiredRoles.Contains(Participant.Role) || !Participant.Actor.IsValid()) continue;
        TArray<UPrimitiveComponent*,TInlineAllocator<8>> Shapes;
        Participant.Actor->GetComponents(Shapes);
        for (const auto* Shape:Shapes)
            if (IsValid(Shape) && Shape->IsRegistered() && Shape->IsPhysicsStateCreated() && QueryableStagingSurface(*Shape) &&
                Shape->GetCollisionResponseToChannel(Witness->Channel)==ECR_Block &&
                Native->GetCollisionResponseToChannel(Shape->GetCollisionObjectType())==ECR_Block)
            { Compatible=true; break; }
        if (Compatible) break;
    }
    if (!Compatible) return nullptr;
    TArray<UOGWorldEntityPresentationComponent*,TInlineAllocator<2>> Receivers;
    Anchor.GetComponents(Receivers);
    for (auto* Receiver:Receivers)
    {
        if (!IsValid(Receiver) || Receiver->MeshComponentName!=Native->GetFName()) continue;
        if (Witness->Presentation.IsValid() || !Receiver->IsRegistered() || !Receiver->IsPresentationReady() ||
            !Receiver->PresentationDefinitionId.IsValid() || !Receiver->SubjectId.IsValid() ||
            !Entry.LocationId.IsValid() || Entry.LocationId!=Receiver->LocationId) return nullptr;
        Witness->Presentation=Receiver; Witness->Definition=Receiver->PresentationDefinitionId;
        Witness->Subject=Receiver->SubjectId; Witness->Location=Receiver->LocationId;
    }
    // A placed, persistent level object can identify a native socket without
    // claiming a gameplay entity. Never turn a runtime spawn name into one.
    if (!Witness->Presentation.IsValid() && (!Anchor.HasAnyFlags(RF_WasLoaded) || Anchor.HasAnyFlags(RF_Transient)))
        return nullptr;
    FSHA1 Hash;
    const auto Field=[&](const FString& Text)
    {
        FTCHARToUTF8 Utf8(*Text);
        const uint32 Num=Utf8.Length();
        const uint8 Size[]={uint8(Num),uint8(Num>>8),uint8(Num>>16),uint8(Num>>24)};
        Hash.Update(Size,4);
        Hash.Update(reinterpret_cast<const uint8*>(Utf8.Get()),Num);
    };
    Field(Entry.LocationId.ToString());
    if (Witness->Presentation.IsValid())
    {
        Field(TEXT("projected")); Field(Witness->Definition.ToString()); Field(Witness->Subject.ToString());
    }
    else { Field(TEXT("placed")); Field(Anchor.GetPathName()); }
    Field(Node.EnvironmentAnchorTag.ToString()); Field(Node.SupportBodyTag.ToString());
    Field(Native->GetName()); Field(Mesh->GetPathName()); Field(Node.SupportSocket.ToString());
    Hash.Final(); FSHAHash Signature; Hash.GetHash(Signature.Hash);
    Witness->Identity=Signature.ToString();
    return Witness;
}

bool FOGInteractionSupportWitness::Observe(const FOGInteractionActionNode& Node,
    const FOGInteractionEntry& Entry,FOGInteractionSupportWitness& Current) const
{
    auto* Native=Component.Get();
    FTransform Measured;
    if (!Geometry.IsValid() || !ObserveStagingSocket(Node,Entry,Actor.Get(),Native,Measured) ||
        StagingGeometry(Native)!=Geometry.Get() || Native->GetCollisionObjectType()!=Channel ||
        !(Native->GetCollisionResponseToChannels()==Responses)) return false;
    if (!Presentation.IsExplicitlyNull())
    {
        const auto* Receiver=Presentation.Get();
        if (!Receiver || !Receiver->IsRegistered() || Receiver->GetOwner()!=Actor.Get() ||
            !Receiver->IsPresentationReady() || Receiver->SubjectId!=Subject || Receiver->LocationId!=Location ||
            Receiver->PresentationDefinitionId!=Definition || Entry.LocationId!=Location ||
            Receiver->MeshComponentName!=Native->GetFName()) return false;
    }
    Current=*this;
    Current.Frame=Measured;
    return true;
}

bool FOGSystemicInteractionRuntime::FollowSupportFrame(const FOGInteractionActionNode& Node,FString& Error)
{
    if (!Node.UsesSupportFrame()) return true;
    if (Participants.IsEmpty() || !Participants[0].StagingSupport)
    { Error=TEXT("The interaction's physical support has not been admitted."); return false; }
    TGuardValue<bool> Stage(bStagingNativePresentation,true);
    const auto Previous=Participants[0].StagingSupport;
    FOGInteractionSupportWitness Current;
    if (!Previous->Observe(Node,Entry,Current))
    { Error=TEXT("The current support geometry or its original socket was lost."); return false; }
    if (Current.Frame.Equals(Previous->Frame)) return true;
    const auto Updated=MakeShared<FOGInteractionSupportWitness>(MoveTemp(Current));
    const auto Saved=Participants;
    for (auto& Participant:Participants)
    {
        Participant.StagingSupport=Updated;
        const auto* Source=Node.RolePlacements.FindByPredicate([&](const auto& P){return P.Role==Participant.Binding.Role;});
        if (!Source) continue; // observers are independently grounded
        const auto Scale=Participant.StagingTransform.GetScale3D();
        Participant.StagingTransform=Source->RelativeToAnchor*Updated->Frame;
        Participant.StagingTransform.SetScale3D(Scale);
    }
    TArray<FTransform> Before;
    if (!PlaceStagingBodies(Before,true,Error,Updated->Component.Get()) || !ValidatePerformedStaging(Node,Error))
    {
        RollbackStagingBodies(Before);
        Participants=Saved;
        return false;
    }
    return true;
}
