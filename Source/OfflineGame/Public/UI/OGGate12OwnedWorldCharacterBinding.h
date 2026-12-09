#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"
#include "OGGate12OwnedWorldCharacterBinding.generated.h"

/** The authored World playable actor must bind the exact live persisted
 * Ruler -> Identity -> Version -> owned Manifestation, and restore the
 * genuine character kit, wardrobe, rig, camera and Privacy rendering.
 * No QA fixture, generic pawn, fake owner or runtime mutation of ownership.
 */
UINTERFACE(BlueprintType)
class OFFLINEGAME_API UOGGate12OwnedWorldCharacterBinding : public UInterface
{
    GENERATED_BODY()
};

class OFFLINEGAME_API IOGGate12OwnedWorldCharacterBinding
{
    GENERATED_BODY()
public:
    UFUNCTION(BlueprintNativeEvent, BlueprintCallable,
        Category="OfflineGame|Character|World")
    bool BindOwnedWorldCharacter(
        const FOGEntityId& RulerId,
        const FOGContentId& IdentityId,
        const FOGContentId& VersionId,
        const FOGEntityId& ManifestationId,
        bool bSfwPresentation);

    /** Live native proof used by generic combat input; a selected portrait is not proof. */
    virtual bool MatchesOwnedCombatBody(const FOGEntityId& RulerId,
        const FOGEntityId& ManifestationId,const FOGContentId& VersionId) const { return false; }
    /** Optional authored presentation commands, not gameplay authority. */
    virtual void ListWorldEmotes(TArray<FText>& Out) const { Out.Reset(); }
    virtual bool PlayWorldEmote(int32 Index,FString& Error)
    { Error=TEXT("This body has no authored emote for that selection."); return false; }
};
