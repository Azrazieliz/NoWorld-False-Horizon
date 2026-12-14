#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"

class UOGGameCoreSubsystem;

/** A visual consumer may project this exact current copy. It cannot command
 * the character, add a copy, follow a contract transfer or rewrite its kit.
 * The UI and its isolated camera use the same canonical read witness. */
struct OFFLINEGAME_API FOGCharacterVisualPin
{
    FOGEntityId Ruler,ContractOwner,Copy;
    FOGContentId Identity,Version;
    FName Surface;
    bool bThreeDimensional=false,bSafe=true;
    bool Check(UOGGameCoreSubsystem* Core);
    struct FVisualStamp;
    TSharedPtr<FVisualStamp> LastCheck;
    FOGEntityId OriginPull;
};
