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

namespace
{
bool IsPlayerLabel(const FOGNativeUiLabel& Entry)
{
    const FString Value=Entry.Label.ToString().TrimStartAndEnd();
    return !Value.IsEmpty() && !Value.Equals(Entry.ContentId.ToString(),ESearchCase::IgnoreCase);
}

bool SameUiLabel(const FOGNativeUiLabel& Left,const FOGNativeUiLabel& Right)
{
    return Left.Label.EqualTo(Right.Label) && Left.DisplayOrder==Right.DisplayOrder &&
        Left.Description.EqualTo(Right.Description);
}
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
                if (!IsPlayerLabel(Entry) || (Found && !SameUiLabel(Out,Entry)))
                { Out=FOGNativeUiLabel(); return false; }
                Out=Entry; Found=true;
            }
    }
    return Found;
}

void UOGNativeUiContentDefinition::FindVisibleLabels(FName Kind,const TSet<FOGContentId>& Visible,
    TMap<FOGContentId,FOGNativeUiLabel>& Out)
{
    Out.Reset();
    if (Kind.IsNone() || Visible.IsEmpty() || !IsInGameThread()) return;
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Library) return;

    TArray<UDataAsset*> Definitions;
    Library->List(TEXT("ui_content"),StaticClass(),Definitions);
    TSet<FOGContentId> Rejected;
    for (auto* Asset:Definitions)
    {
        const auto* Definition=Cast<UOGNativeUiContentDefinition>(Asset);
        if (!Definition) continue;
        for (const auto& Entry:Definition->Labels)
        {
            const auto& Id=Entry.ContentId;
            if (Entry.Kind!=Kind || !Visible.Contains(Id) || Rejected.Contains(Id) || !Id.IsValid()) continue;
            const auto* Existing=Out.Find(Id);
            if (!IsPlayerLabel(Entry) || (Existing && !SameUiLabel(*Existing,Entry)))
            {
                // A later matching copy cannot revive a disputed label.
                Rejected.Add(Id);
                Out.Remove(Id);
            }
            else if (!Existing) Out.Add(Id,Entry);
        }
    }
}

FText UOGNativeUiContentDefinition::LabelOr(FName Kind,const FOGContentId& Id,const FText& Fallback)
{
    FOGNativeUiLabel Entry;
    return FindLabel(Kind,Id,Entry)?Entry.Label:Fallback;
}
