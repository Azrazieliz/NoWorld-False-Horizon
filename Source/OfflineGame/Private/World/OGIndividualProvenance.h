#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

// A definition name alone does not identify a rule that was present in a save.
// Compare the retained publication and all of its package and source bindings,
// independently of manifest order.
namespace OGIndividualProvenance
{
inline bool Same(const TSharedPtr<FJsonObject>& Before,const TSharedPtr<FJsonObject>& Current)
{
    if (!Before || !Current) return false;
    for (const TCHAR* Field:{TEXT("definition_id"),TEXT("definition_system")})
    {
        FString A,B;
        if (!Before->TryGetStringField(Field,A) || A.IsEmpty() || !Current->TryGetStringField(Field,B) || A!=B) return false;
    }
    const TSharedPtr<FJsonObject>* OldPackages=nullptr; const TSharedPtr<FJsonObject>* NewPackages=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* OldSources=nullptr; const TArray<TSharedPtr<FJsonValue>>* NewSources=nullptr;
    if (!Before->TryGetObjectField(TEXT("package_versions"),OldPackages) || !Current->TryGetObjectField(TEXT("package_versions"),NewPackages) ||
        (*OldPackages)->Values.Num()!=(*NewPackages)->Values.Num() || !Before->TryGetArrayField(TEXT("definition_sources"),OldSources) ||
        !Current->TryGetArrayField(TEXT("definition_sources"),NewSources)) return false;
    for (const auto& Pair:(*OldPackages)->Values)
    {
        const TSharedPtr<FJsonObject>* Other=nullptr;
        if (!Pair.Value || Pair.Value->Type!=EJson::Object || !(*NewPackages)->TryGetObjectField(Pair.Key,Other)) return false;
        const auto Original=Pair.Value->AsObject(); double A=0,B=0; FString First,Second;
        if (!Original || !Original->TryGetNumberField(TEXT("version"),A) || !(*Other)->TryGetNumberField(TEXT("version"),B) || A!=B ||
            !Original->TryGetStringField(TEXT("hash"),First) || !(*Other)->TryGetStringField(TEXT("hash"),Second) || First!=Second) return false;
    }
    TArray<FString> Old,New;
    for (const auto& Value:*OldSources)
    {
        if (!Value || Value->Type!=EJson::String) return false;
        Old.Add(Value->AsString());
    }
    for (const auto& Value:*NewSources)
    {
        if (!Value || Value->Type!=EJson::String) return false;
        New.Add(Value->AsString());
    }
    Old.Sort(); New.Sort(); return Old==New;
}
}
