#pragma once

#include "Intelligence/OGIntelligenceDefinition.h"
#include "Persistence/OGWorldStore.h"

/** An opt-in binding of an installed operator, never an extra operation.
 * Only the prepared job sees this specialization. The source asset, its
 * authority, physical costs, predicates and result program remain untouched. */
namespace OGKnownInvention
{
using FObject=TSharedPtr<FJsonObject>;
using FRows=TArray<TSharedPtr<FJsonValue>>;
using FOperator=FOGIntelligenceGameplayOperator;

struct FBinding
{
    const FOperator* Installed=nullptr;
    TSharedPtr<FOperator> Specialized;
    FString Admission;
    FString Profile;
    FString ActorProof;
    FOGEntityId Local;
    int32 FixedInputs=0;
    bool IsConcept() const { return !Profile.IsEmpty(); }
    const FOperator& Source() const { return Specialized?*Specialized:*Installed; }
};

bool ValidateDeclaration(const FObject& Meaning,const FOGDefinitionReference& Subject,
    const FOGDefinitionResolver& Resolve,FString& Error);
bool ValidateTemplate(const UOGIntelligenceDefinition& Definition,const FOperator& Source,FString& Error);
bool Project(IOGWorldStore& Store,const UOGIntelligenceDefinition& Definition,const FOGEntityId& Person,
    int64 Tick,const FRows& Content,TArray<FBinding>& Out,FString& Error);
bool HasDiscoveryCause(const UOGIntelligenceDefinition& Definition,const FOGEntityId& Person,const FOGWorldEvent& Event,
    const FRows& Content,const TArray<FBinding>& Variants);
bool Select(const UOGIntelligenceDefinition& Definition,const FOperator& Installed,const FObject& Context,
    const FObject& Row,FBinding& Out,FString& Error);
bool Recheck(IOGWorldStore& Store,const UOGIntelligenceDefinition& Definition,const FOGEntityId& Person,
    const FBinding& Binding,int64 Tick,FString& Error);
}
