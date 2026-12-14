#pragma once

#include "Runtime/OGNarrativePresentation.h"
#include "Dom/JsonObject.h"

// A digest cannot supply a phrase to an author. Optional admitted private
// transcripts are useful only when their original UTF-8 bytes match a real
// discourse cue, in the declared language, in this very definition.
namespace OGNarrativeSourceTranscript
{
inline bool Read(const TSharedPtr<FJsonObject>& Meaning,const UOGNarrativePresentationDefinition* Asset,
    TMap<FString,FString>& ByHash,FString& Error)
{
    ByHash.Reset();
    if (!Meaning || !Meaning->HasField(TEXT("narrative_delivery"))) return true;
    const auto Invalid=[&]()
    { Error=TEXT("A narrative transcript must match its exact admitted cue, language and UTF-8 recording reference."); return false; };
    const TSharedPtr<FJsonObject>* Delivery=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Lines=nullptr;
    FString Format;
    if (!Asset || !Meaning->TryGetObjectField(TEXT("narrative_delivery"),Delivery) || !Delivery || !*Delivery ||
        (*Delivery)->Values.Num()!=2 || !(*Delivery)->TryGetStringField(TEXT("schema"),Format) ||
        Format!=TEXT("noworld.narrative-delivery.v1") || !(*Delivery)->TryGetArrayField(TEXT("lines"),Lines) ||
        !Lines || Lines->IsEmpty() || Lines->Num()>Asset->Cues.Num()) return Invalid();
    TSet<int32> Seen;
    for (const auto& Value:*Lines)
    {
        if (!Value || Value->Type!=EJson::Object) return Invalid();
        const auto Entry=Value->AsObject();
        FString Key,Language,Text;
        if (!Entry || Entry->Values.Num()!=3 || !Entry->TryGetStringField(TEXT("line_key"),Key) || Key.IsEmpty() ||
            !Entry->TryGetStringField(TEXT("spoken_language"),Language) || Language.IsEmpty() ||
            !Entry->TryGetStringField(TEXT("text"),Text) || Text.TrimStartAndEnd().IsEmpty()) return Invalid();
        const auto Hash=FOGNarrativeDeliveryEvidence::TranscriptHash(Text);
        if (Hash.IsEmpty()) return Invalid();
        const int32 Match=Asset->Cues.IndexOfByPredicate([&](const auto& Cue)
        {
            return !Cue.DialogueId.IsValid() && Cue.CueId.ToString().Equals(Key,ESearchCase::CaseSensitive) &&
                Cue.SpokenLanguage.ToString().Equals(Language,ESearchCase::CaseSensitive) &&
                Cue.TranscriptSha256.Equals(Hash,ESearchCase::CaseSensitive);
        });
        if (Match==INDEX_NONE || Seen.Contains(Match)) return Invalid();
        Seen.Add(Match);
        const auto* Existing=ByHash.Find(Hash);
        if (Existing && !Existing->Equals(Text,ESearchCase::CaseSensitive)) return Invalid();
        ByHash.Add(Hash,Text);
    }
    return true;
}
}
