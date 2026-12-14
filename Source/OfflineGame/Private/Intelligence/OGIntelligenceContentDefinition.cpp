#include "Intelligence/OGIntelligenceContentDefinition.h"
#include "OGNarrativeSourceTranscript.h"
#include "World/OGStrategicRuleExecution.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

bool UOGIntelligenceContentDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (Subject.System.IsNone() || !Subject.Id.IsValid() || Subject.MinimumVersion<=0 ||
        Subject.System==DefinitionSystem())
    { Error=TEXT("Semantic content requires a real gameplay definition outside the semantic admission system."); return false; }
    for (const FString* Text:{&WorldMeaningJson,&DiscoveredMeaningJson})
    {
        TSharedPtr<FJsonObject> Object;
        if (!UOGDefinitionLibrary::ValidateUnambiguousJson(*Text,Error) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(*Text),Object) || !Object)
        { if (Error.IsEmpty()) Error=TEXT("Semantic meaning must be an unambiguous structured object."); return false; }
        if (Object->HasField(TEXT("narrative_delivery")) &&
            (Text!=&WorldMeaningJson || Subject.System!=UOGNarrativePresentationDefinition::SystemId()))
        { Error=TEXT("Private cue transcripts belong solely to their own World-author delivery source."); return false; }
    }
    TSet<FName> Seen;
    for (FName Tag:SemanticTags)
    { if (Tag.IsNone() || Seen.Contains(Tag)) { Error=TEXT("Semantic tags must be distinct named concepts."); return false; } Seen.Add(Tag); }
    Seen.Reset();
    for (FName Key:DiscoveryFactKeys)
    { if (Key.IsNone() || Seen.Contains(Key)) { Error=TEXT("Semantic discovery requires distinct actual fact keys."); return false; } Seen.Add(Key); }
    return FOGStrategicRuleExecution::ValidatePredicate(ProspectiveRequirementsJson,Error);
}

void UOGIntelligenceContentDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{ Super::CollectRequiredDefinitions(Out); Out.Add(Subject); }

bool UOGIntelligenceContentDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!Super::ValidateResolvedReferences(Resolve,Error)) return false;
    auto* Definition=Cast<UOGReusableDefinition>(Resolve(Subject.System,Subject.Id));
    if (!Definition || Definition->System!=Subject.System || Definition->DefinitionId!=Subject.Id)
    { Error=TEXT("The semantic subject must resolve to its exact installed reusable gameplay definition."); return false; }
    if (Subject.System==UOGNarrativePresentationDefinition::SystemId())
    {
        TSharedPtr<FJsonObject> Meaning;
        TMap<FString,FString> Verified;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(WorldMeaningJson),Meaning) || !Meaning ||
            !OGNarrativeSourceTranscript::Read(Meaning,Cast<UOGNarrativePresentationDefinition>(Definition),Verified,Error)) return false;
    }
    return true;
}

