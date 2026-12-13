#include "Combat/OGTurnBattle.h"

bool FOGTurnBattle::QueryWorldProjectileSteering(const FOGEntityId& ProjectileId,const FVector& Point,
    FVector& DirectionRate,FString& Error) const
{
    DirectionRate=FVector::ZeroVector;
    FOGWorldProjectileView Projectile;
    if (!Point.IsFinite() || State.Status!=EOGTurnBattleStatus::Running ||
        State.ExecutionMode!=EOGCombatExecutionMode::World || !ReadWorldProjectile(ProjectileId,Projectile) ||
        State.WorldElapsedMilliseconds>=Projectile.ExpiresAtMilliseconds)
    { Error=TEXT("Field steering requires the actual accepted live independent delivery."); return false; }
    bool Allowed=false;
    if (!QueryWorldProjectileSource(Projectile,Allowed,Error)) return false;
    if (!Allowed) return true;
    const auto* Source=FindUnit(Projectile.GetControllingOwner());
    if (!Source) { Error=TEXT("The original projectile source is missing."); return false; }
    TArray<FOGNativeFieldInstance> Fields; GetNativeFields(Fields);
    struct FContribution
    {
        const FOGNativeCombatFieldSpecification* Spec=nullptr;
        FVector Rate=FVector::ZeroVector;
    };
    TMap<FString,TArray<FContribution>> Groups;
    for (const auto& Field:Fields)
    {
        const auto* Spec=FindNativeFieldDefinition(Field.DefinitionId);
        if (!Spec) { Error=TEXT("An active field lost its retained definition."); return false; }
        if (!Spec->HasProjectileSteering()) continue;
        const auto* Owner=FindUnit(Field.OwnerUnitId);
        const auto* Anchor=FindUnit(Field.AnchorUnitId);
        if (!Owner || !Anchor || !Field.bHasAnchorTransform || !Field.AnchorTransform.IsValid())
        { Error=TEXT("A steering field lost its original owner or anchor."); return false; }
        if ((Spec->bRequiresLivingOwner && (!Owner->IsAlive() || Owner->Presence==EOGCombatPresence::Removed)) ||
            (Spec->bFollowAnchor && (!Anchor->IsAlive() || Anchor->Presence==EOGCombatPresence::Removed)) ||
            (Field.ExpiresAtWorldMilliseconds>=0 && State.WorldElapsedMilliseconds>=Field.ExpiresAtWorldMilliseconds)) continue;
        if ((Spec->ProjectileSources==EOGNativeFieldRecipients::Owner && Owner->UnitEntityId!=Source->UnitEntityId) ||
            (Spec->ProjectileSources==EOGNativeFieldRecipients::Allies && Owner->TeamIndex!=Source->TeamIndex) ||
            (Spec->ProjectileSources==EOGNativeFieldRecipients::Enemies && Owner->TeamIndex==Source->TeamIndex)) continue;
        bool Inside=false, Eligible=false;
        if (!Field.ContainsPoint(*Spec,Point,Inside,Error)) return false;
        if (!Inside) continue;
        if (!EvaluateNativeMechanicalCondition(Spec->ProjectileCondition,*Owner,*Source,Eligible,Error)) return false;
        if (!Eligible) continue;
        FContribution Item;
        Item.Spec=Spec;
        Item.Rate=Field.AnchorTransform.TransformVectorNoScale(Spec->ProjectileSteeringLocalDirection)*Spec->ProjectileSteeringDegreesPerSecond;
        if (!Item.Rate.IsFinite()) { Error=TEXT("A field direction exceeds representable native geometry."); return false; }
        Groups.FindOrAdd(Spec->ConflictGroup.ToString()).Add(Item);
    }
    TArray<FString> Keys; Groups.GetKeys(Keys); Keys.Sort();
    FVector Result=FVector::ZeroVector;
    for (const auto& Key:Keys)
    {
        const auto& Items=Groups.FindChecked(Key);
        const bool Additive=Items[0].Spec->OverlapPolicy==TEXT("additive");
        const FContribution* Winner=nullptr; bool Tied=false;
        for (const auto& Item:Items)
        {
            if ((Item.Spec->OverlapPolicy==TEXT("additive"))!=Additive)
            { Error=TEXT("Overlapping steering fields disagree on their authored composition."); return false; }
            if (Additive) { Result+=Item.Rate; continue; }
            const int32 Priority=Winner?FOGRulePriority::Compare(Item.Spec->Priority,Winner->Spec->Priority):1;
            if (Priority>0) { Winner=&Item; Tied=false; }
            else if (Priority==0) Tied=true;
        }
        if (Tied) { Error=TEXT("Equal-priority steering fields require an authored interaction."); return false; }
        if (Winner) Result+=Winner->Rate;
        if (!Result.IsFinite()) { Error=TEXT("Combined field steering is not representable."); return false; }
    }
    DirectionRate=Result; return true;
}
