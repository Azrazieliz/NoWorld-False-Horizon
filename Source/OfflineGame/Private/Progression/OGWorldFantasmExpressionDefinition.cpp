#include "Progression/OGWorldFantasmExpressionDefinition.h"

bool UOGWorldFantasmExpressionDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || Expressions.IsEmpty())
    { Error=TEXT("World Fantasm expression requires its actual sourced native profile."); return false; }
    TSet<FOGContentId> Ids;
    for (const auto& Expression:Expressions)
    {
        const auto& Native=Expression.NativeDefinition;
        const bool HasNative=Native.Id.IsValid();
        if (!Expression.ExpressionId.IsValid() || Ids.Contains(Expression.ExpressionId) ||
            (!Native.Id.IsEmpty() && !HasNative) || (!HasNative && Expression.Capabilities.IsEmpty()) ||
            (HasNative && (Native.MinimumVersion<1 ||
                (Expression.NativeRole==TEXT("passive")?Native.System!=TEXT("passive"):
                    ((Expression.NativeRole!=TEXT("active") && Expression.NativeRole!=TEXT("ultimate")) || Native.System!=TEXT("ability"))))))
        { Error=TEXT("World Fantasm expressions require distinct authored capabilities or compatible native ability/passive roles."); return false; }
        Ids.Add(Expression.ExpressionId);
        for (const auto& Resource:Expression.Resources)
            if (!HasNative || !Resource.Id.IsValid() || Resource.System!=TEXT("combat_resource") || Resource.MinimumVersion<1)
            { Error=TEXT("World Fantasm resources must belong to an actual native expression."); return false; }
        for (FName Capability:Expression.Capabilities)
            if (Capability.IsNone()) { Error=TEXT("World Fantasm capability claims must name actual supported capabilities."); return false; }
    }
    return true;
}

void UOGWorldFantasmExpressionDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Expression:Expressions)
    {
        if (Expression.NativeDefinition.Id.IsValid()) Out.Add(Expression.NativeDefinition);
        Out.Append(Expression.Resources);
    }
}
