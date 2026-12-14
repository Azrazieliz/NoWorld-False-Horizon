#pragma once

#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"

class UOGWorldExplorationPoint;
class UOGWorldSimulationReceiver;

/** Only visible actions at this body. The order can change as the player
 * looks around, so a Next tap must match the actually displayed choices. */
struct FOGExplorationChoice
{
    TWeakObjectPtr<UOGWorldExplorationPoint> Point;
    FOGEntityId ExistingOperation;
    uint64 Contact=0;
    bool operator==(const FOGExplorationChoice& Other) const;
};

/** Transient input identity, not proof of contact, consent or payment. The
 * HUD must not fall through to a different action when its target unloads. */
struct OFFLINEGAME_API FOGExplorationFocus
{
    TWeakObjectPtr<UOGWorldExplorationPoint> Point;
    TWeakObjectPtr<UOGWorldSimulationReceiver> Body;
    FOGEntityId Ruler,Actor,Location;
    FOGEntityId ExistingOperation;
    FOGContentId Definition;
    int64 Revision=0;
    uint64 Contact=0;
    int32 ReviewStep=0;
    FString ReviewLine;
    bool bFinalStep=false;
    int32 ChoiceOrdinal=0,ChoiceCount=0;
    TArray<FOGExplorationChoice> Choices;
    bool Arrival=false;
    bool WasPresented() const { return Definition.IsValid(); }
    bool SameContact(const FOGExplorationFocus& Other) const;
};

/** Exact immutable location binding rebuilt from the admitted construction
 * and its receipt. No native mesh, body or contact pointer is serialized. */
struct FOGLandmarkBinding
{
    FOGEntityId Site,Origin,Destination,Construction,Receipt,Anchor,Parent;
    FOGEntityId Ground,Environment;
    bool bSupported=false;
};
