#include "Runtime/OGNarrativePresentation.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "UI/OGNativeDiscourseWidget.h"
#include "Narrative/OGNarrativeSessionSubsystem.h"
#include "UI/OGNativeUiStyle.h"
#include "Runtime/OGCanonicalCharacterPresentation.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Components/AudioComponent.h"
#include "Sound/SoundWave.h"
#include "UObject/StrongObjectPtr.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "IPlatformCrypto.h"
#include "PlatformCryptoTypes.h"
#include "Misc/CoreDelegates.h"
#include "Misc/LexFromString.h"
#include "Misc/SecureHash.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundAttenuation.h"

namespace
{
UOGSharedMotionControllerComponent* SpeakerMotion(AActor* Speaker)
{
    if (!IsValid(Speaker)) return nullptr;
    if (auto* Appearance=Speaker->FindComponentByClass<UOGCharacterAppearanceComponent>())
        return Appearance->GetMotionController();
    TInlineComponentArray<UOGSharedMotionControllerComponent*> Controllers;
    Speaker->GetComponents(Controllers);
    return Controllers.Num()==1?Controllers[0]:nullptr;
}
bool IsHash(const FString& Text)
{
    if (Text.Len()!=64) return false;
    for (TCHAR C:Text) if (!FChar::IsHexDigit(C)) return false;
    return Text.Equals(Text.ToLower(),ESearchCase::CaseSensitive);
}
FOGEntityId ProgressId(const FOGEntityId& Document,const FOGEntityId& Viewer)
{
    FGuid Guid;
    FGuid::ParseExact(FMD5::HashAnsiString(*(TEXT("noworld:discourse:")+Document.ToString()+TEXT(":")+Viewer.ToString())),
        EGuidFormats::Digits,Guid);
    return FOGEntityId(Guid);
}
FString Encode(const TSharedPtr<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Decode(const FString& Text,TSharedPtr<FJsonObject>& Object)
{ return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object)&&Object.IsValid(); }
bool SameId(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,const FOGEntityId& Id)
{ FString Text; return Object->TryGetStringField(Key,Text)&&Text==Id.ToString(); }
bool HasSound(const FOGSemanticAudioEventDefinition& Voice)
{ return Voice.Sound || !Voice.SoftSound.IsNull(); }
// Exact language and transcript are preconditions. A more constrained
// compatible recording supersedes a generic one. Independent identity-only
// and family-only matches remain ambiguous unless a joint match exists.
struct FDiscourseSelection
{
    UOGNarrativePresentationDefinition* Source=nullptr;
    int32 Index=INDEX_NONE;
    int32 Constraints=-1;
    bool Ambiguous=false;
    void Offer(UOGNarrativePresentationDefinition* Definition,int32 I)
    {
        const auto& Cue=Definition->Cues[I];
        const int32 Specificity=int32(Cue.SpeakerIdentity.IsValid())+int32(!Cue.VoiceFamily.IsNone())+
            int32(Cue.SpeakerVersionId.IsValid());
        if (Specificity<Constraints) return;
        if (Specificity==Constraints) { Ambiguous=true; return; }
        Source=Definition; Index=I; Constraints=Specificity; Ambiguous=false;
    }
    bool Valid() const { return Source && !Ambiguous && Source->Cues.IsValidIndex(Index); }
};
bool ViewerAnchor(APlayerController* Controller,const FOGEntityId& Ruler,FOGEntityId& Actor)
{
    auto* Pawn=Controller?Controller->GetPawn():nullptr;
    auto* Session=Pawn && Pawn->GetGameInstance()?Pawn->GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Ruler ||
        !Pawn->IsLocallyControlled() || Pawn->IsHidden() || Pawn->IsActorBeingDestroyed()) return false;
    const auto* Presentation=Pawn->FindComponentByClass<UOGCanonicalCharacterPresentation>();
    if (!Presentation || !Presentation->HasProjection()) return false;
    const auto& Projection=Presentation->GetProjection();
    const auto Expected=Session->SelectedManifestationId.IsValid()?Session->SelectedManifestationId:Ruler;
    if (!Projection.bHasPresence || Projection.Context.EntityId!=Expected || Projection.Context.OwnerEntityId!=Ruler ||
        Projection.Presence.EntityId!=Expected || !Projection.Presence.LocationId.IsValid()) return false;
    Actor=Expected; return true;
}
float ShapeAt(const TArray<FOGSpeechShapeKey>& Keys,double Time)
{
    if (Keys.IsEmpty() || Time<Keys[0].SourceSeconds) return 0.f;
    if (Time==Keys[0].SourceSeconds) return Keys[0].Weight;
    for (int32 I=1;I<Keys.Num();++I) if (Time<Keys[I].SourceSeconds)
        return FMath::Lerp(Keys[I-1].Weight,Keys[I].Weight,
            static_cast<float>((Time-Keys[I-1].SourceSeconds)/(Keys[I].SourceSeconds-Keys[I-1].SourceSeconds)));
    return Keys.Last().Weight;
}
bool ValidSpeechKeys(const TArray<FOGSpeechShapeKey>& Keys)
{
    float Last=-1;
    for (const auto& Key:Keys)
    {
        if (!FMath::IsFinite(Key.SourceSeconds) || Key.SourceSeconds<0 || Key.SourceSeconds<=Last ||
            !FMath::IsFinite(Key.Weight) || Key.Weight<0 || Key.Weight>1) return false;
        Last=Key.SourceSeconds;
    }
    return !Keys.IsEmpty();
}
}

FString FOGNarrativeDeliveryEvidence::TranscriptHash(const FString& Text)
{
    FTCHARToUTF8 Bytes(*Text,Text.Len()); uint8 Digest[32];
    auto Context=IPlatformCrypto::Get().CreateContext();
    if (!Context) return {};
    auto Hasher=Context->CreateSHA256Hasher();
    if (Hasher.Init()!=EPlatformCryptoResult::Success ||
        Hasher.Update(MakeArrayView<const uint8>(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()))!=EPlatformCryptoResult::Success ||
        Hasher.Finalize(MakeArrayView(Digest))!=EPlatformCryptoResult::Success) return {};
    return BytesToHex(Digest,UE_ARRAY_COUNT(Digest)).ToLower();
}

bool FOGNarrativeDeliveryEvidence::MatchesSpeakerAt(const IOGWorldStore& Store,const FOGEntityId& Speaker,
    const FOGNarrativeMediaCue& Cue,int64 Tick,bool& Matches,FString& Error)
{
    Error.Reset(); Matches=false;
    if (Tick<0 || (!Cue.SpeakerIdentity.IsEmpty() && !Cue.SpeakerIdentity.IsValid()) ||
        (!Cue.SpeakerVersionId.IsEmpty() && (!Cue.SpeakerVersionId.IsValid() || !Cue.SpeakerIdentity.IsValid())))
    { Error=TEXT("Invalid discourse admission frontier or voice identity."); return false; }
    // Unassigned narration may use its own exact transcript. A generic
    // waveform is not evidence that it is the named individual's voice.
    if (Speaker.IsValid() && HasSound(Cue.Voice) && !Cue.SpeakerIdentity.IsValid() && Cue.VoiceFamily.IsNone())
        return true;
    if (Cue.SpeakerIdentity.IsValid())
    {
        if (!Speaker.IsValid()) return true;
        bool Found=false; FOGCharacterManifestationRecord M;
        if (!Store.TryReadCharacterManifestation(Speaker,Found,M,Error)) return false;
        if (!Found) return true;
        if (M.ManifestationId!=Speaker || M.AcquisitionWorldTick<0)
        { Error=TEXT("Malformed canonical speaking Manifestation."); return false; }
        if (!M.IsLiveLifecycle() || M.AcquisitionWorldTick>Tick || M.IdentityId!=Cue.SpeakerIdentity ||
            (Cue.SpeakerVersionId.IsValid() && M.ActiveVersionId!=Cue.SpeakerVersionId)) return true;
    }
    if (!Cue.VoiceFamily.IsNone())
    {
        if (!Speaker.IsValid()) return true;
        bool Found=false; FName Kind; FString Json,Family; int64 Revision=0; TSharedPtr<FJsonObject> State;
        if (!Store.TryReadEntity(Speaker,Found,Kind,Json,Revision,Error)) return false;
        if (!Found) return true;
        // Entity revision can advance repeatedly at the same World tick.
        // Only the Manifestation acquisition above is a canonical clock.
        if (Revision<0 || !UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) || !Decode(Json,State))
        { if (Error.IsEmpty()) Error=TEXT("Malformed canonical voice-family state."); return false; }
        if (!State->HasField(TEXT("voice_family"))) return true;
        if (!State->HasTypedField<EJson::String>(TEXT("voice_family")) ||
            !State->TryGetStringField(TEXT("voice_family"),Family) || Family.Len()>=NAME_SIZE ||
            Family!=Family.TrimStartAndEnd())
        { Error=TEXT("Malformed voice-family identity."); return false; }
        if (Family.IsEmpty() || FName(*Family)!=Cue.VoiceFamily) return true;
    }
    Matches=true;
    return true;
}

const FOGDefinitionReference* UOGNarrativePresentationDefinition::GetPinnedEditionBase(FName& Variant) const
{
    Variant=Cues.IsEmpty()?NAME_None:Cues[0].SpokenLanguage;
    return StandardEdition.Id.IsValid()?&StandardEdition:nullptr;
}

bool UOGNarrativePresentationDefinition::ValidateResolvedReferences(
    const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!StandardEdition.Id.IsValid()) return true;
    const auto* Base=Cast<UOGNarrativePresentationDefinition>(Resolve(System,StandardEdition.Id));
    if (!Base || Base==this || !Base->StandardEdition.Id.IsEmpty())
    { Error=TEXT("An additional voice language requires the original installed dialogue definition."); return false; }

    // Compare the actual selectors (including the family-only case), not
    // just a cue label or a language. Timing and vocal performance can
    // differ. An add-on cannot replace an existing rendition, introduce a
    // different line, grant Auto or select a new speaker or scene.
    TMultiMap<FName,const FOGNarrativeMediaCue*> Originals;
    for (const auto& Parent:Base->Cues) Originals.Add(Parent.CueId,&Parent);
    for (const auto& Cue:Cues)
    {
        bool bMatched=false;
        for (auto It=Originals.CreateConstKeyIterator(Cue.CueId);It;++It)
        {
            const auto& Parent=*It.Value();
            if (Parent.SpeakerIdentity!=Cue.SpeakerIdentity || Parent.SpeakerVersionId!=Cue.SpeakerVersionId ||
                Parent.VoiceFamily!=Cue.VoiceFamily) continue;
            if (Parent.SpokenLanguage==Cue.SpokenLanguage)
            { Error=TEXT("The original definition already provides that voice selection."); return false; }
            if (Parent.DialogueId!=Cue.DialogueId || Parent.NodeId!=Cue.NodeId ||
                !Parent.TranscriptSha256.Equals(Cue.TranscriptSha256,ESearchCase::CaseSensitive) ||
                Parent.bAutoAdvanceAfterVoice!=Cue.bAutoAdvanceAfterVoice ||
                Parent.DeliveryAction!=Cue.DeliveryAction || Parent.DeliveryContext!=Cue.DeliveryContext ||
                Parent.DeliverySourceClip!=Cue.DeliverySourceClip || Parent.ListenerPartTag!=Cue.ListenerPartTag ||
                Parent.ListenerSocket!=Cue.ListenerSocket || Parent.bCameraEnabled!=Cue.bCameraEnabled ||
                (Cue.bCameraEnabled && (Cue.CameraSeconds!=Parent.CameraSeconds ||
                    !FOGNativeCameraProfile::StaticStruct()->CompareScriptStruct(&Cue.Camera,&Parent.Camera,0)))) continue;
            bMatched=true;
        }
        if (!bMatched)
        { Error=TEXT("Additional speech does not match the original transcript, speaker and performance authority."); return false; }
    }
    return true;
}

bool UOGNarrativePresentationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || Cues.IsEmpty())
    { Error=TEXT("Narrative presentation needs an original source and native cues."); return false; }
    const bool bSupplement=StandardEdition.Id.IsValid();
    if (bSupplement ? (StandardEdition.System!=System || StandardEdition.Id==DefinitionId || StandardEdition.MinimumVersion<1) :
        (!StandardEdition.System.IsNone() || !StandardEdition.Id.IsEmpty() || StandardEdition.MinimumVersion!=1))
    { Error=TEXT("Specify an exact original dialogue edition or leave the supplement reference empty."); return false; }
    TSet<FString> Names,Selectors;
    for (const auto& Cue:Cues)
    {
        if (bSupplement && (Cue.SpokenLanguage!=Cues[0].SpokenLanguage || !HasSound(Cue.Voice)))
        { Error=TEXT("A voice-language supplement requires one recorded language throughout."); return false; }
        const FString Variant=Cue.CueId.ToString()+TEXT("|")+Cue.SpokenLanguage.ToString()+TEXT("|")+
            Cue.SpeakerIdentity.ToString()+TEXT("|")+Cue.SpeakerVersionId.ToString()+TEXT("|")+Cue.VoiceFamily.ToString();
        if (Cue.CueId.IsNone() || Names.Contains(Variant) || Cue.SpokenLanguage.IsNone() ||
            (!Cue.SpeakerIdentity.IsEmpty() && !Cue.SpeakerIdentity.IsValid()) ||
            (!Cue.SpeakerVersionId.IsEmpty() && (!Cue.SpeakerVersionId.IsValid() || !Cue.SpeakerIdentity.IsValid())) ||
            Cue.DialogueId.IsValid()!=Cue.NodeId.IsValid() || !IsHash(Cue.TranscriptSha256) ||
            !FMath::IsFinite(Cue.CameraSeconds) || Cue.CameraSeconds<0 ||
            (Cue.bAutoAdvanceAfterVoice && !HasSound(Cue.Voice)))
        { Error=TEXT("Speech cues require unique names, exact text, language and supported timing."); return false; }
        Names.Add(Variant);
        if (Cue.DialogueId.IsValid())
        {
            const FString Key=Cue.DialogueId.ToString()+TEXT("|")+Cue.NodeId.ToString()+TEXT("|")+
                Cue.SpokenLanguage.ToString()+TEXT("|")+Cue.SpeakerIdentity.ToString()+TEXT("|")+
                Cue.SpeakerVersionId.ToString()+TEXT("|")+Cue.VoiceFamily.ToString();
            if (Selectors.Contains(Key)) { Error=TEXT("Dialogue media selection is ambiguous."); return false; }
            Selectors.Add(Key);
        }
        if (Cue.bCameraEnabled && (!Cue.Camera.Validate(Error) || Cue.CameraSeconds<=0 ||
            Cue.Camera.Keys.Last().SourceSeconds>Cue.CameraSeconds)) return false;
        if (!FMath::IsFinite(Cue.Voice.Gain) || Cue.Voice.Gain<0 || Cue.Voice.Gain>1 ||
            Cue.Voice.Category!=EOGSemanticAudioCategory::Voice ||
            (Cue.Voice.bSpatial && HasSound(Cue.Voice) && !Cue.Voice.Attenuation && Cue.Voice.SoftAttenuation.IsNull()))
        { Error=TEXT("Narrative voice requires its actual voice route and spatial attenuation."); return false; }
        const bool HasDelivery=!Cue.DeliveryAction.IsNone();
        const bool HasGaze=!Cue.ListenerGaze.IsEmpty();
        const bool Performance=HasDelivery || HasGaze || !Cue.SpeechExpressions.IsEmpty() || !Cue.SpeechShapes.IsEmpty();
        if ((Performance && (!HasSound(Cue.Voice) || (!Cue.SpeakerIdentity.IsValid() && Cue.VoiceFamily.IsNone()))) ||
            HasDelivery!=!Cue.DeliveryContext.IsNone() || HasDelivery!=!Cue.DeliverySourceClip.IsNone() ||
            HasGaze!=!Cue.ListenerPartTag.IsNone() || HasGaze!=!Cue.ListenerSocket.IsNone() ||
            (HasGaze && !ValidSpeechKeys(Cue.ListenerGaze)) ||
            (Cue.Voice.Sound && !Cue.Voice.SoftSound.IsNull() &&
                Cue.Voice.Sound->GetPathName()!=Cue.Voice.SoftSound.ToSoftObjectPath().ToString()))
        { Error=TEXT("A dialogue performance needs a compatible speaker, one waveform, exact gaze target and complete optional source selector."); return false; }
        TSet<FName> Expressions;
        for (const auto& Track:Cue.SpeechExpressions)
        {
            if (Track.Semantic.IsNone() || Expressions.Contains(Track.Semantic) || !ValidSpeechKeys(Track.Keys))
            { Error=TEXT("Speech expressions require unique semantics with ordered waveform samples."); return false; }
            Expressions.Add(Track.Semantic);
        }
        TMap<FName,TSet<FName>> Shapes;
        for (const auto& Track:Cue.SpeechShapes)
        {
            if (!HasSound(Cue.Voice) || Track.MorphTarget.IsNone() || Shapes.FindOrAdd(Track.ComponentTag).Contains(Track.MorphTarget) || !ValidSpeechKeys(Track.Keys))
            { Error=TEXT("Speech shapes require actual voice media and unique native morph tracks."); return false; }
            Shapes.FindOrAdd(Track.ComponentTag).Add(Track.MorphTarget);
        }
    }
    return true;
}

void UOGNativeNarrativePresenter::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    Collection.InitializeDependency<UOGGameCoreSubsystem>();
    Collection.InitializeDependency<UOGGate12RulerSessionSubsystem>();
    Core=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
    if (Core.IsValid())
    {
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ReleaseWorld);
        Core->OnCanonicalWorldEventsCommitted.AddUObject(this,&ThisClass::Observe);
    }
    FString Error; FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error);
    ProfileHandle=FOGPlayerProfileSettingsService::OnSettingsChanged().AddWeakLambda(this,[this](const FOGPlayerProfileSettings& P)
    {
        const bool Changed=Profile.VoiceLanguage!=P.VoiceLanguage;
        Profile=P;
        // A language change cannot continue the previous waveform with another
        // language's facial timing or silently count the interrupted line done.
        if (Changed)
        {
            StopMedia(); DialogueWitness.Reset();
            bRefreshLineMedia=Active.Lines.IsValidIndex(LineIndex);
        }
        if (Audio.IsValid()) Audio->ApplyProfile(P);
    });
    BackgroundHandle=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(this,&ThisClass::Background);
    ForegroundHandle=FCoreDelegates::ApplicationHasEnteredForegroundDelegate.AddUObject(this,&ThisClass::Foreground);
    bInitialized=true;
}
void UOGNativeNarrativePresenter::Deinitialize()
{
    bInitialized=false;
    if (Core.IsValid())
    { Core->OnCanonicalRuntimeReleasing.RemoveAll(this); Core->OnCanonicalWorldEventsCommitted.RemoveAll(this); }
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(BackgroundHandle);
    FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Remove(ForegroundHandle);
    FOGPlayerProfileSettingsService::OnSettingsChanged().Remove(ProfileHandle);
    ReleaseWorld(); Core.Reset(); Super::Deinitialize();
}
bool UOGNativeNarrativePresenter::IsTickable() const
{ return bInitialized&&!IsTemplate()&&GetWorld()&&GetWorld()->IsGameWorld(); }
TStatId UOGNativeNarrativePresenter::GetStatId() const
{ RETURN_QUICK_DECLARE_CYCLE_STAT(UOGNativeNarrativePresenter,STATGROUP_Tickables); }
void UOGNativeNarrativePresenter::Background()
{ bBackground=true; if (Audio.IsValid()) Audio->PauseSemanticEvent(AudioEvent,true); }
void UOGNativeNarrativePresenter::Foreground()
{ bBackground=false; if (Audio.IsValid()) Audio->PauseSemanticEvent(AudioEvent,bPaused); }
void UOGNativeNarrativePresenter::PausePresentation(bool Paused)
{ bPaused=Paused; if (Audio.IsValid()) Audio->PauseSemanticEvent(AudioEvent,bPaused||bBackground); }

void UOGNativeNarrativePresenter::Observe(const TArray<FOGWorldEvent>& Events)
{
    for (const auto& Event:Events) if (Event.EventType==TEXT("narrative.authored")) bNeedsRecovery=true;
}
void UOGNativeNarrativePresenter::ReleaseWorld()
{
    CancelAuthoredChoiceReview();
    StopMedia();
    if (Widget) Widget->RemoveFromParent(); Widget=nullptr;
    if (CreatedAudio)
    { if (auto* Owner=CreatedAudio->GetOwner()) Owner->RemoveInstanceComponent(CreatedAudio); CreatedAudio->DestroyComponent(); }
    Audio.Reset(); CreatedAudio=nullptr;
    Active={}; DocumentSources.Reset(); Pending.Reset(); Observed.Reset(); BoundRuler={}; BoundStore=nullptr;
    BoundDatabaseEpoch=0; PendingCursor=0; DialogueWitness.Reset(); bNeedsRecovery=true; LineIndex=0;
}
void UOGNativeNarrativePresenter::SuspendDocument(bool Requeue)
{
    CancelAuthoredChoiceReview();
    if (Requeue && Active.DocumentId.IsValid()) Pending.AddUnique(Active.DocumentId);
    StopMedia(); if (Widget) Widget->RemoveFromParent(); Active={}; DocumentSources.Reset(); bPaused=false;
}

bool UOGNativeNarrativePresenter::ReadProgress(const FOGAuthoredNarrativePresentation& Document,
    int32& Next,bool& Finished,FString& Error) const
{
    Next=0; Finished=false;
    if (!BoundStore) return false;
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!BoundStore->TryReadEntity(ProgressId(Document.DocumentId,Document.ViewerId),Found,Kind,Json,Revision,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> State; FString Index,Schema; int32 Parsed=0;
    if (Revision<0 || Kind!=TEXT("narrative_presentation_progress") ||
        !UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) || !Decode(Json,State) ||
        !State->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.discourse-progress.v1") ||
        !SameId(State,TEXT("document_id"),Document.DocumentId) || !SameId(State,TEXT("viewer_id"),Document.ViewerId) ||
        !SameId(State,TEXT("source_receipt"),Document.ReceiptId) ||
        !State->TryGetStringField(TEXT("next_line"),Index) || !LexTryParseString(Parsed,*Index) ||
        FString::FromInt(Parsed)!=Index || Parsed<0 || Parsed>Document.Lines.Num() ||
        !State->TryGetBoolField(TEXT("finished"),Finished))
    { Error=TEXT("Discourse presentation lost its exact source or continuation."); return false; }
    Next=Parsed; return true;
}
bool UOGNativeNarrativePresenter::SaveProgress(int32 Next,bool Dismissed,FString& Error)
{
    if (!Core.IsValid() || Core->GetWorldStore()!=BoundStore || !BoundStore || BoundStore->IsWriteTransactionActive() ||
        !Active.DocumentId.IsValid() || !Active.Lines.IsValidIndex(LineIndex) || Active.ViewerId!=BoundRuler ||
        Next!=(Dismissed?LineIndex:LineIndex+1) || (!Dismissed && (!IsValid(Widget.Get()) ||
            !Widget->IsInViewport() || !Widget->IsVisible())))
    { Error=TEXT("Discourse progress requires the current displayed line and viewer."); return false; }
    if (!BoundStore->BeginTransaction(Error)) return false;
    const auto Fail=[&]() { FString Rollback; BoundStore->RollbackTransaction(Rollback); return false; };
    FOGAuthoredNarrativePresentation Fresh;
    const int64 Tick=Core->GetCanonicalWorldTick();
    if (!FOGNarrativeAuthorshipService(*BoundStore,Core->GetOptionalPackageHost()).ReadPresentation(
        Active.DocumentId,BoundRuler,Tick,Fresh,Error) || Fresh.DocumentId!=Active.DocumentId ||
        Fresh.ViewerId!=BoundRuler || Fresh.ReceiptId!=Active.ReceiptId || Fresh.LocationId!=Active.LocationId ||
        Fresh.PresentationDefinitionId!=Active.PresentationDefinitionId || Fresh.Lines.Num()!=Active.Lines.Num()) return Fail();
    const auto& Shown=Active.Lines[LineIndex];
    const auto& Current=Fresh.Lines[LineIndex];
    if (Shown.LineId.IsEmpty() || !Shown.LineId.Equals(Current.LineId,ESearchCase::CaseSensitive) ||
        Shown.SpeakerId!=Current.SpeakerId || Shown.PresentationId!=Current.PresentationId ||
        !Shown.Text.Equals(Current.Text,ESearchCase::CaseSensitive) ||
        !Shown.SelectedChoiceId.Equals(Current.SelectedChoiceId,ESearchCase::CaseSensitive) ||
        Shown.ChoiceSelectionReceipt!=Current.ChoiceSelectionReceipt)
    { Error=TEXT("The displayed discourse line changed before its continuation."); return Fail(); }
    int32 Existing=0; bool Finished=false;
    if (!ReadProgress(Fresh,Existing,Finished,Error)) return Fail();
    if (Finished || Existing!=LineIndex) { Error=TEXT("Discourse presentation advanced in another context."); return Fail(); }
    auto Data=MakeShared<FJsonObject>(); Data->SetStringField(TEXT("schema"),TEXT("noworld.discourse-progress.v1"));
    Data->SetStringField(TEXT("document_id"),Active.DocumentId.ToString());
    Data->SetStringField(TEXT("viewer_id"),BoundRuler.ToString());
    Data->SetStringField(TEXT("source_receipt"),Active.ReceiptId.ToString());
    Data->SetStringField(TEXT("next_line"),FString::FromInt(Next));
    if (!Dismissed)
    {
        Data->SetStringField(TEXT("previous_line"),FString::FromInt(LineIndex));
        Data->SetStringField(TEXT("presented_line_id"),Fresh.Lines[LineIndex].LineId);
    }
    Data->SetBoolField(TEXT("finished"),Dismissed||Next==Active.Lines.Num());
    Data->SetBoolField(TEXT("dismissed"),Dismissed); Data->SetBoolField(TEXT("grants_character_knowledge"),false);
    FOGWorldEvent Event; Event.EventId=FOGEntityId::NewId(); Event.EventType=TEXT("narrative.presentation.advanced");
    Event.WorldTick=Tick; Event.PrimaryEntity=BoundRuler; Event.RelatedEntities={Active.DocumentId,Active.ReceiptId};
    Event.PayloadJson=Encode(Data);
    if (!BoundStore->UpsertEntity(ProgressId(Active.DocumentId,BoundRuler),TEXT("narrative_presentation_progress"),Tick,
        Event.PayloadJson,Error) || !BoundStore->AppendWorldEvent(Event,Error)) return Fail();
    if (!Dismissed && !FOGNarrativeAuthorshipService(*BoundStore,Core->GetOptionalPackageHost()).ObservePresentation(Event,Tick,Error))
        return Fail();
    if (!BoundStore->CommitTransaction(Error)) return Fail();
    return true;
}

bool UOGNativeNarrativePresenter::OpenDocument(const FOGEntityId& Document,FString& Error)
{
    auto* Ruler=GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    if (!Core.IsValid() || !Core->IsCoreReady() || !Ruler || !Ruler->IsBoundToStoredRuler() ||
        Core->GetWorldStore()!=BoundStore || Active.DocumentId.IsValid()) return false;
    FOGAuthoredNarrativePresentation View;
    if (!FOGNarrativeAuthorshipService(*BoundStore,Core->GetOptionalPackageHost()).ReadPresentation(
        Document,Ruler->BoundRulerId,Core->GetCanonicalWorldTick(),View,Error)) return false;
    int32 Next=0; bool Finished=false;
    if (!ReadProgress(View,Next,Finished,Error)) return false;
    if (Finished || Next>=View.Lines.Num()) return true;
    auto* PC=GetWorld()?GetWorld()->GetFirstPlayerController():nullptr;
    if (!PC || !PC->IsLocalController() || !PC->GetPawn()) return false;
    if (View.LocationId.IsValid())
    {
        const auto* Presentation=PC->GetPawn()->FindComponentByClass<UOGCanonicalCharacterPresentation>();
        if (!Presentation || !Presentation->HasProjection() || !Presentation->GetProjection().bHasPresence ||
            Presentation->GetProjection().Presence.LocationId!=View.LocationId) return false;
    }
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return false;
    TArray<TSharedPtr<FOGDefinitionConsumerLease>> Retained;
    for (const auto& Ref:View.SourceReferences)
    {
        auto* Source=Library->Resolve(Ref.System,Ref.Id);
        auto Lease=Library->AcquireConsumer(Ref.System,Ref.Id,Source,Core->GetOptionalPackageHost(),Error);
        if (!Lease) return false;
        Retained.Add(MakeShareable(Lease.Release()));
    }
    Active=MoveTemp(View); DocumentSources=MoveTemp(Retained); LineIndex=Next;
    if (!Widget) Widget=CreateWidget<UOGNativeDiscourseWidget>(PC);
    if (!Widget) { Active={}; DocumentSources.Reset(); return false; }
    if (!Widget->IsInViewport()) Widget->AddToViewport(220);
    ShowLine(); return true;
}
void UOGNativeNarrativePresenter::ShowLine()
{
    CancelAuthoredChoiceReview();
    StopMedia(); bPaused=false; bRefreshLineMedia=false;
    if (!Active.Lines.IsValidIndex(LineIndex) || !Widget) return;
    const auto& Line=Active.Lines[LineIndex];
    // Hidden canonical names are not substitute presentation labels.
    Widget->Present(this,Active.Title,FString(),Line.Text,LineIndex+1==Active.Lines.Num());
    Widget->PresentChoices(Line);
    const auto Source=Line.PresentationId.IsValid()?Line.PresentationId:Active.PresentationDefinitionId;
    if (Source.IsValid()) StartMedia(Source,FName(*Line.LineId),Line.Text,Line.SpeakerId);
}
void UOGNativeNarrativePresenter::NextLine()
{
    if (bApplyingAuthoredChoice) return;
    CancelAuthoredChoiceReview();
    if (!Active.DocumentId.IsValid()) return;
    FString Error;
    if (!SaveProgress(LineIndex+1,false,Error)) { UE_LOG(LogTemp,Warning,TEXT("Discourse continuation: %s"),*Error); SuspendDocument(false); return; }
    ++LineIndex;
    if (LineIndex<Active.Lines.Num()) ShowLine();
    else { StopMedia(); if (Widget) Widget->RemoveFromParent(); Active={}; DocumentSources.Reset(); }
}
void UOGNativeNarrativePresenter::DismissDocument()
{
    if (bApplyingAuthoredChoice) return;
    CancelAuthoredChoiceReview();
    if (!Active.DocumentId.IsValid()) return;
    FString Error;
    if (!SaveProgress(LineIndex,true,Error)) { UE_LOG(LogTemp,Warning,TEXT("Discourse dismissal: %s"),*Error); SuspendDocument(false); return; }
    StopMedia(); if (Widget) Widget->RemoveFromParent(); Active={}; DocumentSources.Reset();
}
bool UOGNativeNarrativePresenter::HasSpeakerBinding(AActor* Actor,const FOGEntityId& Entity) const
{
    if (!IsValid(Actor) || Actor->GetWorld()!=GetWorld() || Actor->IsHidden() || Actor->IsActorBeingDestroyed() ||
        !BoundStore || !Entity.IsValid()) return false;
    const auto* Presentation=Actor->FindComponentByClass<UOGCanonicalCharacterPresentation>();
    bool Bound=Presentation && Presentation->HasProjection();
    if (Bound && Presentation->GetProjection().Context.EntityId!=Entity) return false;
    if (const auto* Appearance=Actor->FindComponentByClass<UOGCharacterAppearanceComponent>())
    {
        bool Found=false; FOGCharacterManifestationRecord Copy; FString Error;
        if (Appearance->IsOwnedManifestationBound())
        {
            if (!BoundStore->TryReadCharacterManifestation(Entity,Found,Copy,Error) || !Found ||
                !Appearance->MatchesOwnedManifestation(Copy.OwningRulerId,Entity)) return false;
            Bound=true;
        }
        else if (!Bound || !Appearance->GetMotionController()) return false;
    }
    return Bound;
}

bool UOGNativeNarrativePresenter::VerifyDialogueActors(AActor* Subject,AActor* Observer,
    const FOGEntityId& Speaker,const FOGContentId& Dialogue,const FOGContentId& Node) const
{
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGNarrativeSessionSubsystem>():nullptr;
    FOGNarrativeContext Context; FOGNarrativeDialogueState State; FString Error;
    return Session && BoundStore && IsValid(Subject) && IsValid(Observer) &&
        !Subject->IsHidden() && !Observer->IsHidden() && Subject!=Observer &&
        Session->SubjectActor.Get()==Subject && Session->SubjectInteractor.Get()==Observer &&
        Session->ResolveWorldSubject(*Subject,Observer,Context,Error) &&
        Context.SubjectId==Speaker && Context.RulerId==BoundRuler &&
        FOGNarrativeService(*BoundStore).ReadDialogue(Context,Dialogue,State,Error) &&
        State.bExists && !State.bInterrupted && State.NodeId==Node;
}

bool UOGNativeNarrativePresenter::RetainPerformer(const FOGCanonicalReadStamp& Stamp,
    APlayerController* Viewer,const FOGNarrativeMediaCue& Cue)
{
    auto* Actor=SpeakerBody.Get();
    auto* Observer=Viewer?Viewer->GetPawn():nullptr;
    if (!Viewer || SpeakerBody.IsStale() || (Actor && (Actor->IsHidden() || Actor->IsActorBeingDestroyed() ||
        Actor->GetWorld()!=GetWorld()))) return false;
    const bool Dialogue=Cue.DialogueId.IsValid();
    auto* Ruler=GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    if (!Ruler) return false;
    const auto Listener=Ruler->SelectedManifestationId.IsValid()?Ruler->SelectedManifestationId:BoundRuler;
    if (Dialogue)
    {
        auto* Session=GetGameInstance()->GetSubsystem<UOGNarrativeSessionSubsystem>();
        if (!Actor || !Observer || !Session || Session->SubjectActor.Get()!=Actor ||
            Session->SubjectInteractor.Get()!=Observer || Observer->IsHidden()) return false;
    }
    const FVector Here=Actor?Actor->GetActorLocation():FVector::ZeroVector;
    const FVector There=Observer?Observer->GetActorLocation():FVector::ZeroVector;
    if (!MediaObservation.IsSet() || MediaObservation.GetValue()!=Stamp || Listener!=ObservedListener ||
        (Dialogue && (LastSubjectLocation!=Here || LastObserverLocation!=There)))
    {
        if (!MatchesSpeaker(Cue,MediaSpeaker) ||
            (Dialogue && !VerifyDialogueActors(Actor,Observer,MediaSpeaker,Cue.DialogueId,Cue.NodeId)) ||
            (!Dialogue && Actor && !HasSpeakerBinding(Actor,MediaSpeaker))) return false;
        MediaObservation=Stamp; ObservedListener=Listener;
        LastSubjectLocation=Here; LastObserverLocation=There;
    }
    return true;
}

AActor* UOGNativeNarrativePresenter::FindBody(const FOGEntityId& Entity) const
{
    if (!Entity.IsValid() || !GetWorld()) return nullptr;
    AActor* Found=nullptr;
    for (TActorIterator<AActor> It(GetWorld());It;++It)
    {
        if (!HasSpeakerBinding(*It,Entity)) continue;
        if (Found) return nullptr;
        Found=*It;
    }
    return Found;
}
bool UOGNativeNarrativePresenter::MatchesSpeaker(const FOGNarrativeMediaCue& Cue,const FOGEntityId& Speaker) const
{
    if (!BoundStore || !Core.IsValid() || Core->GetWorldStore()!=BoundStore ||
        BoundStore->IsWriteTransactionActive()) return false;
    bool Matches=false; FString Error;
    return FOGNarrativeDeliveryEvidence::MatchesSpeakerAt(*BoundStore,Speaker,Cue,Core->GetCanonicalWorldTick(),Matches,Error) && Matches;
}
bool UOGNativeNarrativePresenter::StartMedia(const FOGContentId& Id,FName CueName,const FString& Text,
    const FOGEntityId& Speaker,const FOGContentId& Dialogue,const FOGContentId& Node,AActor* Subject,AActor* Observer)
{
    auto* Library=UOGDefinitionLibrary::Get();
    auto* PC=GetWorld()?GetWorld()->GetFirstPlayerController():nullptr;
    if (bStoppingMedia || !Library || !Core.IsValid() || !PC || !PC->IsLocalController() ||
        (Dialogue.IsValid() && (Observer!=PC->GetPawn() || !VerifyDialogueActors(Subject,Observer,Speaker,Dialogue,Node)))) return false;
    auto* Definition=Cast<UOGNarrativePresentationDefinition>(Library->Resolve(UOGNarrativePresentationDefinition::SystemId(),Id));
    FString Error; if (!Definition || !Definition->ValidateDefinition(Error)) return false;
    // A stored narrative names its original definition. A dialogue, in
    // contrast, may have already selected the exact language in its
    // transcript/actor pass below.
    if (!Dialogue.IsValid() && Definition->StandardEdition.Id.IsValid()) return false;
    const FString Hash=FOGNarrativeDeliveryEvidence::TranscriptHash(Text);
    const FName Preferred=Profile.VoiceLanguage.IsNone()?FName(TEXT("ja")):Profile.VoiceLanguage;
    FDiscourseSelection Selection;
    for (int32 I=0;I<Definition->Cues.Num();++I)
    {
        const auto& Cue=Definition->Cues[I];
        const bool Key=Dialogue.IsValid()?(Cue.DialogueId==Dialogue&&Cue.NodeId==Node):
            !Cue.DialogueId.IsValid() && Cue.CueId==CueName;
        const FName Language=Profile.VoiceLanguage.IsNone()?FName(TEXT("ja")):Profile.VoiceLanguage;
        if (!Key || Cue.SpokenLanguage!=Language || !Cue.TranscriptSha256.Equals(Hash,ESearchCase::CaseSensitive) ||
            !MatchesSpeaker(Cue,Speaker)) continue;
        Selection.Offer(Definition,I);
    }
    if (!Selection.Source && !Dialogue.IsValid())
    {
        TArray<UDataAsset*> Sources;
        Library->List(UOGNarrativePresentationDefinition::SystemId(),UOGNarrativePresentationDefinition::StaticClass(),Sources);
        for (auto* Asset:Sources)
        {
            auto* Extra=Cast<UOGNarrativePresentationDefinition>(Asset);
            if (!Extra || Extra->StandardEdition.Id!=Id || Extra->Cues.IsEmpty() ||
                Extra->Cues[0].SpokenLanguage!=Preferred || !Extra->ValidateDefinition(Error)) continue;
            for (int32 I=0;I<Extra->Cues.Num();++I)
            {
                const auto& Cue=Extra->Cues[I];
                if (!Cue.DialogueId.IsValid() && Cue.CueId==CueName && Cue.SpokenLanguage==Preferred &&
                    Cue.TranscriptSha256.Equals(Hash,ESearchCase::CaseSensitive) && MatchesSpeaker(Cue,Speaker))
                    Selection.Offer(Extra,I);
            }
        }
    }
    if (!Selection.Valid()) return false;
    Definition=Selection.Source;
    const int32 Index=Selection.Index;
    TStrongObjectPtr<UOGNarrativePresentationDefinition> KeepAlive(Definition);
    const auto* Selected=&Definition->Cues[Index];
    auto Lease=Library->AcquireConsumer(Definition->System,Definition->DefinitionId,Definition,Core->GetOptionalPackageHost(),Error);
    if (!Lease) return false;
    StopMedia();
    if (!KeepAlive.IsValid() || !IsValid(PC) || !Core.IsValid() || !Core->IsCoreReady() ||
        Core->GetWorldStore()!=BoundStore || !Lease->ValidateResidency(Error) ||
        Library->Resolve(Definition->System,Definition->DefinitionId)!=Definition ||
        Selected->SpokenLanguage!=(Profile.VoiceLanguage.IsNone()?FName(TEXT("ja")):Profile.VoiceLanguage) ||
        !MatchesSpeaker(*Selected,Speaker) ||
        (Dialogue.IsValid() && (PC->GetPawn()!=Observer || !VerifyDialogueActors(Subject,Observer,Speaker,Dialogue,Node))))
        return false;
    MediaSource=MakeShareable(Lease.Release()); MediaDefinition=Definition; MediaCueIndex=Index; MediaSpeaker=Speaker;
    AudioEvent=FName(*FString::Printf(TEXT("native.discourse.%u_%llu"),GetUniqueID(),static_cast<unsigned long long>(NextMediaId++)));
    const FName Started=AudioEvent;
    bool Accepted=false;
    ON_SCOPE_EXIT { if (!Accepted && AudioEvent==Started) StopMedia(); };
    SpeakerBody=Dialogue.IsValid()?Subject:FindBody(Speaker); ViewerPawn=PC->GetPawn(); ViewerTarget=PC->GetViewTarget();
    AActor* Owner=PC->GetPawn()?static_cast<AActor*>(PC->GetPawn()):static_cast<AActor*>(PC);
    if (Audio.IsValid() && Audio->GetOwner()!=Owner) Audio.Reset();
    if (!Audio.IsValid())
    {
        if (CreatedAudio)
        { if (auto* Previous=CreatedAudio->GetOwner()) Previous->RemoveInstanceComponent(CreatedAudio); CreatedAudio->DestroyComponent(); CreatedAudio=nullptr; }
        TInlineComponentArray<UOGSemanticAudioRuntime*> Existing; Owner->GetComponents(Existing);
        for (auto* Candidate:Existing) if (IsValid(Candidate)) { Audio=Candidate; break; }
        if (!Audio.IsValid())
        {
            CreatedAudio=NewObject<UOGSemanticAudioRuntime>(Owner);
            Owner->AddInstanceComponent(CreatedAudio); CreatedAudio->RegisterComponent();
            CreatedAudio->ConfigureRoutes(nullptr,nullptr,nullptr,nullptr,false,false); Audio=CreatedAudio;
        }
    }
    if (!Audio.IsValid() || !Audio->IsRegistered() || MediaDefinition!=Definition || MediaCueIndex!=Index || AudioEvent!=Started) return false;
    Audio->ApplyProfile(Profile);
    if (!Audio.IsValid() || MediaDefinition!=Definition || MediaCueIndex!=Index || AudioEvent!=Started) return false;
    auto Voice=Selected->Voice; Voice.Category=EOGSemanticAudioCategory::Voice;
    Voice.bWorldOnly=false; Voice.bUiEvent=false;
    Voice.Captions.Reset(); Voice.bAllowCaptionWithoutSound=false;
    const bool SpatialAllowed=!Voice.bSpatial || (SpeakerBody.IsValid() && PC->LineOfSightTo(SpeakerBody.Get()));
    if (HasSound(Voice) && SpatialAllowed && Audio->RegisterVerifiedEventDefinition(Started,Voice,MediaSource,Error))
    {
        if (!Audio.IsValid() || AudioEvent!=Started) return false;
        Audio->OnSemanticEventPlayed.AddUObject(this,&ThisClass::AttachVoiceObserver);
        Audio->PlaySemanticEvent(AudioEvent,SpeakerBody.IsValid()?SpeakerBody->GetActorLocation():FVector::ZeroVector);
        if (MediaDefinition!=Definition || MediaCueIndex!=Index || AudioEvent!=Started) return false;
    }
    if (Selected->bCameraEnabled)
    {
        TArray<AActor*> Subjects;
        if (SpeakerBody.IsValid() && PC->LineOfSightTo(SpeakerBody.Get()))
        {
            Subjects.Add(SpeakerBody.Get());
            if (PC->GetPawn() && PC->GetPawn()!=SpeakerBody.Get()) Subjects.Add(PC->GetPawn());
        }
        else if (!Speaker.IsValid() && HasDocument() && Active.Kind==TEXT("opening") &&
            ViewerAnchor(PC,BoundRuler,OpeningAnchor))
        {
            // A wordless camera subject does not make the viewer a speaker.
            // No remote or absent participant is ever substituted.
            Subjects.Add(PC->GetPawn());
        }
        if (!Subjects.IsEmpty())
            if (auto* Director=GetWorld()->GetSubsystem<UOGNativeCameraDirector>())
                Director->Request(this,PC,Subjects,Selected->Camera,MediaSource,CameraHandle,Error);
    }
    if (MediaDefinition!=Definition || MediaCueIndex!=Index || AudioEvent!=Started) return false;
    if (Selected->SpeechExpressions.IsEmpty() && Selected->ListenerGaze.IsEmpty() &&
        SpeakerBody.IsValid() && !SpeakerMotion(SpeakerBody.Get()) &&
        !SpeakerBody->FindComponentByClass<UOGCharacterAppearanceComponent>() &&
        !SpeakerBody->FindComponentByClass<UOGSharedMotionControllerComponent>())
    {
        TInlineComponentArray<USkeletalMeshComponent*> Meshes; SpeakerBody->GetComponents(Meshes);
        TArray<FFaceValue> CandidateFace;
        bool Complete=true;
        for (int32 I=0;I<Selected->SpeechShapes.Num() && Complete;++I)
        {
            const auto& Shape=Selected->SpeechShapes[I]; int32 Matches=0;
            for (auto* Mesh:Meshes) if (IsValid(Mesh) && Mesh->IsRegistered() && !Mesh->bHiddenInGame &&
                Mesh->GetVisibleFlag() && Mesh->GetSkeletalMeshAsset() &&
                (Shape.ComponentTag.IsNone() || Mesh->ComponentHasTag(Shape.ComponentTag)) && Mesh->GetSkeletalMeshAsset()->FindMorphTarget(Shape.MorphTarget))
            {
                if (CandidateFace.ContainsByPredicate([&](const auto& V){return V.Mesh.Get()==Mesh && V.Morph==Shape.MorphTarget;}))
                { Complete=false; break; }
                FFaceValue Value; Value.Mesh=Mesh; Value.Asset=Mesh->GetSkeletalMeshAsset(); Value.Morph=Shape.MorphTarget; Value.TrackIndex=I;
                Value.Original=Value.Last=Mesh->GetMorphTarget(Shape.MorphTarget); CandidateFace.Add(Value); ++Matches;
            }
            Complete&=Matches>0 && (Shape.ComponentTag.IsNone() || Matches==1);
        }
        if (Complete) FaceValues=MoveTemp(CandidateFace);
    }
    Accepted=true;
    return true;
}
void UOGNativeNarrativePresenter::RestoreFace()
{
    if (auto* Body=FaceAppearance.Get()) Body->ReleaseExpressionPerformance(this,AudioEvent);
    FaceAppearance.Reset();
    if (auto* Motion=FaceController.Get()) Motion->ReleasePartMorphLayer(AudioEvent);
    FaceController.Reset();
    StopDelivery();
    for (const auto& Value:FaceValues) if (auto* Mesh=Value.Mesh.Get())
        if (Value.Asset.IsValid() && Mesh->GetSkeletalMeshAsset()==Value.Asset.Get() && FMath::IsNearlyEqual(Mesh->GetMorphTarget(Value.Morph),Value.Last)) Mesh->SetMorphTarget(Value.Morph,Value.Original);
    FaceValues.Reset();
}
void UOGNativeNarrativePresenter::UpdateFace(double Seconds)
{
    if (!MediaDefinition || !MediaDefinition->Cues.IsValidIndex(MediaCueIndex)) return;
    const auto& Cue=MediaDefinition->Cues[MediaCueIndex];
    const auto& Shapes=Cue.SpeechShapes;
    if (Shapes.IsEmpty() && Cue.SpeechExpressions.IsEmpty() && Cue.ListenerGaze.IsEmpty() && Cue.DeliverySourceClip.IsNone()) return;
    if (!FMath::IsFinite(Seconds) || Seconds<0) { RestoreFace(); return; }
    auto* Motion=SpeakerMotion(SpeakerBody.Get());
    if (Motion!=FaceController.Get() || FaceController.IsStale()) RestoreFace();
    if (IsValid(Motion))
    {
        const FName Event=AudioEvent;
        if (!UpdateDelivery(*Motion,Cue,Seconds))
        {
            if (AudioEvent==Event) RestoreFace();
            return;
        }
        if (AudioEvent!=Event || !IsValid(Motion) || Motion!=SpeakerMotion(SpeakerBody.Get())) return;
        // Follow wardrobe replacement at the current native audio position.
        // Never reconstruct visemes from rendered text or wall-clock time.
        const auto& Parts=Motion->GetNativeParts();
        TArray<TMap<FName,float>> Weights; Weights.SetNum(Parts.Num());
        for (const auto& Shape:Shapes)
        {
            const FName Native=Shape.bExactNativeMorph?Shape.MorphTarget:Motion->ResolveSourceMorph(Shape.MorphTarget);
            if (Native.IsNone()) { RestoreFace(); return; }
            const float Weight=ShapeAt(Shape.Keys,Seconds); int32 Matches=0;
            for (int32 I=0;I<Parts.Num();++I)
                if (Parts[I] && Parts[I]->IsRegistered() && Parts[I]->GetSkeletalMeshAsset() &&
                    (Shape.ComponentTag.IsNone() || Parts[I]->ComponentHasTag(Shape.ComponentTag)) && Parts[I]->GetSkeletalMeshAsset()->FindMorphTarget(Native))
                {
                    if (Weights[I].Contains(Native)) { RestoreFace(); return; }
                    Weights[I].Add(Native,Weight); ++Matches;
                }
            // Partial viseme publication would silently misrepresent the authored
            // performance. Keep the actual audio, but release incompatible facial layers.
            if (Matches==0 || (!Shape.ComponentTag.IsNone() && Matches!=1)) { RestoreFace(); return; }
        }
        if (!Cue.SpeechExpressions.IsEmpty() || !Cue.ListenerGaze.IsEmpty())
        {
            auto* Appearance=SpeakerBody.IsValid()?SpeakerBody->FindComponentByClass<UOGCharacterAppearanceComponent>():nullptr;
            if (!Appearance || Appearance->GetMotionController()!=Motion) { RestoreFace(); return; }
            TMap<FName,float> Semantics;
            for (const auto& Track:Cue.SpeechExpressions) Semantics.Add(Track.Semantic,ShapeAt(Track.Keys,Seconds));
            const float Attention=ShapeAt(Cue.ListenerGaze,Seconds);
            auto* Observer=Attention>0?ObserveListener(Cue):nullptr;
            FString Error;
            // A hidden/occluded listener removes only the aim. Keep the
            // waveform-bound expression rather than staring at a stale point.
            if (!Appearance->ReplaceExpressionPerformance(this,AudioEvent,MoveTemp(Semantics),Observer,
                Observer?Cue.ListenerSocket:NAME_None,Observer?Attention:0.f,Error))
            { RestoreFace(); return; }
            FaceAppearance=Appearance;
        }
        if (!Motion->ReplacePartMorphLayer(AudioEvent,MoveTemp(Weights))) { RestoreFace(); return; }
        FaceController=Motion;
        return;
    }
    for (auto& Value:FaceValues) if (auto* Mesh=Value.Mesh.Get())
    {
        if (!Value.Asset.IsValid() || Mesh->GetSkeletalMeshAsset()!=Value.Asset.Get()) continue;
        if (!FMath::IsNearlyEqual(Mesh->GetMorphTarget(Value.Morph),Value.Last)) continue;
        if (!Shapes.IsValidIndex(Value.TrackIndex)) continue;
        const auto& Track=Shapes[Value.TrackIndex];
        if (Track.MorphTarget==Value.Morph && (Track.ComponentTag.IsNone() || Mesh->ComponentHasTag(Track.ComponentTag)))
        { Value.Last=ShapeAt(Track.Keys,Seconds); Mesh->SetMorphTarget(Value.Morph,Value.Last); }
    }
}
void UOGNativeNarrativePresenter::StopMedia()
{
    if (bStoppingMedia) return;
    TGuardValue<bool> Stopping(bStoppingMedia,true);
    if (auto* Player=VoicePlayer.Get()) Player->OnAudioPlaybackPercentNative.RemoveAll(this);
    if (Audio.IsValid()) Audio->OnSemanticEventPlayed.RemoveAll(this);
    VoicePlayer.Reset(); VerifiedWave.Reset(); WaveDuration=0; LastNativeSeconds=-1; VoiceInstance=0;
    bTimingInvalid=false; bSawWaveEnd=false; MediaObservation.Reset(); ObservedListener={};
    if (GetWorld()) if (auto* Camera=GetWorld()->GetSubsystem<UOGNativeCameraDirector>()) Camera->ReleaseAll(this,true);
    CameraHandle.Invalidate(); RestoreFace();
    if (Audio.IsValid() && !AudioEvent.IsNone()) { Audio->StopSemanticEvent(AudioEvent); Audio->UnregisterEventDefinition(AudioEvent); }
    AudioEvent=NAME_None; MediaDefinition=nullptr; MediaSource.Reset(); MediaCueIndex=INDEX_NONE;
    SpeakerBody.Reset(); ViewerPawn.Reset(); ViewerTarget.Reset(); MediaSpeaker={}; OpeningAnchor={}; CameraElapsed=0; bSawPlayingVoice=false;
}
void UOGNativeNarrativePresenter::PresentDialogue(const FOGNarrativeContext& Context,const FOGContentId& Dialogue,
    const FOGNarrativeConversationView& View,AActor* Speaker,AActor* Observer)
{
    if (HasDocument()) return;
    if (!View.State.bExists || View.State.bInterrupted || !Speaker || !Observer) { CloseDialogue(); return; }
    const FString Witness=Context.RulerId.ToString()+TEXT("|")+Context.SubjectId.ToString()+TEXT("|")+
        Dialogue.ToString()+TEXT("|")+View.State.NodeId.ToString()+TEXT("|")+FOGNarrativeDeliveryEvidence::TranscriptHash(View.Text);
    if (Witness==DialogueWitness) return;
    CloseDialogue(); DialogueWitness=Witness;
    if (!Core.IsValid() || Core->GetWorldStore()!=BoundStore || Context.RulerId!=BoundRuler) return;
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return;
    TArray<UDataAsset*> Sources; Library->List(UOGNarrativePresentationDefinition::SystemId(),UOGNarrativePresentationDefinition::StaticClass(),Sources);
    FDiscourseSelection Candidate;
    const FString Transcript=FOGNarrativeDeliveryEvidence::TranscriptHash(View.Text);
    const FName Language=Profile.VoiceLanguage.IsNone()?FName(TEXT("ja")):Profile.VoiceLanguage;
    for (auto* Asset:Sources) if (auto* D=Cast<UOGNarrativePresentationDefinition>(Asset))
        for (int32 I=0;I<D->Cues.Num();++I)
        {
            const auto& Cue=D->Cues[I];
            if (Cue.SpokenLanguage==Language && Cue.DialogueId==Dialogue && Cue.NodeId==View.State.NodeId &&
                Cue.TranscriptSha256.Equals(Transcript,ESearchCase::CaseSensitive) && MatchesSpeaker(Cue,Context.SubjectId)) Candidate.Offer(D,I);
        }
    if (Candidate.Valid()) StartMedia(Candidate.Source->DefinitionId,NAME_None,View.Text,Context.SubjectId,Dialogue,View.State.NodeId,Speaker,Observer);
}
void UOGNativeNarrativePresenter::CloseDialogue()
{ DialogueWitness.Reset(); if (!HasDocument()) StopMedia(); }

void UOGNativeNarrativePresenter::Tick(float Delta)
{
    auto* Ruler=GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    if (!Core.IsValid() || !Core->IsCoreReady() || !Ruler || !Ruler->IsBoundToStoredRuler())
    { if (BoundStore) ReleaseWorld(); return; }
    FOGCanonicalReadStamp Stamp;
    if (!Core->GetWorldStore() || !Core->GetWorldStore()->TryGetCanonicalReadStamp(Stamp)) return;
    if (BoundStore!=Core->GetWorldStore() || BoundRuler!=Ruler->BoundRulerId || BoundDatabaseEpoch!=Stamp.DatabaseEpoch)
    { ReleaseWorld(); BoundStore=Core->GetWorldStore(); BoundRuler=Ruler->BoundRulerId; BoundDatabaseEpoch=Stamp.DatabaseEpoch; }
    if (!BoundStore || BoundStore->IsWriteTransactionActive() || bBackground) return;
    if (bNeedsRecovery)
    {
        TArray<FOGEntityId> Documents; FString Error;
        if (FOGNarrativeAuthorshipService(*BoundStore,Core->GetOptionalPackageHost()).ListPresentations(
            BoundRuler,Core->GetCanonicalWorldTick(),Documents,Error))
        {
            for (const auto& Id:Documents) if (!Observed.Contains(Id)) { Observed.Add(Id); Pending.Add(Id); }
            bNeedsRecovery=false;
        }
    }
    auto* Mode=GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>();
    if (HasDocument())
    {
        bool Retained=Mode && Mode->GetMode()==EOGPresentationMode::World;
        FString SourceError;
        for (const auto& Source:DocumentSources) Retained&=Source.IsValid() && Source->ValidateResidency(SourceError);
        auto* PC=GetWorld()->GetFirstPlayerController();
        const auto* Presentation=PC && PC->GetPawn()?PC->GetPawn()->FindComponentByClass<UOGCanonicalCharacterPresentation>():nullptr;
        if (Active.LocationId.IsValid()) Retained&=Presentation && Presentation->HasProjection() &&
            Presentation->GetProjection().bHasPresence && Presentation->GetProjection().Presence.LocationId==Active.LocationId;
        if (!Retained) SuspendDocument();
        else if (bRefreshLineMedia && !bPaused && Active.Lines.IsValidIndex(LineIndex))
        {
            bRefreshLineMedia=false;
            const auto& Line=Active.Lines[LineIndex];
            const auto Source=Line.PresentationId.IsValid()?Line.PresentationId:Active.PresentationDefinitionId;
            if (Source.IsValid()) StartMedia(Source,FName(*Line.LineId),Line.Text,Line.SpeakerId);
        }
    }
    if (!HasDocument() && DialogueWitness.IsEmpty() && !Pending.IsEmpty() && Mode && Mode->GetMode()==EOGPresentationMode::World)
    {
        FString Error;
        PendingCursor%=Pending.Num();
        // A scene waiting for another location does not block unrelated,
        // already-disclosed discourse that has its actual physical context.
        if (OpenDocument(Pending[PendingCursor],Error)) Pending.RemoveAt(PendingCursor);
        else ++PendingCursor;
    }
    if (!MediaDefinition) return;
    TStrongObjectPtr<UOGNarrativePresentationDefinition> KeepAlive(MediaDefinition.Get());
    auto* PC=GetWorld()->GetFirstPlayerController(); FString Error;
    FOGEntityId CurrentAnchor;
    if (!PC || !MediaDefinition->Cues.IsValidIndex(MediaCueIndex) ||
        (OpeningAnchor.IsValid() && (!ViewerAnchor(PC,BoundRuler,CurrentAnchor) || CurrentAnchor!=OpeningAnchor)) ||
        PC->GetPawn()!=ViewerPawn.Get() || PC->GetViewTarget()!=ViewerTarget.Get() ||
        !MediaSource || !MediaSource->ValidateResidency(Error) ||
        !RetainPerformer(Stamp,PC,MediaDefinition->Cues[MediaCueIndex]))
    { StopMedia(); DialogueWitness.Reset(); return; }
    if (bPaused) return;
    FOGSemanticAudioTransport Transport;
    const bool HasTransport=Audio.IsValid() && Audio->ReadSemanticTransport(AudioEvent,Transport);
    bSawPlayingVoice|=HasTransport&&Transport.bPlaying;
    const auto& Cue=MediaDefinition->Cues[MediaCueIndex];
    if (HasTransport && !Transport.bPending && VoiceInstance && VoiceInstance!=Transport.Instance)
    { StopMedia(); return; }
    const bool VerifiedTime=HasTransport && !bTimingInvalid && Transport.bHasNativeSourceTime &&
        VoiceInstance!=0 && VoiceInstance==Transport.Instance && VoicePlayer.IsValid() && VerifiedWave.IsValid() &&
        VoicePlayer->Sound==VerifiedWave.Get() && LastNativeSeconds>=0 && LastNativeSeconds<=WaveDuration &&
        Transport.NativeSourceSeconds==LastNativeSeconds;
    const FName Event=AudioEvent;
    if (VerifiedTime && Transport.bPlaying) UpdateFace(Transport.NativeSourceSeconds);
    else if (!HasTransport || (!Transport.bPending && !Transport.bPaused)) RestoreFace();
    if (Event!=AudioEvent || KeepAlive.Get()!=MediaDefinition.Get() || !KeepAlive.IsValid()) return;
    if (!HasTransport || (!Transport.bPending&&!Transport.bPaused)) CameraElapsed+=FMath::Max(0.f,Delta);
    if (auto* Camera=GetWorld()->GetSubsystem<UOGNativeCameraDirector>();Camera && CameraHandle.IsValid())
    {
        const double Time=HasTransport&&Transport.bHasNativeSourceTime?Transport.NativeSourceSeconds:CameraElapsed;
        if (Time>Cue.CameraSeconds) { Camera->Release(CameraHandle,this); CameraHandle.Invalidate(); }
        else Camera->UpdateSourceTime(CameraHandle,this,Time);
    }
    const bool HasUnselectedChoices=Active.Lines.IsValidIndex(LineIndex) &&
        !Active.Lines[LineIndex].Choices.IsEmpty() && Active.Lines[LineIndex].SelectedChoiceId.IsEmpty();
    if (HasDocument() && !HasUnselectedChoices && Cue.bAutoAdvanceAfterVoice && bSawPlayingVoice &&
        bSawWaveEnd && !bTimingInvalid && !HasTransport) NextLine();
}

void UOGNativeNarrativePresenter::CancelAuthoredChoiceReview()
{
    PendingChoiceId.Reset(); PendingChoiceToken.Reset(); PendingChoiceRequest={};
    if (auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGNarrativeSessionSubsystem>():nullptr)
        Session->ClearAuthoredChoiceReview();
    if (Widget && Active.Lines.IsValidIndex(LineIndex)) Widget->PresentChoices(Active.Lines[LineIndex]);
}
void UOGNativeNarrativePresenter::ReviewAuthoredChoice(const FString& ChoiceId)
{
    if (bApplyingAuthoredChoice || bBackground || !Widget || !Active.Lines.IsValidIndex(LineIndex)) return;
    CancelAuthoredChoiceReview();
    const auto& Line=Active.Lines[LineIndex];
    if (!Line.SelectedChoiceId.IsEmpty()) return;
    const auto* Choice=Line.Choices.FindByPredicate([&](const auto& Value){return Value.ChoiceId==ChoiceId;});
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGNarrativeSessionSubsystem>():nullptr;
    if (!Choice || !Session) return;
    FOGAuthoredNarrativeChoiceReview Review; FString Error;
    if (!Session->ReviewAuthoredChoice(Active.DocumentId,Line.LineId,ChoiceId,Review,Error))
    {
        UE_LOG(LogTemp,Warning,TEXT("Authored choice review: %s"),*Error);
        Widget->PresentChoices(Line,FOGNativeUiStyle::ActionFailure(TEXT("narrative"),Error).ToString()); return;
    }
    if (Review.bAlreadySelected)
    {
        Active.Lines[LineIndex].SelectedChoiceId=Review.SelectedChoiceId;
        Active.Lines[LineIndex].ChoiceSelectionReceipt=Review.SelectionReceipt;
        Widget->PresentChoices(Active.Lines[LineIndex]); return;
    }
    const bool CanConfirm=Review.Preview.bCanApply&&!Review.ChoiceToken.IsEmpty();
    if (CanConfirm)
    { PendingChoiceId=ChoiceId; PendingChoiceToken=Review.ChoiceToken; PendingChoiceRequest=FOGEntityId::NewId(); }
    Widget->PresentChoiceReview(Choice->Text,Review.Preview,CanConfirm);
}
void UOGNativeNarrativePresenter::ConfirmAuthoredChoice()
{
    if (bApplyingAuthoredChoice || bBackground || !Widget || !Core.IsValid() ||
        PendingChoiceToken.IsEmpty() || !PendingChoiceRequest.IsValid() || !Active.Lines.IsValidIndex(LineIndex)) return;
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGNarrativeSessionSubsystem>():nullptr;
    if (!Session) return;
    const FOGEntityId Document=Active.DocumentId,Receipt=Active.ReceiptId,Request=PendingChoiceRequest;
    const FString LineId=Active.Lines[LineIndex].LineId,ChoiceId=PendingChoiceId,Token=PendingChoiceToken;
    TGuardValue<bool> Applying(bApplyingAuthoredChoice,true);
    FString Error;
    const bool Success=Session->ConfirmAuthoredChoice(Document,LineId,ChoiceId,Token,Request,Error);
    CancelAuthoredChoiceReview();
    if (Document!=Active.DocumentId || Receipt!=Active.ReceiptId || !Widget ||
        !Active.Lines.IsValidIndex(LineIndex) || Active.Lines[LineIndex].LineId!=LineId) return;
    if (!Success)
    {
        UE_LOG(LogTemp,Warning,TEXT("Authored choice execution: %s"),*Error);
        Widget->PresentChoices(Active.Lines[LineIndex],FOGNativeUiStyle::ActionFailure(TEXT("narrative"),Error).ToString());
        return;
    }
    auto* Store=Core->GetWorldStore(); FOGAuthoredNarrativePresentation Fresh;
    if (!Store || Store!=BoundStore ||
        !FOGNarrativeAuthorshipService(*Store,Core->GetOptionalPackageHost()).ReadPresentation(
            Document,BoundRuler,Core->GetCanonicalWorldTick(),Fresh,Error) ||
        Fresh.ReceiptId!=Receipt || !Fresh.Lines.IsValidIndex(LineIndex) || Fresh.Lines[LineIndex].LineId!=LineId)
    { SuspendDocument(); return; }
    Active=MoveTemp(Fresh); Widget->PresentChoices(Active.Lines[LineIndex]);
}
