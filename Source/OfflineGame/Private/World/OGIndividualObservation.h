#pragma once

#include "Dom/JsonObject.h"
#include "Events/OGWorldEvent.h"

namespace OGIndividualObservation
{
/** A related entity can be the subject of somebody else's belief. It is not
 * thereby a witness to the belief, a private memory, or an unsent message.
 * Keep journal receipts intact, including those from an older save, and
 * project a separate copy for each actual observer. */
bool Project(const FOGWorldEvent& Event,const FOGEntityId& Observer,const TSharedPtr<FJsonObject>& Raw,
    TSharedPtr<FJsonObject>& Visible);
// Source perceived by this individual, not the authority who issued a command.
// Supply only a payload returned by Project for this exact receipt and owner.
FOGEntityId PerceivedSource(const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Visible);
bool CanChangeDecision(FName Type);

// A development journal proves an act, not public access to the recipe,
// protected rank history or why another individual contemplated an act.
// For these receipts even a World-author context gets no raw evidence.
bool IsDevelopmentRecord(FName Type);
bool LimitDevelopment(FName Type,const TSharedPtr<FJsonObject>& Raw,TSharedPtr<FJsonObject>& Out);
}
