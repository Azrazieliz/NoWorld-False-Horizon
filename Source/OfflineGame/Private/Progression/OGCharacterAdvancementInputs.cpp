#include "Progression/OGCharacterAdvancementService.h"
#include "Dom/JsonObject.h"

bool FOGCharacterAdvancementRequest::ReadSkillInputs(const TSharedPtr<FJsonObject>& Payload,
    const TCHAR* ScalarField,const TCHAR* SequenceField,FString& Error)
{
    if (!Payload || !ScalarField || !SequenceField)
    { Error=TEXT("Skill construction requires a structured source selection."); return false; }
    TMap<FName,FOGContentId> Scalars; TMap<FName,TArray<FOGContentId>> Sequences;
    const TSharedPtr<FJsonObject>* Object=nullptr;
    if (Payload->HasField(ScalarField))
    {
        if (!Payload->TryGetObjectField(ScalarField,Object))
        { Error=TEXT("Skill inputs must map source-owned role names to actual technique or primitive IDs."); return false; }
        for (const auto& Pair:(*Object)->Values)
        {
            const FName Role(*Pair.Key); FString Value;
            if (Role.IsNone() || Scalars.Contains(Role) || !Pair.Value || !Pair.Value->TryGetString(Value) || !FOGContentId(Value).IsValid())
            { Error=TEXT("Skill input roles must be distinct and retain an actual source identity."); return false; }
            Scalars.Add(Role,FOGContentId(Value));
        }
    }
    if (Payload->HasField(SequenceField))
    {
        if (!Payload->TryGetObjectField(SequenceField,Object))
        { Error=TEXT("Variable skill inputs require named ordered arrays of actual source identities."); return false; }
        for (const auto& Pair:(*Object)->Values)
        {
            const FName Role(*Pair.Key); const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
            if (Role.IsNone() || Scalars.Contains(Role) || Sequences.Contains(Role) || !Pair.Value || !Pair.Value->TryGetArray(Values))
            { Error=TEXT("A construction role cannot repeat or mix scalar and sequence selections."); return false; }
            TArray<FOGContentId> Inputs;
            for (const auto& Value:*Values)
            {
                FString Id;
                if (!Value || !Value->TryGetString(Id) || !FOGContentId(Id).IsValid())
                { Error=TEXT("Every ordered skill input must identify an actual learned technique or admitted primitive."); return false; }
                Inputs.Add(FOGContentId(Id));
            }
            Sequences.Add(Role,MoveTemp(Inputs));
        }
    }
    SkillInputs=MoveTemp(Scalars); SkillInputSequences=MoveTemp(Sequences); return true;
}
