#pragma once
#include "CoreMinimal.h"
#include "Effects/OGNativeEffectTypes.h"

struct FOGTurnBattleState;
struct FOGWorldEvent;

/** Read-only witness resolver for the existing newest-to-oldest encounter
 * receipt walk. A field returning a spell does not grant the original skill.
 * No contact, roll, payment, pulse, or reward is re-executed on reopen. */
class FOGReturnedEffectHistory
{
public:
    explicit FOGReturnedEffectHistory(const FOGTurnBattleState& State);
    bool Observe(const FOGWorldEvent& Event,const FJsonObject& Payload);
    bool Complete() const { return Pending==0 && Deliveries.IsEmpty() && Casts.IsEmpty(); }
    static bool HasReturns(const FOGTurnBattleState& State);
private:
    struct FApplication
    {
        const FOGNativeEffectInstance* Status=nullptr;
        const FOGNativeEffectStackContribution* Share=nullptr;
        FOGEntityId Holder;
        const FOGReturnedEffectAuthority& Authority() const { return Share?Share->ReturnedBy:Status->ReturnedBy; }
        const FOGEntityId& Executor() const { return Share?Share->SourceUnitId:Status->SourceUnitId; }
        const FOGContentId& Skill() const { return Share?Share->SourceSkillId:Status->SourceSkillId; }
        const FOGContentId& Version() const { return Share?Share->SourceVersionId:Status->SourceVersionId; }
        const FString& Key() const { return Share?Share->SourceAbilityKey:Status->SourceAbilityKey; }
    };
    struct FDelivery
    {
        FApplication Application;
        int32 PendingTransfers=0;
    };
    TMap<FString,FApplication> Latest;
    TMap<int64,FApplication> Contributions;
    TMap<FString,FDelivery> Deliveries;
    TMap<FString,FApplication> Casts;
    int64 Pending=0;
    static bool MatchesDelivery(const FApplication& Application,const FJsonObject& Payload,
        const FJsonObject& Witness,const FOGEntityId& Controller);
    bool Accept(const FApplication& Expected,const FJsonObject& Row,int64 Sequence,
        const FOGWorldEvent& Event,const FJsonObject& Payload);
    bool EarlierDelivery(const FOGWorldEvent& Event,const FJsonObject& Payload);
};
