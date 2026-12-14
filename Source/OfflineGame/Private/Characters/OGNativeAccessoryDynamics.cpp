#include "OGNativeAccessoryDynamics.h"

#include "OGNativeAttachment.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "UI/OGGate12CharacterPreviewConfiguration.h"

bool FOGNativeAccessoryDynamics::ValidSource(const FOGCharacterEquipmentAppearance& Rule,
    const UStaticMesh* Mesh,const UPhysicalMaterial* Surface)
{
    if (!Rule.Suspension.bEnabled) return false;
    const auto* Shape=IsValid(Mesh)?Mesh->GetBodySetup():nullptr;
    return IsValid(Shape) && Shape->GetCollisionTraceFlag()!=CTF_UseComplexAsSimple &&
        Shape->AggGeom.GetElementCount()>0 && Mesh->GetPathName()==Rule.Mesh.ToSoftObjectPath().ToString() &&
        IsValid(Surface) && Surface->GetPathName()==Rule.Suspension.PhysicalMaterial.ToSoftObjectPath().ToString();
}

bool FOGNativeAccessoryDynamics::Prepare(const FOGCharacterEquipmentAppearance& Rule,USkeletalMeshComponent* Parent,
    UStaticMeshComponent* Body,TSharedPtr<FOGNativeAccessoryDynamics>& Out)
{
    if (Out) return false;
    if (!Rule.Suspension.bEnabled) return true;
    if (!IsValid(Body) || !IsValid(Parent) || Body->GetOwner()!=Parent->GetOwner() ||
        !Body->IsRegistered() || !Body->bHiddenInGame || Body->GetVisibleFlag() ||
        !ValidSource(Rule,Body->GetStaticMesh(),Rule.Suspension.PhysicalMaterial.Get())) return false;
    auto Candidate=MakeShared<FOGNativeAccessoryDynamics>();
    Candidate->Policy=Rule.Suspension;
    Candidate->Material.Reset(Rule.Suspension.PhysicalMaterial.Get());
    Candidate->Support=Parent;
    Candidate->Piece=Body;
    Candidate->Socket=Rule.Socket;
    Candidate->Rest=Rule.SocketTransform;
    Candidate->Original=Body->GetStaticMesh();
    // A no-collision inspection actor is not a physical participant. Keep
    // the exact piece on its animated socket without activating or claiming
    // a simulated body; this mode cannot supply a Version transition witness.
    if (IsValid(Body->GetOwner()) &&
        Body->GetOwner()->GetClass()->ImplementsInterface(UOGGate12CharacterPreviewConfiguration::StaticClass()))
    {
        Candidate->bPreviewOnly=true;
        if (Body->GetOwner()->GetActorEnableCollision() || !Candidate->Matches(Rule,Parent,Body,false)) return false;
        Out=MoveTemp(Candidate);
        return true;
    }
    // Construct a real, contact-free joint on this hidden component, not a
    // declaration that a shape should work. Do not retain an active joint
    // across the canonical authorization/commit boundary.
    if (!Candidate->Start(false) || !Candidate->Park() || !Candidate->Matches(Rule,Parent,Body,true)) return false;
    Out=MoveTemp(Candidate);
    return true;
}

bool FOGNativeAccessoryDynamics::ReadPin(FTransform& Out) const
{
    auto* Parent=Support.Get();
    auto* Body=Piece.Get();
    if (bReleased || !Body || !Body->IsRegistered() || !Parent || Parent->GetOwner()!=Body->GetOwner() ||
        !IsValid(Body->GetOwner()) || Body->GetOwner()->IsActorBeingDestroyed() ||
        Body->GetWorld()!=Parent->GetWorld() || !Original.IsValid() || Body->GetStaticMesh()!=Original.Get() ||
        !Material.IsValid() || Body->GetGenerateOverlapEvents() || !Body->GetAttachChildren().IsEmpty() ||
        !OGNativeAttachment::Exists(Parent,Socket) || !Parent->IsRegistered()) return false;
    Out=Parent->GetSocketTransform(Socket,RTS_World);
    if (!OGNativeAttachment::ValidFrame(Out)) return false;
    // The part already imparts its full scale to the mounted mesh. A
    // constraint frame is a world-space rigid transform, not a second scale.
    Out.SetScale3D(FVector::OneVector);
    return true;
}

bool FOGNativeAccessoryDynamics::HasBodyAndJoint(bool bLive) const
{
    auto* Body=Piece.Get();
    auto* Link=Joint.Get();
    if (!bDynamic || bReleased || !Body || !Link || !Body->IsRegistered() || !Link->IsRegistered() ||
        Link->GetOwner()!=Body->GetOwner() || Body->GetAttachParent() || !Body->IsSimulatingPhysics() ||
        Body->GetCollisionEnabled()!=ECollisionEnabled::PhysicsOnly || Body->GetGenerateOverlapEvents() ||
        !Link->ConstraintInstance.IsValidConstraintInstance() || Link->ConstraintInstance.IsBroken()) return false;
    UPrimitiveComponent* First=nullptr;
    UPrimitiveComponent* Second=nullptr;
    FName A,B;
    Link->GetConstrainedComponents(First,A,Second,B);
    if (First!=Body || Second || !A.IsNone() || !B.IsNone()) return false;
    auto* Native=Body->GetBodyInstance(NAME_None,false);
    if (!Native || !Native->IsValidBodyInstance() || !Native->IsInstanceSimulatingPhysics() ||
        !Original.IsValid() || Native->GetBodySetup()!=Original->GetBodySetup() ||
        !Material.IsValid() || Native->GetSimplePhysicalMaterial()!=Material.Get() ||
        !FMath::IsFinite(Native->GetBodyMass()) || Native->GetBodyMass()<=0.f ||
        !Native->GetUnrealWorldTransform().IsValid()) return false;
    FCollisionResponseContainer Expected(ECR_Ignore);
    if (bLive && Policy.bCollideWorldStatic) Expected.SetResponse(ECC_WorldStatic,ECR_Block);
    return Body->GetCollisionResponseToChannels()==Expected && Body->GetCollisionObjectType()==ECC_PhysicsBody;
}

void FOGNativeAccessoryDynamics::CaptureFrom(const FOGNativeAccessoryDynamics& From)
{
    Continuity.Reset();
    FContinuity Prior;
    FTransform Current;
    if (bDynamic || !(Policy==From.Policy) || Material.Get()!=From.Material.Get() ||
        Original.Get()!=From.Original.Get() || Socket!=From.Socket || !Rest.Equals(From.Rest) ||
        !ReadPin(Current) || !From.ReadPin(Prior.Pin) || !Current.Equals(Prior.Pin) ||
        !Prior.Pin.Equals(From.LastPin) || !From.HasBodyAndJoint(true) ||
        Support->GetOwner()!=From.Support->GetOwner() ||
        Support->GetSkeletalMeshAsset()!=From.Support->GetSkeletalMeshAsset()) return;
    auto* PriorPiece=From.Piece.Get();
    auto* Body=PriorPiece->GetBodyInstance(NAME_None,false);
    if (!Body) return;
    Prior.Scale=PriorPiece->GetComponentScale();
    Prior.Pose=Body->GetUnrealWorldTransform();
    Prior.Linear=Body->GetUnrealWorldVelocity();
    Prior.Angular=Body->GetUnrealWorldAngularVelocityInRadians();
    if (Prior.Scale.IsFinite() && Prior.Pose.IsValid() && Prior.Linear.IsFinite() && Prior.Angular.IsFinite())
        Continuity=Prior;
}

bool FOGNativeAccessoryDynamics::Start(bool bLive)
{
    FTransform Pin;
    if (bPreviewOnly || bDynamic || Joint.IsValid() || !ReadPin(Pin)) return false;
    auto* Body=Piece.Get();
    auto* Owner=Body->GetOwner();
    if (!Owner->GetActorEnableCollision() || Body->GetAttachParent()!=Support.Get() ||
        Body->GetAttachSocketName()!=Socket || !Body->GetRelativeTransform().Equals(Rest) ||
        Body->IsSimulatingPhysics() || Body->GetCollisionEnabled()!=ECollisionEnabled::NoCollision ||
        !OGNativeAttachment::ValidFrame(Body->GetComponentTransform())) return false;
    Body->SetCollisionResponseToAllChannels(ECR_Ignore);
    Body->SetCollisionObjectType(ECC_PhysicsBody);
    Body->SetPhysMaterialOverride(Material.Get());
    Body->SetLinearDamping(Policy.LinearDamping);
    Body->SetAngularDamping(Policy.AngularDamping);
    Body->SetEnableGravity(false);
    bDynamic=true;
    Body->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
    if (bReleased || !Piece.IsValid() || !Body->IsRegistered()) return false;
    Body->SetSimulatePhysics(true); // A single rigid body separates from its former parent.
    if (bReleased || !Piece.IsValid() || !Body->IsSimulatingPhysics() || Body->GetAttachParent()) return false;
    auto* Link=NewObject<UPhysicsConstraintComponent>(Owner,NAME_None,RF_Transient);
    if (!Link) return false;
    Joint=Link;
    Owner->AddInstanceComponent(Link);
    Link->SetWorldTransform(Pin);
    Link->SetVisibility(false);
    Link->SetHiddenInGame(true);
    Link->SetCanEverAffectNavigation(false);
    Link->SetLinearXLimit(ELinearConstraintMotion::LCM_Locked,0.f);
    Link->SetLinearYLimit(ELinearConstraintMotion::LCM_Locked,0.f);
    Link->SetLinearZLimit(ELinearConstraintMotion::LCM_Locked,0.f);
    const auto Limit=[](float Degrees)
    {
        return Degrees>0.f?EAngularConstraintMotion::ACM_Limited:EAngularConstraintMotion::ACM_Locked;
    };
    Link->SetAngularSwing1Limit(Limit(Policy.Swing1Degrees),Policy.Swing1Degrees);
    Link->SetAngularSwing2Limit(Limit(Policy.Swing2Degrees),Policy.Swing2Degrees);
    Link->SetAngularTwistLimit(Limit(Policy.TwistDegrees),Policy.TwistDegrees);
    Link->RegisterComponent();
    if (bReleased || !Joint.IsValid() || !Link->IsRegistered() || !Piece.IsValid()) return false;
    // One dynamic body against a moving world frame. This cannot push the
    // wearer or turn a decorative contact into an attack or an inventory move.
    Link->SetConstrainedComponents(Body,NAME_None,nullptr,NAME_None);
    if (!HasBodyAndJoint(false)) return false;
    LastPin=Pin;
    if (bLive)
    {
        // Reconstruct the original hinge from the authored rest placement
        // first. Only then can the exact old rigid phase be applied. The new
        // solver owns all future contacts; no impulses are replayed.
        const auto Saved=Continuity;
        Continuity.Reset();
        if (Saved.IsSet() && Saved->Pin.Equals(Pin) && Saved->Scale.Equals(Body->GetComponentScale()))
        {
            auto* Native=Body->GetBodyInstance(NAME_None,false);
            Native->SetBodyTransform(Saved->Pose,ETeleportType::TeleportPhysics,false);
            Body->SetPhysicsLinearVelocity(Saved->Linear,false);
            Body->SetPhysicsAngularVelocityInRadians(Saved->Angular,false);
            if (!HasBodyAndJoint(false)) return false;
        }
        if (Policy.bCollideWorldStatic) Body->SetCollisionResponseToChannel(ECC_WorldStatic,ECR_Block);
        Body->SetEnableGravity(true);
        Body->WakeRigidBody();
    }
    return HasBodyAndJoint(bLive);
}

void FOGNativeAccessoryDynamics::Disarm()
{
    auto* Link=Joint.Get();
    Joint.Reset();
    if (Link)
    {
        if (Link->IsRegistered()) Link->BreakConstraint();
        if (auto* Owner=Link->GetOwner()) Owner->RemoveInstanceComponent(Link);
        Link->DestroyComponent();
    }
    auto* Body=Piece.Get();
    if (Body && Body->IsRegistered() && bDynamic)
    {
        bDynamic=false;
        Body->SetCollisionResponseToAllChannels(ECR_Ignore);
        if (Piece.IsValid()) Body->SetSimulatePhysics(false);
        if (Piece.IsValid()) Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        if (Piece.IsValid()) Body->SetEnableGravity(false);
    }
    bDynamic=false;
}

bool FOGNativeAccessoryDynamics::Park()
{
    Disarm();
    FTransform Pin;
    if (!ReadPin(Pin)) return false;
    auto* Body=Piece.Get();
    if (!Body->AttachToComponent(Support.Get(),FAttachmentTransformRules::KeepRelativeTransform,Socket)) return false;
    if (bReleased || !Piece.IsValid() || !Support.IsValid()) return false;
    Body->SetRelativeTransform(Rest);
    return !bReleased && Piece.IsValid() && Body->GetAttachParent()==Support.Get() &&
        Body->GetAttachSocketName()==Socket && Body->GetRelativeTransform().Equals(Rest) &&
        !Body->IsSimulatingPhysics() && Body->GetCollisionEnabled()==ECollisionEnabled::NoCollision;
}

bool FOGNativeAccessoryDynamics::Matches(const FOGCharacterEquipmentAppearance& Rule,
    const USkeletalMeshComponent* Parent,const UStaticMeshComponent* Body,bool bStaged) const
{
    FTransform Pin;
    if (bReleased || Support.Get()!=Parent || Piece.Get()!=Body || !(Rule.Suspension==Policy) ||
        Rule.Socket!=Socket || !Rule.SocketTransform.Equals(Rest) || Rule.Mesh.Get()!=Original.Get() ||
        Policy.PhysicalMaterial.Get()!=Material.Get() || !ReadPin(Pin)) return false;
    if (bPreviewOnly && (bStaged || bDynamic || Body->GetOwner()->GetActorEnableCollision())) return false;
    if (bDynamic) return !bStaged && HasBodyAndJoint(true);
    return !Joint.IsValid() && Body->GetAttachParent()==Parent && Body->GetAttachSocketName()==Socket &&
        Body->GetRelativeTransform().Equals(Rest) && !Body->IsSimulatingPhysics() &&
        Body->GetCollisionEnabled()==ECollisionEnabled::NoCollision;
}

bool FOGNativeAccessoryDynamics::Update(bool bThermal,const USceneComponent* PublishedRoot)
{
    FTransform Pin;
    if (!ReadPin(Pin)) return false;
    auto* Parent=Support.Get();
    auto* Body=Piece.Get();
    const auto* Owner=Parent->GetOwner();
    for (auto* Ancestor=static_cast<USceneComponent*>(Parent);Ancestor!=PublishedRoot;Ancestor=Ancestor->GetAttachParent())
        if (!IsValid(Ancestor) || Ancestor->GetOwner()!=Owner ||
            Ancestor->bHiddenInGame || !Ancestor->GetVisibleFlag()) return false;
    if (bPreviewOnly) return !bDynamic && !Owner->GetActorEnableCollision();
    const bool bAvailable=!Owner->IsHidden() && Owner->GetActorEnableCollision() &&
        Body->GetVisibleFlag() && !Body->bHiddenInGame && (!Policy.bSuspendInThermalProfile || !bThermal) &&
        (Policy.MaximumLOD==INDEX_NONE || Parent->GetPredictedLODLevel()<=Policy.MaximumLOD) &&
        (!Policy.bSuspendOffscreen || Parent->WasRecentlyRendered(0.5f) || Body->WasRecentlyRendered(0.5f));
    if (!bAvailable) { Continuity.Reset(); return !bDynamic || Park(); }
    if (!bDynamic) return Start(true);
    if (!HasBodyAndJoint(true)) return false;
    const FVector Scale=Rest.GetScale3D()*Parent->GetSocketTransform(Socket,RTS_World).GetScale3D();
    if (!Scale.Equals(Body->GetComponentScale()) ||
        FVector::Dist(Pin.GetLocation(),LastPin.GetLocation())>Policy.MaximumPinTravelCm) return Park();
    if (!Pin.Equals(LastPin))
    {
        Joint->SetConstraintReferenceFrame(EConstraintFrame::Frame2,Pin);
        Body->WakeRigidBody();
        LastPin=Pin;
    }
    return true;
}

void FOGNativeAccessoryDynamics::Release()
{
    if (bReleased) return;
    bReleased=true;
    Disarm();
    Material.Reset();
}

FOGNativeAccessoryDynamics::~FOGNativeAccessoryDynamics() { Release(); }
