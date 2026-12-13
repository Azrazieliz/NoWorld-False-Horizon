#include "UI/OGNativeUiContent.h"

UOGNativeUiContentDefinition::UOGNativeUiContentDefinition() { System=TEXT("ui_content"); }

bool UOGNativeUiContentDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("ui_content")) { Error=TEXT("UI content labels require their registered namespace."); return false; }
    TSet<FString> Seen;
    for (const auto& Entry:Labels)
    {
        const FString Key=Entry.Kind.ToString()+TEXT("|")+Entry.ContentId.ToString();
        if (Entry.Kind.IsNone()||!Entry.ContentId.IsValid()||Entry.Label.IsEmpty()||Seen.Contains(Key))
        { Error=TEXT("UI labels require a unique kind/content identity and localized display text."); return false; }
        Seen.Add(Key);
    }
    return true;
}

bool UOGNativeUiContentDefinition::FindLabel(FName Kind,const FOGContentId& Id,FOGNativeUiLabel& Out)
{
    Out=FOGNativeUiLabel();
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Library||!Id.IsValid()) return false;
    TArray<UDataAsset*> Definitions;
    Library->List(TEXT("ui_content"),StaticClass(),Definitions);
    bool Found=false;
    for (auto* Asset:Definitions)
    {
        const auto* Definition=Cast<UOGNativeUiContentDefinition>(Asset);
        if (!Definition) continue;
        for (const auto& Entry:Definition->Labels)
            if (Entry.Kind==Kind&&Entry.ContentId==Id)
            {
                if (Found&&(!Out.Label.EqualTo(Entry.Label)||Out.DisplayOrder!=Entry.DisplayOrder))
                    return false; // Conflicting labels are never selected by installation order.
                Out=Entry; Found=true;
            }
    }
    return Found;
}

FText UOGNativeUiContentDefinition::LabelOr(FName Kind,const FOGContentId& Id,const FText& Fallback)
{
    FOGNativeUiLabel Entry;
    return FindLabel(Kind,Id,Entry)?Entry.Label:Fallback;
}
