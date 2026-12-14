#include "World/OGStartingRegionPresentation.h"
#include "UI/OGNativeWorldField.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGGate12OwnedWorldCharacterBinding.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "World/OGSovereigntyService.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"

namespace
{
bool FieldHealthText(const FOGLargeNumber& Current,const FOGLargeNumber& Maximum,
    FString& Label,float& Fraction,bool& bZero)
{
    if (!Current.HasValidExactEncoding() || !Maximum.HasValidExactEncoding() ||
        Current.GetSign()<0 || Maximum.GetSign()<=0) return false;
    Label=TEXT("HP ")+FOGUiNumberFormatter::Format(Current,true,true)+
        TEXT(" / ")+FOGUiNumberFormatter::Format(Maximum,true,true);
    bZero=Current.GetSign()==0;
    Fraction=0.f;
    if (bZero) return true;
    const int64 Power=static_cast<int64>(Current.Exponent10)-Maximum.Exponent10;
    const double Ratio=Power>18?1.:Power< -18?0.:
        static_cast<double>(Current.Significand)/Maximum.Significand*FMath::Pow(10.,static_cast<double>(Power));
    Fraction=static_cast<float>(FMath::Clamp(Ratio,0.,1.));
    return true;
}
}

bool AOGWorldPrototypeCharacter::ReadPartyHealthForField(const FOGEntityId& Body,FString& Text,
    float& Fraction,bool& bZero) const
{
    const int32 Slot=GetControlledPartySlotForHud();
    if (!Body.IsValid() || !PartyRuntime || !PartyRuntime->GetSlots().IsValidIndex(Slot)) return false;
    const auto& Unit=PartyRuntime->GetSlots()[Slot].Unit;
    return Unit.UnitEntityId==Body && FieldHealthText(Unit.CurrentHp,Unit.Stats.MaxHp,Text,Fraction,bZero);
}

/** A presentation cache for the actual possessed entity. Source events only
 * invalidate; they never supply health values. Re-opening validates the
 * current life and linked receipts in the existing combat vitality reader. */
struct FOGNativeFieldVitals
{
    TWeakObjectPtr<AOGWorldPrototypeCharacter> Pawn;
    TWeakObjectPtr<UOGGameCoreSubsystem> Runtime;
    FOGEntityId Observer,Subject;
    FOGContentId Identity,Version;
    TSharedPtr<FOGWorldStoreCommittedEvents> SubjectFeed,ObserverFeed;
    FDelegateHandle SubjectHandle,ObserverHandle;
    int64 ReadAt=-1,AuthorizationAt=-1;
    double RetryAt=-1.;
    bool bDirty=true,bContract=false,bRead=false,bHasHp=false,bZero=false;
    FString Text;
    float Fraction=0.f;

    ~FOGNativeFieldVitals()
    {
        if (SubjectFeed) SubjectFeed->Remove(SubjectHandle);
        if (ObserverFeed) ObserverFeed->Remove(ObserverHandle);
    }
    void Bind(const TSharedPtr<FOGNativeFieldVitals>& Self,UOGGameCoreSubsystem& Core,
        AOGWorldPrototypeCharacter& Character,const FOGEntityId& Ruler,const FOGEntityId& Entity)
    {
        Pawn=&Character; Runtime=&Core; Observer=Ruler; Subject=Entity;
        const TWeakPtr<FOGNativeFieldVitals> Weak=Self;
        SubjectFeed=Core.GetEntityEventFeed(Subject);
        if (SubjectFeed) SubjectHandle=SubjectFeed->AddLambda([Weak](const TArray<FOGWorldEvent>&)
        { if (auto View=Weak.Pin()) View->bDirty=true; });
        if (Observer!=Subject)
        {
            ObserverFeed=Core.GetEntityEventFeed(Observer);
            if (ObserverFeed) ObserverHandle=ObserverFeed->AddLambda([Weak](const TArray<FOGWorldEvent>&)
            { if (auto View=Weak.Pin()) View->AuthorizationAt=-1; });
        }
    }

    bool Read(UOGGameCoreSubsystem& Core,AOGWorldPrototypeCharacter& Character)
    {
        auto* Store=Core.GetWorldStore();
        const int64 Tick=Core.GetCanonicalWorldTick();
        if (!Store || !Store->IsOpen() || Store->IsWriteTransactionActive() || Tick<0) return false;
        if (Tick<ReadAt || !SubjectFeed) bDirty=true;
        const double Now=Character.GetWorld()?Character.GetWorld()->GetRealTimeSeconds():0.;
        if (!bDirty && RetryAt>Now) return false;
        if (RetryAt>=0.) bDirty=true;
        bool bValid=false;
        ON_SCOPE_EXIT { RetryAt=bValid?-1.:Now+.75; };
        const auto* Binding=Cast<IOGGate12OwnedWorldCharacterBinding>(&Character);
        if (Subject!=Observer && !Binding) return false;
        FString Error;
        if (bDirty)
        {
            bDirty=false; bRead=false; bHasHp=false; bContract=false; bZero=false;
            Text.Reset(); Fraction=0.f; Identity={}; Version={}; ReadAt=Tick; AuthorizationAt=-1;
            if (Subject!=Observer)
            {
                bool Found=false; FOGCharacterManifestationRecord Copy;
                if (!Store->TryReadCharacterManifestation(Subject,Found,Copy,Error) || !Found ||
                    Copy.ManifestationId!=Subject || !Copy.IsLiveLifecycle() ||
                    !Binding->MatchesOwnedCombatBody(Observer,Subject,Copy.ActiveVersionId))
                    return false;
                bContract=Copy.OwningRulerId!=Observer;
                Identity=Copy.IdentityId; Version=Copy.ActiveVersionId;
            }
        }
        if (Subject!=Observer)
        {
            if (!Version.IsValid()) return false;
            if (!Binding->MatchesOwnedCombatBody(Observer,Subject,Version)) { bDirty=true; return false; }
            if (AuthorizationAt<0 || (bContract && AuthorizationAt!=Tick))
            {
                bool Allowed=false;
                if (!FOGSovereigntyService(*Store).CanCommandManifestation(Observer,Subject,Tick,NAME_None,Allowed,Error) ||
                    !Allowed) return false;
                AuthorizationAt=Tick;
            }
        }
        if (bRead) { bValid=true; return true; }
        FOGStoredCombatVitality Saved;
        bool Found=false;
        if (!FOGCombatVitalityService::ReadStored(*Store,Subject,Found,Saved,Error)) return false;
        if (Found)
        {
            if (Saved.EntityId!=Subject || Saved.WorldTick>Tick ||
                (Subject!=Observer && Saved.ReceiptSchema>=2 &&
                    (Saved.IdentityId!=Identity || Saved.VersionId!=Version))) return false;
            bHasHp=FieldHealthText(Saved.CurrentHp,Saved.MaximumHpAtCommit,Text,Fraction,bZero);
            if (!bHasHp) return false;
        }
        bValid=bRead=true;
        return true;
    }
};

void AOGWorldPresentationHud::DrawFieldVitals(AOGWorldPrototypeCharacter& Character,const FOGNativeWorldField& Field,
    FLinearColor Surface,FLinearColor Ink,FLinearColor Subtle,bool bAllowFixture)
{
    auto* GI=GetGameInstance();
    auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Participant=Character.FindComponentByClass<UOGInteractionParticipantComponent>();
    const FOGEntityId Subject=Participant?Participant->GetBoundCanonicalEntityId():FOGEntityId();
    const FOGEntityId Owner=Session && Session->IsBoundToStoredRuler()?Session->BoundRulerId:FOGEntityId();
    bool bZero=false,bKnown=false;
    FString Label;
    float Health=0.f;
    if (Core && Core->IsCoreReady() && Subject.IsValid() && Owner.IsValid() && Character.IsLocallyControlled())
    {
        if (!FieldVitals || FieldVitals->Pawn.Get()!=&Character || FieldVitals->Runtime.Get()!=Core ||
            FieldVitals->Observer!=Owner || FieldVitals->Subject!=Subject)
        {
            FieldVitals=MakeShared<FOGNativeFieldVitals>();
            FieldVitals->Bind(FieldVitals,*Core,Character,Owner,Subject);
        }
        if (FieldVitals->Read(*Core,Character))
        {
            if (FieldVitals->bHasHp)
            {
                Label=FieldVitals->Text; Health=FieldVitals->Fraction; bZero=FieldVitals->bZero;
                bKnown=true;
            }
            else bKnown=Character.ReadPartyHealthForField(Subject,Label,Health,bZero);
        }
        // A missing retained value is not proof of full HP, death or a party wipe.
        if (!bKnown) Label=TEXT("HP unknown");
    }
    else
    {
        FieldVitals.Reset();
        if (bAllowFixture)
            bKnown=Character.ReadPartyHealthForField(
                Character.GetPartySlotEntityForHud(Character.GetControlledPartySlotForHud()),Label,Health,bZero);
        if (!bKnown && !Subject.IsValid() && Character.GetFoundationMaxHealth()>0.f)
        {
            const float BodyHp=Character.GetFoundationHealth();
            const float Maximum=Character.GetFoundationMaxHealth();
            if (FMath::IsFinite(BodyHp) && FMath::IsFinite(Maximum))
            {
                Label=FString::Printf(TEXT("Body HP %.0f / %.0f"),BodyHp,Maximum);
                Health=FMath::Clamp(BodyHp/Maximum,0.f,1.f);
                bKnown=true; bZero=BodyHp<=0.f;
            }
        }
    }

    const float U=Field.Unit,X=Field.Left,Y=Field.Top+Field.MapSize+21.f*U;
    const float W=FMath::Min(194.f*U,Field.Width*.37f);
    const FString Traversal=Character.GetTraversalModeLabelForHud();
    const bool bTravel=!Traversal.IsEmpty() && Traversal!=TEXT("Ground");
    const float Value=Character.GetControlledResourceCurrentForHud();
    const float Max=Character.GetControlledResourceMaxForHud();
    const bool bPool=Character.IsControlledResourceVisibleForHud() && FMath::IsFinite(Value) &&
        FMath::IsFinite(Max) && Max>0.f && Value>=0.f;
    const bool bHealth=!Label.IsEmpty();
    if (!bHealth && !bPool && !bTravel) return;
    const float H=U*(8.f+(bHealth?(bKnown?28.f:21.f):0.f)+(bPool?27.f:0.f)+
        (bKnown && bZero?19.f:0.f)+(bTravel?19.f:0.f));
    DrawGamePanel(Surface,X,Y,W,H);
    const float Inner=W-14.f*U;
    auto Meter=[&](float Top,float Fraction,FLinearColor Tint)
    {
        DrawRect(FLinearColor(.14f,.13f,.19f,.92f),X+7.f*U,Top,Inner,4.f*U);
        if (Fraction>0.f) DrawRect(Tint,X+7.f*U,Top,Inner*Fraction,4.f*U);
    };
    float Line=Y+4.f*U;
    if (bHealth)
    {
        DrawGameText(Label,X+7.f*U,Line,16.f*U,Ink,Inner);
        if (bKnown) Meter(Line+19.f*U,Health,
            Health<=.25f?FLinearColor(.91f,.38f,.34f,.97f):FLinearColor(.40f,.79f,.64f,.97f));
        Line+=(bKnown?28.f:21.f)*U;
    }
    if (bKnown && bZero)
    {
        bool bCanSwitch=false;
        for (int32 I=0;I<Character.GetPartySlotCountForHud();++I)
            if (I!=Character.GetControlledPartySlotForHud() && Character.IsPartySlotAvailableForHud(I))
            { bCanSwitch=true; break; }
        DrawGameText(bCanSwitch?TEXT("Switch available"):TEXT("No HP left"),X+7.f*U,Line,14.f*U,Ink,Inner);
        Line+=19.f*U;
    }
    if (bPool)
    {
        FString Name=Character.GetControlledResourceLabelForHud().ToString();
        if (FOGContentId(Name).IsValid()) Name=UOGNativeUiContentDefinition::LabelOr(TEXT("resource"),
            FOGContentId(Name),FText::FromString(TEXT("Resource"))).ToString();
        else if (Name.Contains(TEXT(":")) || Name.Contains(TEXT("/")) || Name.Contains(TEXT("_")) ||
            Name.Contains(TEXT("."))) Name=TEXT("Resource");
        DrawGameText(FString::Printf(TEXT("%s %.0f / %.0f"),*Name,Value,Max),
            X+7.f*U,Line,15.f*U,Subtle,Inner);
        Meter(Line+18.f*U,FMath::Clamp(Value/Max,0.f,1.f),FLinearColor(.65f,.59f,.88f,.95f));
        Line+=27.f*U;
    }
    if (bTravel) DrawGameText(Traversal,X+7.f*U,Line,14.f*U,Subtle,Inner);
}
