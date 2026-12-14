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
bool CanChangeDecision(FName Type);
}
