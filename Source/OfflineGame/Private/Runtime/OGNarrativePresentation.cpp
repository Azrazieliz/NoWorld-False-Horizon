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
FString TextHash(const FString& Text)
{
    FTCHARToUTF8 Bytes(*Text); uint8 Digest[32];
    auto Context=IPlatformCrypto::Get().CreateContext();
    if (!Context) return {};
    auto Hasher=Context->CreateSHA256Hasher();
    if (Hasher.Init()!=EPlatformCryptoResult::Success ||
        Hasher.Update(MakeArrayView<const uint8>(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()))!=EPlatformCryptoResult::Success ||
        Hasher.Finalize(MakeArrayView(Digest))!=EPlatformCryptoResult::Success) return {};
    return BytesToHex(Digest,UE_ARRAY_COUNT(Digest)).ToLower();
}
bool IsHash(const FString& Text)
{
    if (Text.Len()!=64) return false;
    for (TCHAR C:Text) if (!FChar::IsHexDigit(C)) return false;
    return Text==Text.ToLower();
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
        const int32 Specificity=int32(Cue.SpeakerIdentity.IsValid())+int32(!Cue.VoiceFamily.IsNone());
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
    if (Time<=Keys[0].SourceSeconds) return Keys[0].Weight;
    for (int32 I=1;I<Keys.Num();++I) if (Time<Keys[I].SourceSeconds)
        return FMath::Lerp(Keys[I-1].Weight,Keys[I].Weight,
            static_cast<float>((Time-Keys[I-1].SourceSeconds)/(Keys[I].SourceSeconds-Keys[I-1].SourceSeconds)));
    return Keys.Last().Weight;
}
}

bool UOGNarrativePresentationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || Cues.IsEmpty())
    { Error=TEXT("Narrative presentation needs an original source and native cues."); return false; }
    TSet<FString> Names,Selectors;
    for (const auto& Cue:Cues)
    {
        const FString Variant=Cue.CueId.ToString()+TEXT("|")+Cue.SpokenLanguage.ToString()+TEXT("|")+
            Cue.SpeakerIdentity.ToString()+TEXT("|")+Cue.VoiceFamily.ToString();
        if (Cue.CueId.IsNone() || Names.Contains(Variant) || Cue.SpokenLanguage.IsNone() ||
            Cue.DialogueId.IsValid()!=Cue.NodeId.IsValid() || !IsHash(Cue.TranscriptSha256) ||
            !FMath::IsFinite(Cue.CameraSeconds) || Cue.CameraSeconds<0 ||
            (Cue.bAutoAdvanceAfterVoice && !HasSound(Cue.Voice)))
        { Error=TEXT("Speech cues require unique names, exact text, language and supported timing."); return false; }
        Names.Add(Variant);
        if (Cue.DialogueId.IsValid())
        {
            const FString Key=Cue.DialogueId.ToString()+TEXT("|")+Cue.NodeId.ToString()+TEXT("|")+
                Cue.SpokenLanguage.ToString()+TEXT("|")+Cue.SpeakerIdentity.ToString()+TEXT("|")+Cue.VoiceFamily.ToString();
            if (Selectors.Contains(Key)) { Error=TEXT("Dialogue media selection is ambiguous."); return false; }
            Selectors.Add(Key);
        }
        if (Cue.bCameraEnabled && (!Cue.Camera.Validate(Error) || Cue.CameraSeconds<=0 ||
            Cue.Camera.Keys.Last().SourceSeconds>Cue.CameraSeconds)) return false;
        if (!FMath::IsFinite(Cue.Voice.Gain) || Cue.Voice.Gain<0 || Cue.Voice.Gain>1 ||
            Cue.Voice.Category!=EOGSemanticAudioCategory::Voice ||
            (Cue.Voice.bSpatial && HasSound(Cue.Voice) && !Cue.Voice.Attenuation && Cue.Voice.SoftAttenuation.IsNull()))
        { Error=TEXT("Narrative voice requires its actual voice route and spatial attenuation."); return false; }
        TMap<FName,TSet<FName>> Shapes;
        for (const auto& Track:Cue.SpeechShapes)
        {
            if (!HasSound(Cue.Voice) || Track.MorphTarget.IsNone() || Shapes.FindOrAdd(Track.ComponentTag).Contains(Track.MorphTarget) || Track.Keys.IsEmpty())
            { Error=TEXT("Speech shapes require actual voice media and unique native morph tracks."); return false; }
            Shapes.FindOrAdd(Track.ComponentTag).Add(Track.MorphTarget); float Last=-1;
            for (const auto& Key:Track.Keys)
            {
                if (!FMath::IsFinite(Key.SourceSeconds) || Key.SourceSeconds<=Last ||
                    !FMath::IsFinite(Key.Weight) || Key.Weight<0 || Key.Weight>1)
                { Error=TEXT("Speech shapes require ordered source time and valid morph weights."); return false; }
                Last=Key.SourceSeconds;
            }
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
    bool Found=false; FName Kind; FString Json; int64 Tick=0;
    if (!BoundStore->TryReadEntity(ProgressId(Document.DocumentId,Document.ViewerId),Found,Kind,Json,Tick,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> State; FString Index,Schema; int32 Parsed=0;
    if (Kind!=TEXT("narrative_presentation_progress") || !Decode(Json,State) ||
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
    if (!Core.IsValid() || Core->GetWorldStore()!=BoundStore || !BoundStore ||
        BoundStore->IsWriteTransactionActive() || !Active.DocumentId.IsValid() || Next<LineIndex || Next>Active.Lines.Num()) return false;
    if (!BoundStore->BeginTransaction(Error)) return false;
    const auto Fail=[&]() { FString Rollback; BoundStore->RollbackTransaction(Rollback); return false; };
    FOGAuthoredNarrativePresentation Fresh;
    const int64 Tick=Core->GetCanonicalWorldTick();
    if (!FOGNarrativeAuthorshipService(*BoundStore,Core->GetOptionalPackageHost()).ReadPresentation(
        Active.DocumentId,BoundRuler,Tick,Fresh,Error) || Fresh.ReceiptId!=Active.ReceiptId || Fresh.Lines.Num()!=Active.Lines.Num()) return Fail();
    int32 Existing=0; bool Finished=false;
    if (!ReadProgress(Fresh,Existing,Finished,Error)) return Fail();
    if (Finished || Existing>LineIndex) { Error=TEXT("Discourse presentation advanced in another context."); return Fail(); }
    auto Data=MakeShared<FJsonObject>(); Data->SetStringField(TEXT("schema"),TEXT("noworld.discourse-progress.v1"));
    Data->SetStringField(TEXT("document_id"),Active.DocumentId.ToString());
    Data->SetStringField(TEXT("viewer_id"),BoundRuler.ToString());
    Data->SetStringField(TEXT("source_receipt"),Active.ReceiptId.ToString());
    Data->SetStringField(TEXT("next_line"),FString::FromInt(Next));
    if (!Dismissed && Next==LineIndex+1 && Fresh.Lines.IsValidIndex(LineIndex))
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
    if (!FOGNarrativeAuthorshipService(*BoundStore,Core->GetOptionalPackageHost()).ObservePresentation(Event,Tick,Error))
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
AActor* UOGNativeNarrativePresenter::FindBody(const FOGEntityId& Entity) const
{
    if (!Entity.IsValid() || !GetWorld()) return nullptr;
    AActor* Found=nullptr;
    for (TActorIterator<AActor> It(GetWorld());It;++It)
    {
        if (It->IsHidden() || It->IsActorBeingDestroyed()) continue;
        const auto* Presentation=It->FindComponentByClass<UOGCanonicalCharacterPresentation>();
        if (!Presentation || !Presentation->HasProjection() || Presentation->GetProjection().Context.EntityId!=Entity) continue;
        if (Found) return nullptr;
        Found=*It;
    }
    return Found;
}
bool UOGNativeNarrativePresenter::MatchesSpeaker(const FOGNarrativeMediaCue& Cue,const FOGEntityId& Speaker) const
{
    if (!BoundStore) return false;
    if (Cue.SpeakerIdentity.IsValid())
    {
        bool Found=false; FOGCharacterManifestationRecord M; FString Error;
        if (!BoundStore->TryReadCharacterManifestation(Speaker,Found,M,Error) || !Found || M.IdentityId!=Cue.SpeakerIdentity) return false;
    }
    if (!Cue.VoiceFamily.IsNone())
    {
        bool Found=false; FName Kind; FString Json,Error,Family; int64 Tick; TSharedPtr<FJsonObject> State;
        if (!BoundStore->TryReadEntity(Speaker,Found,Kind,Json,Tick,Error) || !Found || !Decode(Json,State) ||
            !State->TryGetStringField(TEXT("voice_family"),Family) || FName(*Family)!=Cue.VoiceFamily) return false;
    }
    return true;
}
bool UOGNativeNarrativePresenter::StartMedia(const FOGContentId& Id,FName CueName,const FString& Text,
    const FOGEntityId& Speaker,const FOGContentId& Dialogue,const FOGContentId& Node)
{
    auto* Library=UOGDefinitionLibrary::Get();
    auto* PC=GetWorld()?GetWorld()->GetFirstPlayerController():nullptr;
    if (!Library || !Core.IsValid() || !PC || !PC->IsLocalController()) return false;
    auto* Definition=Cast<UOGNarrativePresentationDefinition>(Library->Resolve(UOGNarrativePresentationDefinition::SystemId(),Id));
    FString Error; if (!Definition || !Definition->ValidateDefinition(Error)) return false;
    const FString Hash=TextHash(Text);
    FDiscourseSelection Selection;
    for (int32 I=0;I<Definition->Cues.Num();++I)
    {
        const auto& Cue=Definition->Cues[I];
        const bool Key=Dialogue.IsValid()?(Cue.DialogueId==Dialogue&&Cue.NodeId==Node):Cue.CueId==CueName;
        const FName Language=Profile.VoiceLanguage.IsNone()?FName(TEXT("ja")):Profile.VoiceLanguage;
        if (!Key || Cue.SpokenLanguage!=Language || Cue.TranscriptSha256!=Hash || !MatchesSpeaker(Cue,Speaker)) continue;
        Selection.Offer(Definition,I);
    }
    if (!Selection.Valid()) return false;
    const int32 Index=Selection.Index;
    const auto* Selected=&Definition->Cues[Index];
    auto Lease=Library->AcquireConsumer(Definition->System,Definition->DefinitionId,Definition,Core->GetOptionalPackageHost(),Error);
    if (!Lease) return false;
    StopMedia();
    MediaSource=MakeShareable(Lease.Release()); MediaDefinition=Definition; MediaCueIndex=Index; MediaSpeaker=Speaker;
    SpeakerBody=FindBody(Speaker); ViewerPawn=PC->GetPawn(); ViewerTarget=PC->GetViewTarget();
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
    Audio->ApplyProfile(Profile);
    auto Voice=Selected->Voice; Voice.Category=EOGSemanticAudioCategory::Voice;
    Voice.bWorldOnly=false; Voice.bUiEvent=false;
    Voice.Captions.Reset(); Voice.bAllowCaptionWithoutSound=false;
    AudioEvent=FName(*FString::Printf(TEXT("native.discourse.%u.%llu"),GetUniqueID(),static_cast<unsigned long long>(NextMediaId++)));
    const bool SpatialAllowed=!Voice.bSpatial || (SpeakerBody.IsValid() && PC->LineOfSightTo(SpeakerBody.Get()));
    if (HasSound(Voice) && SpatialAllowed && Audio->RegisterVerifiedEventDefinition(AudioEvent,Voice,MediaSource,Error))
        Audio->PlaySemanticEvent(AudioEvent,SpeakerBody.IsValid()?SpeakerBody->GetActorLocation():FVector::ZeroVector);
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
    if (SpeakerBody.IsValid() && !SpeakerMotion(SpeakerBody.Get()) &&
        !SpeakerBody->FindComponentByClass<UOGCharacterAppearanceComponent>() &&
        !SpeakerBody->FindComponentByClass<UOGSharedMotionControllerComponent>())
    {
        TInlineComponentArray<USkeletalMeshComponent*> Meshes; SpeakerBody->GetComponents(Meshes);
        TArray<FFaceValue> CandidateFace;
        bool Complete=true;
        for (int32 I=0;I<Selected->SpeechShapes.Num() && Complete;++I)
        {
            const auto& Shape=Selected->SpeechShapes[I]; int32 Matches=0;
            for (auto* Mesh:Meshes) if (IsValid(Mesh) && Mesh->IsRegistered() && Mesh->GetSkeletalMeshAsset() &&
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
    return true;
}
void UOGNativeNarrativePresenter::RestoreFace()
{
    if (auto* Motion=FaceController.Get()) Motion->ReleasePartMorphLayer(AudioEvent);
    FaceController.Reset();
    for (const auto& Value:FaceValues) if (auto* Mesh=Value.Mesh.Get())
        if (Value.Asset.IsValid() && Mesh->GetSkeletalMeshAsset()==Value.Asset.Get() && FMath::IsNearlyEqual(Mesh->GetMorphTarget(Value.Morph),Value.Last)) Mesh->SetMorphTarget(Value.Morph,Value.Original);
    FaceValues.Reset();
}
void UOGNativeNarrativePresenter::UpdateFace(double Seconds)
{
    if (!MediaDefinition || !MediaDefinition->Cues.IsValidIndex(MediaCueIndex)) return;
    const auto& Shapes=MediaDefinition->Cues[MediaCueIndex].SpeechShapes;
    if (Shapes.IsEmpty()) return;
    if (!FMath::IsFinite(Seconds) || Seconds<0) { RestoreFace(); return; }
    auto* Motion=SpeakerMotion(SpeakerBody.Get());
    if (Motion!=FaceController.Get()) RestoreFace();
    if (IsValid(Motion))
    {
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
        Dialogue.ToString()+TEXT("|")+View.State.NodeId.ToString()+TEXT("|")+TextHash(View.Text);
    if (Witness==DialogueWitness) return;
    CloseDialogue(); DialogueWitness=Witness;
    if (!Core.IsValid() || Core->GetWorldStore()!=BoundStore || Context.RulerId!=BoundRuler) return;
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return;
    TArray<UDataAsset*> Sources; Library->List(UOGNarrativePresentationDefinition::SystemId(),UOGNarrativePresentationDefinition::StaticClass(),Sources);
    FDiscourseSelection Candidate;
    const FString Transcript=TextHash(View.Text);
    const FName Language=Profile.VoiceLanguage.IsNone()?FName(TEXT("ja")):Profile.VoiceLanguage;
    for (auto* Asset:Sources) if (auto* D=Cast<UOGNarrativePresentationDefinition>(Asset))
        for (int32 I=0;I<D->Cues.Num();++I)
        {
            const auto& Cue=D->Cues[I];
            if (Cue.SpokenLanguage==Language && Cue.DialogueId==Dialogue && Cue.NodeId==View.State.NodeId &&
                Cue.TranscriptSha256==Transcript && MatchesSpeaker(Cue,Context.SubjectId)) Candidate.Offer(D,I);
        }
    if (Candidate.Valid()) StartMedia(Candidate.Source->DefinitionId,NAME_None,View.Text,Context.SubjectId,Dialogue,View.State.NodeId);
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
    auto* PC=GetWorld()->GetFirstPlayerController(); FString Error;
    FOGEntityId CurrentAnchor;
    if (!PC || (OpeningAnchor.IsValid() && (!ViewerAnchor(PC,BoundRuler,CurrentAnchor) || CurrentAnchor!=OpeningAnchor)) ||
        PC->GetPawn()!=ViewerPawn.Get() || PC->GetViewTarget()!=ViewerTarget.Get() ||
        !MediaSource || !MediaSource->ValidateResidency(Error) ||
        SpeakerBody.IsStale() || (SpeakerBody.IsValid() && (SpeakerBody->IsHidden() ||
            !SpeakerBody->FindComponentByClass<UOGCanonicalCharacterPresentation>() ||
            SpeakerBody->FindComponentByClass<UOGCanonicalCharacterPresentation>()->GetProjection().Context.EntityId!=MediaSpeaker)))
    { StopMedia(); return; }
    if (bPaused) return;
    FOGSemanticAudioTransport Transport;
    const bool HasTransport=Audio.IsValid() && Audio->ReadSemanticTransport(AudioEvent,Transport);
    bSawPlayingVoice|=HasTransport&&Transport.bPlaying;
    const auto& Cue=MediaDefinition->Cues[MediaCueIndex];
    if (HasTransport && Transport.bHasNativeSourceTime && Transport.bPlaying) UpdateFace(Transport.NativeSourceSeconds);
    else if (!HasTransport || (Transport.bPlaying && !Transport.bHasNativeSourceTime)) RestoreFace();
    if (!HasTransport || (!Transport.bPending&&!Transport.bPaused)) CameraElapsed+=FMath::Max(0.f,Delta);
    if (auto* Camera=GetWorld()->GetSubsystem<UOGNativeCameraDirector>();Camera && CameraHandle.IsValid())
    {
        const double Time=HasTransport&&Transport.bHasNativeSourceTime?Transport.NativeSourceSeconds:CameraElapsed;
        if (Time>Cue.CameraSeconds) { Camera->Release(CameraHandle,this); CameraHandle.Invalidate(); }
        else Camera->UpdateSourceTime(CameraHandle,this,Time);
    }
    const bool HasUnselectedChoices=Active.Lines.IsValidIndex(LineIndex) &&
        !Active.Lines[LineIndex].Choices.IsEmpty() && Active.Lines[LineIndex].SelectedChoiceId.IsEmpty();
    if (HasDocument() && !HasUnselectedChoices && Cue.bAutoAdvanceAfterVoice && bSawPlayingVoice && !HasTransport) NextLine();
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
