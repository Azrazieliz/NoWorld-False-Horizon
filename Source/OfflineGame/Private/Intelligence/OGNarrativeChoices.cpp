#include "Intelligence/OGNarrativeAuthorshipService.h"
#include "OGNarrativeCausality.h"
#include "OGNarrativePlayerControl.h"
#include "Intelligence/OGIntelligenceDefinition.h"
#include "World/OGStrategicRuleExecution.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Narrative/OGNarrativeFingerprint.h"
#include "Narrative/OGNarrativeSources.h"
#include "Narrative/OGNarrativeChronicle.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
using FValues=TArray<TSharedPtr<FJsonValue>>;
FString Encode(const FObject& Value)
{ FString Text; FJsonSerializer::Serialize(Value.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Parse(const FString& Text,FObject& Value,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Value) || !Value)
    { if (Error.IsEmpty()) Error=TEXT("The authored choice lost its exact source record."); return false; }
    return true;
}
FOGEntityId Id(const FObject& Value,const TCHAR* Key)
{ FString Text; FGuid Guid; return Value && Value->TryGetStringField(Key,Text) && FGuid::Parse(Text,Guid)?FOGEntityId(Guid):FOGEntityId(); }
FOGEntityId Stable(const FString& Key)
{ FGuid Guid; FGuid::ParseExact(OGNarrative::Digest(Key),EGuidFormats::Digits,Guid); return FOGEntityId(Guid); }
FOGEntityId SelectionId(const FOGEntityId& Document,const FOGEntityId& Viewer,const FString& Line)
{
    FString Key; OGNarrative::Part(Key,TEXT("noworld:authored-choice")); OGNarrative::Part(Key,Document.ToString());
    OGNarrative::Part(Key,Viewer.ToString()); OGNarrative::Part(Key,Line); return Stable(Key);
}
bool Kind(const FString& Name,EOGNarrativeCommand& Out)
{
    if (Name==TEXT("start_dialogue")) Out=EOGNarrativeCommand::StartDialogue;
    else if (Name==TEXT("choose_dialogue")) Out=EOGNarrativeCommand::ChooseDialogue;
    else if (Name==TEXT("accept_quest")) Out=EOGNarrativeCommand::AcceptQuest;
    else if (Name==TEXT("complete_quest")) Out=EOGNarrativeCommand::CompleteQuest;
    else if (Name==TEXT("resolve_quest_outcome")) Out=EOGNarrativeCommand::ResolveQuestOutcome;
    else if (Name==TEXT("abandon_quest")) Out=EOGNarrativeCommand::AbandonQuest;
    else return false;
    return true;
}
bool IsDialogue(EOGNarrativeCommand Kind)
{ return Kind==EOGNarrativeCommand::StartDialogue || Kind==EOGNarrativeCommand::ChooseDialogue; }
FString Fingerprint(const FOGNarrativeCatalog& Catalog,const FOGNarrativeCommand& Command)
{
    if (IsDialogue(Command.Kind))
    {
        const auto* Source=Catalog.Dialogues.FindByPredicate([&](const auto& Value){return Value.DialogueId==Command.ContentId;});
        return Source?OGNarrative::DefinitionHash(*Source):FString();
    }
    const auto* Source=Catalog.Quests.FindByPredicate([&](const auto& Value){return Value.QuestId==Command.ContentId;});
    return Source?OGNarrative::DefinitionHash(*Source):FString();
}
bool ReadCommand(const FObject& Value,FOGNarrativeCommand& Out,FString& Error)
{
    Out={}; FString Name,Content,Choice;
    if (!Value || !Value->TryGetStringField(TEXT("command_kind"),Name) || !Kind(Name,Out.Kind) ||
        !Value->TryGetStringField(TEXT("content_id"),Content) || !FOGContentId(Content).IsValid() ||
        !Value->TryGetStringField(TEXT("native_choice_id"),Choice))
    { Error=TEXT("An original choice must select an actual retained narrative command."); return false; }
    Out.ContentId=FOGContentId(Content); Out.ChoiceId=FOGContentId(Choice);
    Out.Context.RulerId=Id(Value,TEXT("ruler_id")); Out.Context.InteractorEntityId=Id(Value,TEXT("interactor_id"));
    Out.Context.SubjectId=Id(Value,TEXT("subject_id")); Out.Context.LocationId=Id(Value,TEXT("location_id"));
    if (!Out.Context.RulerId.IsValid() || !Out.Context.InteractorEntityId.IsValid() ||
        ((Out.Kind==EOGNarrativeCommand::ChooseDialogue || Out.Kind==EOGNarrativeCommand::ResolveQuestOutcome)?!Out.ChoiceId.IsValid():!Out.ChoiceId.IsEmpty())) return false;
    return true;
}
bool SameContext(const FOGNarrativeContext& A,const FOGNarrativeContext& B)
{
    return A.RulerId==B.RulerId && A.InteractorEntityId==B.InteractorEntityId && A.SubjectId==B.SubjectId && A.LocationId==B.LocationId;
}
bool Document(IOGWorldStore& Store,const FOGEntityId& Id,const FOGEntityId& Viewer,int64 Tick,FObject& Out,FOGWorldEvent& Receipt,FString& Error)
{
    bool Found=false; FName Kind; FString Raw; int64 Revision=0,Created=0;
    if (!Store.TryReadEntity(Id,Found,Kind,Raw,Revision,Error)) return false;
    if (!Found || Kind!=TEXT("narrative_document") || !Parse(Raw,Out,Error) ||
        !OGNarrativeCausality::Created(Out,Created,Error) || Created>Tick || ::Id(Out,TEXT("viewer_id"))!=Viewer)
    { if (Error.IsEmpty()) Error=TEXT("This original choice is not disclosed to the current player."); return false; }
    if (!Store.TryReadWorldEvent(::Id(Out,TEXT("receipt_id")),Found,Receipt,Error)) return false;
    if (!Found || Receipt.EventType!=TEXT("narrative.authored") || Receipt.PrimaryEntity!=Viewer ||
        Receipt.EventId!=::Id(Out,TEXT("receipt_id")) || Receipt.WorldTick!=Created ||
        !Receipt.RelatedEntities.Contains(Id) || Receipt.PayloadJson!=Raw)
    { Error=TEXT("An original choice requires its exact actual authorship receipt."); return false; }
    return true;
}
bool Choice(const FObject& Document,const FString& LineId,const FString& ChoiceId,FObject& Out,FString& Error)
{
    const FValues* Lines=nullptr;
    if (!Document->TryGetArrayField(TEXT("lines"),Lines)) return false;
    for (const auto& Value:*Lines)
    {
        const auto Line=Value->AsObject(); if (Line->GetStringField(TEXT("key"))!=LineId) continue;
        const FValues* Choices=nullptr; if (!Line->TryGetArrayField(TEXT("choices"),Choices)) break;
        for (const auto& Item:*Choices) if (Item->AsObject()->GetStringField(TEXT("key"))==ChoiceId)
        { Out=Item->AsObject(); return true; }
    }
    Error=TEXT("The selected original choice is absent from this retained line."); return false;
}
bool SourceIdentity(const TMap<FOGContentId,OGNarrative::FInstalledNarrativeSource>& Sources,
    const FOGNarrativeCommand& Command,const FString& Definition,FString& Owner,FString& Fragment,FString& Error)
{
    Owner.Reset(); Fragment=Definition;
    if (const auto* Source=Sources.Find(Command.ContentId))
    {
        if (Source->Definition!=Definition)
        { Error=TEXT("This command no longer belongs to the reviewed catalog source."); return false; }
        Owner=Source->Owner; Fragment=Source->Fragment;
    }
    return true;
}
#include "OGNarrativeAvailableCommands.inl"

bool CurrentSource(const FObject& Option,FOGOptionalPackageHost* Host,FOGNarrativeCatalog& Catalog,
    FOGNarrativeCommand& Command,TUniquePtr<FOGDefinitionConsumerLease>& Consumer,FString& Error)
{
    TMap<FOGContentId,OGNarrative::FInstalledNarrativeSource> Sources;
    if (!ReadCommand(Option,Command,Error) || !OGNarrative::LoadNarrativeSources(Catalog,Sources,Error)) return false;
    const FString Definition=Fingerprint(Catalog,Command); FString Owner,Fragment;
    if (Definition.IsEmpty() || Definition!=Option->GetStringField(TEXT("definition_fingerprint")) ||
        !SourceIdentity(Sources,Command,Definition,Owner,Fragment,Error) || Owner!=Option->GetStringField(TEXT("catalog_owner")) ||
        Fragment!=Option->GetStringField(TEXT("catalog_fragment_fingerprint")))
    { if (Error.IsEmpty()) Error=TEXT("The original choice is waiting for its exact installed command source."); return false; }
    if (!Owner.IsEmpty())
    {
        Consumer=FOGDefinitionConsumerLease::ForCatalogSource(Host,FOGContentId(Owner),Error);
        if (!Consumer || !Consumer->ValidateResidency(Error)) return false;
    }
    return true;
}
bool LoadChoice(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& DocumentId,const FOGEntityId& Viewer,
    const FString& LineId,const FString& ChoiceId,int64 Tick,FObject& State,FObject& Selected,
    FOGWorldEvent& Receipt,FOGNarrativeCatalog& Catalog,FOGNarrativeCommand& Command,
    TUniquePtr<FOGDefinitionConsumerLease>& Consumer,FString& Error)
{
    if (!Document(Store,DocumentId,Viewer,Tick,State,Receipt,Error) || !Choice(State,LineId,ChoiceId,Selected,Error)) return false;
    bool External=false; State->TryGetBoolField(TEXT("player_only"),External);
    const FObject* Option=nullptr;
    if (External || !Selected->TryGetObjectField(TEXT("command"),Option) || !CurrentSource(*Option,Host,Catalog,Command,Consumer,Error) ||
        Command.Context.RulerId!=Viewer || Command.Context.LocationId!=Id(State,TEXT("location_id")))
    { if (Error.IsEmpty()) Error=TEXT("The original choice does not bind this actual diegetic audience and location."); return false; }
    return true;
}
FString ReviewToken(const FOGEntityId& Document,const FOGWorldEvent& Receipt,const FString& Line,
    const FString& Choice,const FOGNarrativeCommand& Command,const FOGNarrativePreview& Quote)
{
    FString Parts; for (const auto& Value:{Document.ToString(),Receipt.EventId.ToString(),Line,Choice,OGNarrative::CommandHash(Command),Quote.ConfirmationToken})
        OGNarrative::Part(Parts,Value);
    return OGNarrative::Digest(Parts);
}
}

bool FOGNarrativeAuthorshipService::ProjectCommandOptions(const UOGIntelligenceDefinition& D,const FOGEntityId& Perspective,
    const FOGStrategicRuleContext& C,const FObject& Opening,FObject& Out,FString& Error) const
{
    Out=MakeShared<FJsonObject>(); FValues Options;
    Out->SetArrayField(TEXT("options"),Options); Out->SetBoolField(TEXT("complete"),true);
    TSet<FName> Allowed; for (const auto& Rule:D.AuthorshipRules) for (FName Name:Rule.PlayerChoiceCommands) Allowed.Add(Name);
    if (Allowed.IsEmpty()) return true;
    bool Found=false; FName EntityKind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Perspective,Found,EntityKind,State,Revision,Error)) return false;
    if (!Found || EntityKind!=TEXT("ruler") || C.WorldTick<0) return true;
    const FObject* Captured=nullptr;
    if (!C.Facts || !C.Facts->TryGetObjectField(TEXT("perspective"),Captured)) return false;
    bool Local=false; FOGEntityId Selection;
    if (!OGNarrativePlayerControl::Selected(Store,Perspective,C.WorldTick,Local,Selection,Error)) return false;
    if (Local && !Selection.IsValid()) { Out->SetBoolField(TEXT("complete"),false); return true; }
    TArray<FOGEntityId> Interactors={Local?Selection:Perspective},Subjects;
    if (Opening && Local && D.Perspective==EOGIntelligencePerspective::WorldAuthor &&
        D.Responsibility==TEXT("opening_author") && Id(Opening,TEXT("viewer_id"))==Perspective)
    {
        const FValues* Stage=nullptr;
        if (!Opening->TryGetArrayField(TEXT("stage_subjects"),Stage) || !Stage) return false;
        for (const auto& Value:*Stage)
        {
            if (!Value || Value->Type!=EJson::Object) return false;
            const auto Candidate=Id(Value->AsObject(),TEXT("id"));
            if (Candidate.IsValid()) Subjects.AddUnique(Candidate);
        }
    }
    for (const auto& Value:(*Captured)->GetArrayField(TEXT("participants")))
    {
        const auto Person=Value->AsObject(); const auto Candidate=Id(Person,TEXT("id"));
        if (!Candidate.IsValid()) continue;
        Subjects.AddUnique(Candidate);
        if (!Local && Person->GetStringField(TEXT("kind"))==TEXT("character_manifestation"))
        {
            FOGCharacterManifestationRecord Copy;
            if (!Store.TryReadCharacterManifestation(Candidate,Found,Copy,Error)) return false;
            if (Found && Copy.OwningRulerId==Perspective && Copy.IsLiveLifecycle() && Copy.AcquisitionWorldTick<=C.WorldTick) Interactors.AddUnique(Candidate);
        }
    }
    FOGNarrativeCatalog Catalog;
    TMap<FOGContentId,OGNarrative::FInstalledNarrativeSource> Sources;
    if (!OGNarrative::LoadNarrativeSources(Catalog,Sources,Error)) return false;
    FOGNarrativeService Service(Store);
    using FMenu=FAvailableCommands;
    FMenu Menu;
    const auto Seed=GetTypeHash(Id(C.Facts,TEXT("source_event_id")));
    const int32 Limit=D.MaximumAuthorshipRecords;
    auto Add=[&](FMenu::EGroup Group,const FOGNarrativeContext& Context,const TCHAR* Name,
        const FOGNarrativeQuestDefinition* Quest,const FOGNarrativeDialogueDefinition* Dialogue,
        const FOGContentId& NativeChoice,const FString& Meaning)
    {
        if (!Allowed.Contains(FName(Name)) || !Menu.HasRoom(Group,Limit)) return true;
        const auto& Content=Quest?Quest->QuestId:Dialogue->DialogueId;
        FOGNarrativeCommand Command; Command.Context=Context; Command.ContentId=Content; Command.ChoiceId=NativeChoice;
        if (!Kind(Name,Command.Kind)) return false;
        FOGNarrativePreview Quote; FString Unavailable;
        // A nomination is not evidence that a command exists for this
        // player. Only the exact live preview can put it in this menu.
        if (!Service.PreviewLoaded(Quest,Dialogue,Command,C.WorldTick,Quote,Unavailable) || !Quote.bCanApply) return true;
        const FString Definition=Quest?OGNarrative::DefinitionHash(*Quest):OGNarrative::DefinitionHash(*Dialogue);
        const FString Key=OGNarrative::Digest(OGNarrative::CommandHash(Command)+TEXT(":")+Definition);
        FString Owner,Fragment; if (!SourceIdentity(Sources,Command,Definition,Owner,Fragment,Error)) return false;
        TUniquePtr<FOGDefinitionConsumerLease> Consumer;
        if (!Owner.IsEmpty())
        {
            Consumer=FOGDefinitionConsumerLease::ForCatalogSource(Host,FOGContentId(Owner),Error);
            if (!Consumer || !Consumer->ValidateResidency(Error)) return false;
        }
        auto Option=MakeShared<FJsonObject>(); Option->SetStringField(TEXT("command_id"),Key); Option->SetStringField(TEXT("command_kind"),Name);
        Option->SetStringField(TEXT("ruler_id"),Context.RulerId.ToString()); Option->SetStringField(TEXT("interactor_id"),Context.InteractorEntityId.ToString());
        Option->SetStringField(TEXT("subject_id"),Context.SubjectId.ToString()); Option->SetStringField(TEXT("location_id"),Context.LocationId.ToString());
        Option->SetStringField(TEXT("content_id"),Content.ToString()); Option->SetStringField(TEXT("native_choice_id"),NativeChoice.ToString());
        Option->SetStringField(TEXT("definition_fingerprint"),Definition); Option->SetStringField(TEXT("catalog_owner"),Owner);
        Option->SetStringField(TEXT("catalog_fragment_fingerprint"),Fragment); Option->SetStringField(TEXT("display_name"),Quote.DisplayName);
        if (!Meaning.IsEmpty()) Option->SetStringField(TEXT("command_meaning"),Meaning);
        Option->SetBoolField(TEXT("available_at_observation"),true); Option->SetBoolField(TEXT("effects_applied"),false);
        FValues Resources;
        for (const auto& Cost:Quote.Resources)
        {
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("resource_id"),Cost.ResourceId.ToString()); Row->SetStringField(TEXT("name"),Cost.DisplayName);
            Row->SetStringField(TEXT("cost_exact"),LexToString(Cost.Cost)); Row->SetStringField(TEXT("reward_exact"),LexToString(Cost.Reward));
            Resources.Add(MakeShared<FJsonValueObject>(Row));
        }
        Option->SetArrayField(TEXT("resources"),Resources);
        Menu.Admit(Group,Option,Limit,D.MaximumAuthorshipBytes);
        return true;
    };
    const bool DialogueAllowed=Allowed.Contains(TEXT("start_dialogue")) || Allowed.Contains(TEXT("choose_dialogue"));
    const bool OffersAllowed=Allowed.Contains(TEXT("accept_quest"));
    const bool ProgressAllowed=Allowed.Contains(TEXT("complete_quest")) || Allowed.Contains(TEXT("abandon_quest")) ||
        Allowed.Contains(TEXT("resolve_quest_outcome"));
    TSet<FName> SubjectKinds;
    if (DialogueAllowed) for (const auto& Dialogue:Catalog.Dialogues) SubjectKinds.Add(Dialogue.Subject.EntityKind);
    if (OffersAllowed || ProgressAllowed)
        for (const auto& Quest:Catalog.Quests) if (!Quest.Subject.EntityKind.IsNone()) SubjectKinds.Add(Quest.Subject.EntityKind);
    // Stable per source receipt without spending gameplay RNG. Exact
    // priorities remain the author's decision, not a catalog-order rule.
    auto Index=[&](int32 Ordinal,int32 Size)
    { return (static_cast<int32>(Seed%static_cast<uint32>(Size))+Ordinal)%Size; };
    for (const auto& Interactor:Interactors)
    {
        FOGWorldPresenceRecord Presence;
        if (!Store.TryReadWorldPresence(Interactor,Found,Presence,Error)) return false;
        if (!Found || !OGNarrativePlayerControl::PresentAt(Presence,Interactor,C.WorldTick)) continue;
        FOGNarrativeContext Base;
        Base.RulerId=Perspective; Base.InteractorEntityId=Interactor; Base.LocationId=Presence.LocationId;
        FLocalContacts Contacts;
        for (const auto& Subject:Subjects)
            if (!Contacts.Consider(Store,Subject,Base,SubjectKinds,C.WorldTick,Error)) return false;
        auto VisitQuests=[&]()
        {
            for (int32 I=0;I<Catalog.Quests.Num();++I)
            {
                const bool CanOffer=OffersAllowed && Menu.HasRoom(FMenu::Offer,Limit);
                const bool CanContinue=ProgressAllowed && Menu.HasRoom(FMenu::Continuing,Limit);
                if (!CanOffer && !CanContinue) break;
                const auto& Quest=Catalog.Quests[Index(I,Catalog.Quests.Num())];
                const bool HasSubject=!Quest.Subject.ActorId.IsEmpty() || !Quest.Subject.IdentityId.IsEmpty();
                const auto* Targets=HasSubject?Contacts.Find(Quest.Subject):nullptr;
                if (!CanContinue && HasSubject && !Targets) continue;
                FOGNarrativeQuestState Existing;
                if (!Service.ReadQuest(Perspective,Quest.QuestId,Existing,Error)) return false;
                if (!Existing.bExists)
                {
                    if (!CanOffer) continue;
                    if (!HasSubject)
                    {
                        if (!Add(FMenu::Offer,Base,TEXT("accept_quest"),&Quest,nullptr,{},Quest.Description)) return false;
                    }
                    else if (Targets) for (const auto& Target:*Targets)
                    {
                        if (!Menu.HasRoom(FMenu::Offer,Limit)) break;
                        auto Context=Base; Context.SubjectId=Target;
                        if (!Add(FMenu::Offer,Context,TEXT("accept_quest"),&Quest,nullptr,{},Quest.Description)) return false;
                    }
                    continue;
                }
                if (!CanContinue || Existing.bAbandoned || Existing.bCompleted || Existing.bResolvedByWorld ||
                    Existing.bFailed || Existing.UpdatedWorldTick>C.WorldTick || HasSubject!=Existing.SubjectId.IsValid()) continue;
                auto Context=Base; Context.SubjectId=Existing.SubjectId;
                if (Quest.bAllowStandardCompletion && (!HasSubject || Quest.bAllowRemoteCompletion ||
                    (Targets && Targets->Contains(Existing.SubjectId))) &&
                    !Add(FMenu::Continuing,Context,TEXT("complete_quest"),&Quest,nullptr,{},Quest.Description)) return false;
                for (const auto& Outcome:Quest.Outcomes)
                    if (!Outcome.bAutomatic && Outcome.OutcomeId!=Quest.DeadlineOutcomeId &&
                        (!Outcome.ChoiceText.IsEmpty() || D.Perspective==EOGIntelligencePerspective::WorldAuthor) &&
                        !Add(FMenu::Continuing,Context,TEXT("resolve_quest_outcome"),&Quest,nullptr,Outcome.OutcomeId,
                            Outcome.ChoiceText.IsEmpty()?Outcome.Summary:Outcome.ChoiceText)) return false;
                if (Quest.bAllowAbandon &&
                    !Add(FMenu::Continuing,Context,TEXT("abandon_quest"),&Quest,nullptr,{},Quest.Description)) return false;
            }
            return true;
        };
        auto VisitDialogues=[&]()
        {
            if (!DialogueAllowed) return true;
            for (int32 I=0;I<Catalog.Dialogues.Num();++I)
            {
                if (!Menu.HasRoom(FMenu::Conversation,Limit)) break;
                const auto& Dialogue=Catalog.Dialogues[Index(I,Catalog.Dialogues.Num())];
                const auto* Targets=Contacts.Find(Dialogue.Subject);
                if (!Targets) continue;
                for (const auto& Subject:*Targets)
                {
                    if (!Menu.HasRoom(FMenu::Conversation,Limit)) break;
                    auto Context=Base; Context.SubjectId=Subject;
                    FOGNarrativeDialogueState Current; const FOGNarrativeNodeDefinition* Node=nullptr;
                    TArray<FString> Missing;
                    if (!Service.InspectLoadedDialogue(Dialogue,Context,C.WorldTick,Current,Node,Missing,Error)) return false;
                    if (!Missing.IsEmpty() || !Node || Current.bCompleted || Current.bInterrupted) continue;
                    if (!Current.bExists)
                    {
                        if (!Add(FMenu::Conversation,Context,TEXT("start_dialogue"),nullptr,&Dialogue,{},Dialogue.DisplayName)) return false;
                    }
                    else if (!Node->bSubjectDecides)
                        for (const auto& Choice:Node->Choices)
                            if (!Add(FMenu::Conversation,Context,TEXT("choose_dialogue"),nullptr,&Dialogue,
                                Choice.ChoiceId,Choice.Text)) return false;
                }
            }
            return true;
        };
        if ((Seed&1u)!=0)
        { if (!VisitQuests() || !VisitDialogues()) return false; }
        else if (!VisitDialogues() || !VisitQuests()) return false;
    }
    Menu.Publish(Options,Seed);
    Out->SetArrayField(TEXT("options"),Options); Out->SetBoolField(TEXT("complete"),Menu.Complete); return true;
}

bool FOGNarrativeAuthorshipService::AdmitLineChoices(const FOGIntelligenceAuthorshipRule& Rule,bool PlayerOnly,
    const FOGEntityId& Perspective,const FOGEntityId& Viewer,const FOGEntityId& Location,
    const FObject& Memory,const FObject& Input,FObject& Output,FString& Error) const
{
    const FValues* Choices=nullptr; if (!Input->TryGetArrayField(TEXT("choices"),Choices)) return !Input->HasField(TEXT("choices"));
    if (Choices->IsEmpty()) { Output->SetArrayField(TEXT("choices"),{}); return true; }
    const FObject* Commands=nullptr; const FValues* Options=nullptr;
    if (PlayerOnly || Viewer!=Perspective || Rule.PlayerChoiceCommands.IsEmpty() || !Memory ||
        !Memory->TryGetObjectField(TEXT("command_options"),Commands) || !(*Commands)->TryGetArrayField(TEXT("options"),Options))
    { Error=TEXT("Original player choices require source authority and actual current command options for their diegetic audience."); return false; }
    FValues Accepted; TSet<FString> Keys;
    for (const auto& Value:*Choices)
    {
        if (!Value || Value->Type!=EJson::Object) return false;
        const auto Item=Value->AsObject(); FString Key,Text,CommandId;
        if (Item->Values.Num()!=3 || !Item->TryGetStringField(TEXT("key"),Key) || Key.IsEmpty() || Keys.Contains(Key) ||
            !Item->TryGetStringField(TEXT("text"),Text) || Text.TrimStartAndEnd().IsEmpty() || !Item->TryGetStringField(TEXT("command_id"),CommandId)) return false;
        const auto* Source=Options->FindByPredicate([&](const auto& Option){return Option->AsObject()->GetStringField(TEXT("command_id"))==CommandId;});
        if (!Source || !Rule.PlayerChoiceCommands.Contains(FName(*(*Source)->AsObject()->GetStringField(TEXT("command_kind")))) ||
            Id((*Source)->AsObject(),TEXT("ruler_id"))!=Viewer || Id((*Source)->AsObject(),TEXT("location_id"))!=Location)
        { Error=TEXT("An original choice cannot manufacture a command, participant, cost or effect."); return false; }
        auto Choice=MakeShared<FJsonObject>(); Choice->SetStringField(TEXT("key"),Key); Choice->SetStringField(TEXT("text"),Text);
        Choice->SetStringField(TEXT("command_id"),CommandId); Choice->SetObjectField(TEXT("command"),(*Source)->AsObject());
        Accepted.Add(MakeShared<FJsonValueObject>(Choice)); Keys.Add(Key);
    }
    Output->SetArrayField(TEXT("choices"),Accepted); return true;
}

bool FOGNarrativeAuthorshipService::ReadChoiceContext(const FOGEntityId& DocumentId,const FOGEntityId& Viewer,
    const FString& LineId,const FString& ChoiceId,int64 Tick,FOGNarrativeContext& Out,bool& RequiresPhysicalSubject,FString& Error) const
{
    Out={}; RequiresPhysicalSubject=false; FObject State,Selected; FOGWorldEvent Receipt; FOGNarrativeCatalog Catalog;
    FOGNarrativeCommand Command; TUniquePtr<FOGDefinitionConsumerLease> Consumer;
    if (!LoadChoice(Store,Host,DocumentId,Viewer,LineId,ChoiceId,Tick,State,Selected,Receipt,Catalog,Command,Consumer,Error)) return false;
    Out=Command.Context;
    if (IsDialogue(Command.Kind)) RequiresPhysicalSubject=true;
    else
    {
        const auto* Quest=Catalog.Quests.FindByPredicate([&](const auto& Item){return Item.QuestId==Command.ContentId;});
        if (!Quest) return false;
        const bool Subject=!Quest->Subject.ActorId.IsEmpty() || !Quest->Subject.IdentityId.IsEmpty();
        RequiresPhysicalSubject=Subject && (Command.Kind==EOGNarrativeCommand::AcceptQuest ||
            (Command.Kind==EOGNarrativeCommand::CompleteQuest && !Quest->bAllowRemoteCompletion));
    }
    return true;
}

bool FOGNarrativeAuthorshipService::ReadChoiceSelection(const FOGEntityId& DocumentId,const FOGEntityId& Viewer,
    const FString& LineId,int64 Tick,FString& SelectedChoiceId,FOGEntityId& ReceiptId,FString& Error) const
{
    SelectedChoiceId.Reset(); ReceiptId={}; bool Found=false; FName Kind; FString Raw; int64 Revision=0;
    const auto Selection=SelectionId(DocumentId,Viewer,LineId);
    if (!Store.TryReadEntity(Selection,Found,Kind,Raw,Revision,Error)) return false;
    if (!Found) return true;
    FObject State,DocumentState,Selected; FOGWorldEvent Receipt,Authorship,CommandReceipt;
    if (Kind!=TEXT("narrative_choice_selection") || !Parse(Raw,State,Error) ||
        !Document(Store,DocumentId,Viewer,Tick,DocumentState,Authorship,Error) ||
        Id(State,TEXT("document_id"))!=DocumentId || Id(State,TEXT("viewer_id"))!=Viewer || State->GetStringField(TEXT("line_id"))!=LineId ||
        !State->TryGetStringField(TEXT("choice_id"),SelectedChoiceId) || !Choice(DocumentState,LineId,SelectedChoiceId,Selected,Error) ||
        Id(State,TEXT("authorship_receipt_id"))!=Authorship.EventId) return false;
    if (!Store.TryReadWorldEvent(Selection,Found,Receipt,Error)) return false;
    if (!Found || Receipt.EventType!=TEXT("narrative.authored_choice_selected") || Receipt.PrimaryEntity!=Viewer ||
        Receipt.EventId!=Selection || Receipt.WorldTick<0 || Receipt.WorldTick>Tick || Receipt.PayloadJson!=Raw || !Receipt.RelatedEntities.Contains(DocumentId) ||
        !Receipt.RelatedEntities.Contains(Authorship.EventId) || !Receipt.RelatedEntities.Contains(Id(State,TEXT("command_request_id"))) ||
        State->GetStringField(TEXT("command_id"))!=Selected->GetStringField(TEXT("command_id"))) return false;
    if (!Store.TryReadWorldEvent(Id(State,TEXT("command_request_id")),Found,CommandReceipt,Error)) return false;
    FObject CommandPayload; FOGNarrativeCommand Command;
    FString Origin;
    if (!Found || CommandReceipt.EventType!=OGNarrative::NarrativeReceiptType || CommandReceipt.PrimaryEntity!=Viewer ||
        CommandReceipt.EventId!=Id(State,TEXT("command_request_id")) || CommandReceipt.WorldTick!=Receipt.WorldTick ||
        !OGNarrativeCausality::Precedes(Store,Authorship,CommandReceipt,Error) ||
        !OGNarrativeCausality::Precedes(Store,CommandReceipt,Receipt,Error) ||
        !Parse(CommandReceipt.PayloadJson,CommandPayload,Error) ||
        (CommandPayload->HasField(TEXT("command_origin")) && (!CommandPayload->TryGetStringField(TEXT("command_origin"),Origin) ||
            Origin!=TEXT("authored_choice"))) ||
        !ReadCommand(Selected->GetObjectField(TEXT("command")),Command,Error) ||
        CommandPayload->GetStringField(TEXT("command_hash"))!=OGNarrative::CommandHash(Command) ||
        CommandPayload->GetStringField(TEXT("confirmation_token"))!=State->GetStringField(TEXT("native_confirmation_token")) ||
        CommandPayload->GetStringField(TEXT("definition_hash"))!=Selected->GetObjectField(TEXT("command"))->GetStringField(TEXT("definition_fingerprint"))) return false;
    FOGNarrativePreview Quote; Quote.ConfirmationToken=State->GetStringField(TEXT("native_confirmation_token"));
    if (State->GetStringField(TEXT("choice_token"))!=ReviewToken(DocumentId,Authorship,LineId,SelectedChoiceId,Command,Quote)) return false;
    ReceiptId=Selection; return true;
}

bool FOGNarrativeAuthorshipService::ReviewChoice(const FOGEntityId& DocumentId,const FOGNarrativeContext& Actual,
    const FString& LineId,const FString& ChoiceId,int64 Tick,FOGAuthoredNarrativeChoiceReview& Out,FString& Error) const
{
    Out={}; FObject State,Selected; FOGWorldEvent Receipt; FOGNarrativeCatalog Catalog; TUniquePtr<FOGDefinitionConsumerLease> Consumer;
    if (!LoadChoice(Store,Host,DocumentId,Actual.RulerId,LineId,ChoiceId,Tick,State,Selected,Receipt,Catalog,Out.Command,Consumer,Error)) return false;
    if (!SameContext(Actual,Out.Command.Context))
    { Error=TEXT("The actual controlled body, subject or location changed; this original choice cannot substitute participants."); return false; }
    if (!ReadChoiceSelection(DocumentId,Actual.RulerId,LineId,Tick,Out.SelectedChoiceId,Out.SelectionReceipt,Error)) return false;
    if (!Out.SelectedChoiceId.IsEmpty())
    { Out.bAlreadySelected=true; Out.Preview.MissingRequirements.Add(TEXT("A choice was already made on this line.")); return true; }
    if (Out.Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome)
    {
        const auto* Quest=Catalog.Quests.FindByPredicate([&](const auto& Q){return Q.QuestId==Out.Command.ContentId;});
        const auto* Ending=Quest?Quest->Outcomes.FindByPredicate([&](const auto& O){return O.OutcomeId==Out.Command.ChoiceId;}):nullptr;
        if (!Ending || Ending->bAutomatic || Ending->OutcomeId==Quest->DeadlineOutcomeId)
        { Error=TEXT("This resolution belongs to the World, not a player choice."); return false; }
    }
    if (!FOGNarrativeService(Store).Preview(Catalog,Out.Command,Tick,Out.Preview,Error)) return false;
    if (Out.Preview.bCanApply) Out.ChoiceToken=ReviewToken(DocumentId,Receipt,LineId,ChoiceId,Out.Command,Out.Preview);
    return !Consumer || Consumer->ValidateResidency(Error);
}

bool FOGNarrativeAuthorshipService::ApplyChoice(const FOGEntityId& DocumentId,const FOGNarrativeContext& Actual,
    const FString& LineId,const FString& ChoiceId,const FString& ChoiceToken,const FOGEntityId& RequestId,int64 Tick,
    const FOGWorldStrategicEffectExecutor& Effects,FOGCanonicalClockRuntime* Clock,bool& AlreadyApplied,FString& Error)
{
    AlreadyApplied=false;
    if (!Store.IsWriteTransactionActive() || !Clock || !Clock->IsResolvingGameplayAction() || Clock->GetGameplayObservationTick()!=Tick ||
        ChoiceToken.IsEmpty() || !RequestId.IsValid())
    { Error=TEXT("An original choice requires explicit reviewed player selection inside the canonical gameplay boundary."); return false; }
    FOGAuthoredNarrativeChoiceReview Review;
    if (!ReviewChoice(DocumentId,Actual,LineId,ChoiceId,Tick,Review,Error)) return false;
    if (Review.bAlreadySelected)
    {
        if (Review.SelectedChoiceId!=ChoiceId) { Error=TEXT("This line already has another actual player choice."); return false; }
        AlreadyApplied=true; return true;
    }
    if (!Review.Preview.bCanApply || Review.ChoiceToken!=ChoiceToken)
    { Error=TEXT("The current command costs, source or circumstances changed; review this original choice again."); return false; }
    FObject State,Selected; FOGWorldEvent Authorship; FOGNarrativeCatalog Catalog; FOGNarrativeCommand Command;
    TUniquePtr<FOGDefinitionConsumerLease> Consumer;
    if (!LoadChoice(Store,Host,DocumentId,Actual.RulerId,LineId,ChoiceId,Tick,State,Selected,Authorship,Catalog,Command,Consumer,Error)) return false;
    bool Existing=false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(RequestId,Existing,Previous,Error)) return false;
    if (Existing)
    { Error=TEXT("The selected request identity already belongs to another canonical action."); return false; }
    if (!FOGNarrativeService(Store).ApplyResolved(FOGNarrativeService::EOrigin::AuthoredChoice,
        Catalog,Command,Review.Preview.ConfirmationToken,RequestId,Tick,AlreadyApplied,Error,Effects,Clock)) return false;
    if (Consumer && !Consumer->ValidateResidency(Error)) return false;
    const auto Id=SelectionId(DocumentId,Actual.RulerId,LineId); auto Body=MakeShared<FJsonObject>();
    Body->SetStringField(TEXT("schema"),TEXT("noworld.authored-choice-selection.v1")); Body->SetStringField(TEXT("document_id"),DocumentId.ToString());
    Body->SetStringField(TEXT("viewer_id"),Actual.RulerId.ToString()); Body->SetStringField(TEXT("line_id"),LineId); Body->SetStringField(TEXT("choice_id"),ChoiceId);
    Body->SetStringField(TEXT("command_id"),Selected->GetStringField(TEXT("command_id"))); Body->SetStringField(TEXT("command_request_id"),RequestId.ToString());
    Body->SetStringField(TEXT("authorship_receipt_id"),Authorship.EventId.ToString()); Body->SetStringField(TEXT("choice_token"),ChoiceToken);
    Body->SetStringField(TEXT("native_confirmation_token"),Review.Preview.ConfirmationToken);
    FOGWorldEvent Receipt; Receipt.EventId=Id; Receipt.EventType=TEXT("narrative.authored_choice_selected"); Receipt.WorldTick=Tick;
    Receipt.PrimaryEntity=Actual.RulerId; Receipt.RelatedEntities={DocumentId,Authorship.EventId,RequestId}; Receipt.PayloadJson=Encode(Body);
    Receipt.bChronicleEligible=false;
    return Store.UpsertEntity(Id,TEXT("narrative_choice_selection"),Tick,Receipt.PayloadJson,Error) && Store.AppendWorldEvent(Receipt,Error);
}
namespace
{
void AppendCommittedOutcomes(const FObject& Result,const FObject& Out)
{
    auto Outcomes=MakeShared<FJsonObject>();
    for (const TCHAR* Key:{TEXT("execution_context"),TEXT("resources"),TEXT("branch_changes"),
        TEXT("dialogue_result_node_id"),TEXT("dialogue_result_terminal"),TEXT("dialogue_interrupted"),
        TEXT("quest_outcome_id"),TEXT("quest_outcome_state"),TEXT("completed_quest_subject_id"),
        TEXT("outcome_summary"),TEXT("settled_quest_status"),TEXT("settled_objective_credits"),
        TEXT("witnessed_facts"),TEXT("language_teaching"),TEXT("individual_origins"),
        TEXT("territorial_outcomes"),TEXT("facility_outcomes"),TEXT("geography_outcomes")})
        if (Result->HasField(Key)) Outcomes->SetField(Key,Result->TryGetField(Key));
    Out->SetObjectField(TEXT("committed_outcomes"),Outcomes);
}

bool ReviewedDecision(IOGWorldStore& Store,const FOGWorldEvent& Receipt,FObject& Out,FString& Error)
{
    FObject Result; FString Origin;
    if (!Parse(Receipt.PayloadJson,Result,Error)) return false;
    if (!Result->TryGetStringField(TEXT("command_origin"),Origin) || Origin!=TEXT("native_review"))
        return true; // legacy/unattributed, automatic and line-authored decisions have distinct paths
    const auto Invalid=[&]()
    { if (Error.IsEmpty()) Error=TEXT("The saved native decision lost its exact command or consequence."); return false; };
    const FObject* Roles=nullptr;
    FString Schema,Hash,Token,KindValue,Source; bool Applied=false;
    FOGNarrativeCommand Command;
    if (Receipt.WorldTick<0 || !Receipt.PrimaryEntity.IsValid() ||
        !Result->TryGetStringField(TEXT("schema"),Schema) || Schema!=OGNarrative::NarrativeCommandReceiptSchema ||
        !Result->TryGetStringField(TEXT("command_hash"),Hash) ||
        !Result->TryGetStringField(TEXT("confirmation_token"),Token) || Token.IsEmpty() ||
        !Result->TryGetStringField(TEXT("definition_hash"),Source) || Source.IsEmpty() ||
        !Result->TryGetBoolField(TEXT("effects_applied"),Applied) || !Applied ||
        !Result->TryGetObjectField(TEXT("execution_context"),Roles) || !Roles ||
        !Result->TryGetStringField(TEXT("kind"),KindValue) ||
        !Result->TryGetStringField(TEXT("content_id"),Command.ContentId.Value) || !Command.ContentId.IsValid() ||
        !Result->TryGetStringField(TEXT("choice_id"),Command.ChoiceId.Value)) return Invalid();
    FString Name;
    for (const TCHAR* Label:{TEXT("accept_quest"),TEXT("advance_quest"),TEXT("complete_quest"),
        TEXT("start_dialogue"),TEXT("choose_dialogue"),TEXT("resolve_quest_outcome"),TEXT("abandon_quest")})
    {
        EOGNarrativeCommand Candidate;
        if (FCString::Strcmp(Label,TEXT("advance_quest"))==0) Candidate=EOGNarrativeCommand::AdvanceQuest;
        else if (!Kind(Label,Candidate)) continue;
        if (KindValue==LexToString(static_cast<int32>(Candidate)))
        { Command.Kind=Candidate; Name=Label; break; }
    }
    const bool ChoiceRequired=Command.Kind==EOGNarrativeCommand::ChooseDialogue ||
        Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome;
    if (Name.IsEmpty() || (ChoiceRequired?!Command.ChoiceId.IsValid():!Command.ChoiceId.IsEmpty())) return Invalid();
    const auto Bind=[&](const TCHAR* Key,FOGEntityId& Value)
    {
        FString Raw;
        return (*Roles)->TryGetStringField(Key,Raw) && FGuid::Parse(Raw,Value.Value) &&
            Raw.Equals(Value.ToString(),ESearchCase::CaseSensitive);
    };
    auto& C=Command.Context;
    if (!Bind(TEXT("ruler_id"),C.RulerId) || C.RulerId!=Receipt.PrimaryEntity ||
        !Bind(TEXT("interactor_id"),C.InteractorEntityId) || !Bind(TEXT("subject_id"),C.SubjectId) ||
        !Bind(TEXT("location_id"),C.LocationId) || (C.SubjectId.IsValid() && !Receipt.RelatedEntities.Contains(C.SubjectId)) ||
        (C.InteractorEntityId.IsValid() && C.InteractorEntityId!=C.RulerId &&
            !Receipt.RelatedEntities.Contains(C.InteractorEntityId))) return Invalid();
    if (Command.Kind==EOGNarrativeCommand::AdvanceQuest)
    {
        const FValues* Rows=nullptr;
        if (!Result->TryGetArrayField(TEXT("submitted_evidence"),Rows) || !Rows || Rows->IsEmpty() || Rows->Num()>256) return Invalid();
        for (const auto& Row:*Rows)
        {
            FOGEntityId Event; FString Serialized;
            if (!Row || Row->Type!=EJson::String || !Row->TryGetString(Serialized) ||
                !FGuid::Parse(Serialized,Event.Value) || !Event.IsValid() || Command.EvidenceEventIds.Contains(Event)) return Invalid();
            FOGWorldEvent Actual; bool Found=false;
            if (!Store.TryReadWorldEvent(Event,Found,Actual,Error)) return false;
            if (!Found || Actual.EventId!=Event || !OGNarrativeCausality::Precedes(Store,Actual,Receipt,Error)) return Invalid();
            Command.EvidenceEventIds.Add(Event);
        }
    }
    else if (Result->HasField(TEXT("submitted_evidence"))) return Invalid();
    if (!Hash.Equals(OGNarrative::CommandHash(Command),ESearchCase::CaseSensitive)) return Invalid();
    Out=MakeShared<FJsonObject>();
    Out->SetStringField(TEXT("command_receipt"),Receipt.EventId.ToString());
    Out->SetStringField(TEXT("command_origin"),Origin);
    Out->SetStringField(TEXT("command_kind"),Name);
    Out->SetStringField(TEXT("world_tick"),LexToString(Receipt.WorldTick));
    Out->SetStringField(TEXT("viewer_id"),C.RulerId.ToString());
    Out->SetStringField(TEXT("content_id"),Command.ContentId.Value);
    Out->SetStringField(TEXT("definition_hash"),Source);
    if (ChoiceRequired) Out->SetStringField(TEXT("choice_id"),Command.ChoiceId.Value);
    for (const TCHAR* Key:{TEXT("display_name"),TEXT("choice_text")})
    {
        FString Label;
        if (Result->TryGetStringField(Key,Label) && !Label.IsEmpty()) Out->SetStringField(Key,Label);
    }
    AppendCommittedOutcomes(Result,Out);
    return true;
}
}
bool FOGNarrativeAuthorshipService::ProjectDecision(const UOGIntelligenceDefinition& D,const FOGEntityId& Perspective,
    const FOGStrategicRuleContext& C,FObject& Out,FString& Error) const
{
    Out.Reset();
    FString Type;
    if (D.Perspective!=EOGIntelligencePerspective::WorldAuthor || !C.Facts ||
        !C.Facts->TryGetStringField(TEXT("source_event_type"),Type) ||
        (Type!=TEXT("narrative.authored_choice_selected") && FName(*Type)!=OGNarrative::NarrativeReceiptType)) return true;
    const auto Cause=Id(C.Facts,TEXT("source_event_id"));
    FOGWorldEvent Selection,Source,Consequence;
    bool Found=false;
    if (!Store.TryReadWorldEvent(Cause,Found,Selection,Error) || !Found ||
        Selection.EventId!=Cause || Selection.EventType!=FName(*Type) || Selection.WorldTick<0 || Selection.WorldTick>C.WorldTick) return false;
    const auto Viewer=Selection.PrimaryEntity;
    if (Selection.EventType==OGNarrative::NarrativeReceiptType)
        return Viewer==Perspective?ReviewedDecision(Store,Selection,Out,Error):true;
    if (!Perspective.IsValid()) return true;
    FObject Body,Passage,Actual,Result;
    if (!Parse(Selection.PayloadJson,Body,Error)) return false;
    const auto DocumentId=Id(Body,TEXT("document_id"));
    if (!Document(Store,DocumentId,Viewer,C.WorldTick,Passage,Source,Error)) return false;
    if (Passage->GetStringField(TEXT("scope"))!=D.AuthorshipScope.ToString()) return true;
    FString Line,Selected;
    FOGEntityId Verified;
    if (!Body->TryGetStringField(TEXT("line_id"),Line) ||
        !ReadChoiceSelection(DocumentId,Viewer,Line,C.WorldTick,Selected,Verified,Error) || Verified!=Cause ||
        !Choice(Passage,Line,Selected,Actual,Error)) return false;
    const auto Request=Id(Body,TEXT("command_request_id"));
    if (!Store.TryReadWorldEvent(Request,Found,Consequence,Error) || !Found ||
        !Parse(Consequence.PayloadJson,Result,Error)) return false;
    bool Applied=false;
    FString Origin;
    if (!Result->TryGetBoolField(TEXT("effects_applied"),Applied) || !Applied ||
        (Result->HasField(TEXT("command_origin")) && (!Result->TryGetStringField(TEXT("command_origin"),Origin) ||
            Origin!=TEXT("authored_choice")))) return false;
    Out=MakeShared<FJsonObject>();
    Out->SetStringField(TEXT("command_origin"),TEXT("authored_choice"));
    Out->SetStringField(TEXT("selection_receipt"),Cause.ToString());
    Out->SetStringField(TEXT("world_tick"),LexToString(Selection.WorldTick));
    Out->SetStringField(TEXT("viewer_id"),Viewer.ToString());
    Out->SetStringField(TEXT("document_id"),DocumentId.ToString());
    Out->SetStringField(TEXT("line_id"),Line);
    Out->SetStringField(TEXT("choice_id"),Selected);
    Out->SetStringField(TEXT("choice_text"),Actual->GetStringField(TEXT("text")));
    Out->SetStringField(TEXT("command_receipt"),Request.ToString());
    Out->SetStringField(TEXT("authorship_receipt"),Source.EventId.ToString());
    Out->SetStringField(TEXT("command_kind"),Actual->GetObjectField(TEXT("command"))->GetStringField(TEXT("command_kind")));
    AppendCommittedOutcomes(Result,Out);
    return true;
}
