#include "OGPreparedVersionTransition.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Dom/JsonObject.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"

namespace OGVersionPlacement
{
bool IsSameActor(const AActor& Actor,const FOGEntityId& Battle,const FOGCombatBodyCheckpoint& Saved)
{
    const auto* Binding=Actor.FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
    if (!Binding || !Binding->IsBoundTo(Battle,Saved.UnitId) || Actor.IsActorBeingDestroyed() ||
        Actor.GetClass()->GetPathName()!=Saved.SourceActorClassPath || Actor.IsHidden()!=Saved.bActorHidden ||
        !Actor.GetActorTransform().Equals(Saved.Transform)) return false;
    const auto* Character=Cast<ACharacter>(&Actor);
    const auto* Movement=Character?Character->GetCharacterMovement():nullptr;
    return Saved.bCharacterMovement==bool(Movement) && (!Movement ||
        (Movement->MovementMode==Saved.MovementMode && Movement->CustomMovementMode==Saved.CustomMovementMode &&
            Movement->Velocity==Saved.Velocity));
}

bool Vector(const FJsonObject& Object,const TCHAR* Name,FVector& Result)
{
    const TSharedPtr<FJsonObject>* Row=nullptr;
    double X=0,Y=0,Z=0;
    if (!Object.TryGetObjectField(Name,Row) || !Row || !Row->IsValid() ||
        !(*Row)->TryGetNumberField(TEXT("x"),X) || !(*Row)->TryGetNumberField(TEXT("y"),Y) ||
        !(*Row)->TryGetNumberField(TEXT("z"),Z) || !FMath::IsFinite(X) || !FMath::IsFinite(Y) || !FMath::IsFinite(Z))
        return false;
    Result=FVector(X,Y,Z);
    return !Result.ContainsNaN();
}
}

bool FOGPreparedVersionTransition::CaptureBody(FString& Error)
{
    // This is the last moment at which the old appearance is also the
    // canonical form. No other lookup may bless it after provisional write.
    auto* Actor=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(Core.GetWorld(),Seen.Battle,Subject);
    if (!IsValid(Actor) || Actor->IsActorBeingDestroyed())
    { Error=TEXT("The acquired form has no exact live encounter body."); return false; }
    Body=Actor;
    PreviousBody.UnitId=Subject;
    PreviousBody.SourceActorClassPath=Actor->GetClass()->GetPathName();
    PreviousBody.Transform=Actor->GetActorTransform();
    PreviousBody.bHasActorHiddenState=true;
    PreviousBody.bActorHidden=Actor->IsHidden();
    if (const auto* Character=Cast<ACharacter>(Actor))
        if (const auto* Movement=Character->GetCharacterMovement())
        {
            PreviousBody.bCharacterMovement=true;
            PreviousBody.Velocity=Movement->Velocity; PreviousBody.MovementMode=Movement->MovementMode;
            PreviousBody.CustomMovementMode=Movement->CustomMovementMode;
        }
    if (!OGVersionPlacement::IsSameActor(*Actor,Seen.Battle,PreviousBody))
    { Error=TEXT("The actual encounter body moved during form preparation."); return false; }
    return true;
}

bool FOGPreparedVersionTransition::PreparePlacement(FJsonObject& Payload,FString& Error)
{
    const auto Invalid=[&](){Error=TEXT("The prepared form no longer has the actual supported root and motion."); return false;};
    if (!Body.IsValid() || !OGVersionPlacement::IsSameActor(*Body.Get(),Seen.Battle,PreviousBody)) return Invalid();
    PreparedBody=PreviousBody;
    if (Payload.HasField(TEXT("prepared_root_collision")))
    {
        const TSharedPtr<FJsonObject>* Hull=nullptr; FVector Offset,Scale; bool Preserve=false;
        if (!Payload.TryGetObjectField(TEXT("prepared_root_collision"),Hull) || !Hull || !Hull->IsValid() ||
            !(*Hull)->TryGetBoolField(TEXT("preserve_actual_support"),Preserve) ||
            !OGVersionPlacement::Vector(**Hull,TEXT("native_scale"),Scale) ||
            !Scale.Equals(PreviousBody.Transform.GetScale3D()) ||
            !OGVersionPlacement::Vector(**Hull,TEXT("support_adjustment_cm"),Offset) ||
            (!Preserve && !Offset.IsZero())) return Invalid();
        // Only the trusted native hull plan can disclose an offset after its
        // actual support and clearance checks. Never infer one from mesh bounds.
        PreparedBody.Transform.AddToTranslation(Offset);
    }
    if (PreparedBody.Transform.ContainsNaN() || !PreparedBody.Transform.GetRotation().IsNormalized()) return Invalid();
    Payload.SetStringField(TEXT("prepared_actor_class"),PreparedBody.SourceActorClassPath);
    return true;
}

bool FOGPreparedVersionTransition::AppendPlacement(const FOGTurnBattle& Accepted,const FOGWorldEvent& Actual,
    FOGWorldEncounterPresentationCheckpoint& Out,FString& Error) const
{
    if (!Intact(Error) || Candidate.Get()!=&Accepted || Actual.EventId!=Receipt.EventId ||
        Actual.PrimaryEntity!=Owner || Accepted.GetState().BattleId!=Seen.Battle || PreparedBody.UnitId!=Subject ||
        !Body.IsValid() || Body->GetWorld()!=Core.GetWorld() ||
        !OGVersionPlacement::IsSameActor(*Body.Get(),Seen.Battle,PreviousBody) ||
        Out.Bodies.ContainsByPredicate([&](const auto& Row){return Row.UnitId==Subject;}))
    { Error=TEXT("The staged form no longer owns its exact physical recovery position."); return false; }
    Out.Bodies.Add(PreparedBody);
    return true;
}
