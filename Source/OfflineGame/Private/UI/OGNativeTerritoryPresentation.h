#pragma once

#include "Persistence/OGWorldStore.h"
#include "UI/OGNativeUiContent.h"
#include "World/OGSovereigntyDefinitions.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace OGNativeTerritoryPresentation
{
inline FString Label(FName Kind,const FOGContentId& Id,const TCHAR* Fallback)
{ return UOGNativeUiContentDefinition::LabelOr(Kind,Id,FText::FromString(Fallback)).ToString(); }
/** Call only after the subject passed the current player's ownership/discovery query. */
inline FString KnownEntityTitle(IOGWorldStore& Store,const FOGEntityId& Id,const TCHAR* Fallback)
{
    bool Found=false; FName Kind; FString State,Error; int64 Revision=0;
    TSharedPtr<FJsonObject> Object;
    if (Id.IsValid() && Store.TryReadEntity(Id,Found,Kind,State,Revision,Error) && Found &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State),Object) && Object)
        for (const TCHAR* Key:{TEXT("display_name"),TEXT("name")})
        {
            FString Name;
            if (Object->TryGetStringField(Key,Name) && !Name.TrimStartAndEnd().IsEmpty() && Name!=Id.ToString())
                return Name.TrimStartAndEnd();
        }
    return Fallback;
}
inline bool RetainsHolding(FName State)
{ return State==TEXT("controlled") || State==TEXT("effective") || State==TEXT("displaced"); }
inline FString ControlLabel(FName State)
{
    if (State==TEXT("controlled") || State==TEXT("effective")) return TEXT("Controlled");
    if (State==TEXT("displaced")) return TEXT("Control interrupted");
    if (State==TEXT("lost")) return TEXT("Former holding");
    return TEXT("Control unavailable");
}
inline FString DomainLabel(FName State)
{
    if (State==TEXT("functional")) return TEXT("Domain intact");
    if (State==TEXT("damaged")) return TEXT("Domain damaged");
    if (State==TEXT("heart_lost_ruining")) return TEXT("Heart lost; Domain declining");
    if (State==TEXT("ruined")) return TEXT("Domain in ruin");
    if (State==TEXT("reconstituting")) return TEXT("Heart reconstitution in progress");
    if (State==TEXT("none") || State.IsNone()) return TEXT("Territory without an awakened Domain");
    return TEXT("Domain state unavailable");
}
inline FString LifecycleLabel(EOGDomainCoreLifecycle State)
{
    if (State==EOGDomainCoreLifecycle::Dormant) return TEXT("Dormant Core");
    if (State==EOGDomainCoreLifecycle::Awakened) return TEXT("Awakened Core");
    if (State==EOGDomainCoreLifecycle::Broken) return TEXT("Broken Core");
    return TEXT("Absorbed Core");
}
inline FString OperationLabel(EOGDomainOperationKind Kind)
{
    switch (Kind)
    {
    case EOGDomainOperationKind::Awaken:return TEXT("Awaken Core");
    case EOGDomainOperationKind::Evolve:return TEXT("Evolve Core");
    case EOGDomainOperationKind::Repair:return TEXT("Repair Core");
    case EOGDomainOperationKind::Suppress:return TEXT("Suppress Core");
    case EOGDomainOperationKind::Seal:return TEXT("Seal Core");
    case EOGDomainOperationKind::Isolate:return TEXT("Isolate Domain");
    case EOGDomainOperationKind::Corrupt:return TEXT("Corrupt Core");
    case EOGDomainOperationKind::Destabilize:return TEXT("Destabilize Core");
    case EOGDomainOperationKind::Restore:return TEXT("Restore Core");
    case EOGDomainOperationKind::Destroy:return TEXT("Destroy Core");
    case EOGDomainOperationKind::Capture:return TEXT("Capture intact Core");
    case EOGDomainOperationKind::Reconstitute:return TEXT("Reconstitute lost heart");
    case EOGDomainOperationKind::TransformConcept:return TEXT("Transform Concepts");
    case EOGDomainOperationKind::ActivatePower:return TEXT("Activate Domain power");
    case EOGDomainOperationKind::DeactivatePower:return TEXT("Deactivate Domain power");
    }
    return TEXT("Domain action");
}
inline FString OperationName(const FOGDomainOperationRule& Rule)
{ return Label(TEXT("domain_operation"),Rule.OperationId,*OperationLabel(Rule.Kind)); }
inline FString BlockedLabel(FName Reason)
{
    if (Reason==TEXT("absorbed")) return TEXT("This Core survives in its inherited history and cannot act independently.");
    if (Reason==TEXT("broken")) return TEXT("The lost heart needs an exceptional reconstitution path.");
    if (Reason==TEXT("authority")) return TEXT("This action needs effective control or the appropriate delegated Authority.");
    if (Reason==TEXT("recovering")) return TEXT("This action is still recovering.");
    if (Reason==TEXT("awakening")) return TEXT("Awakening needs an intact dormant Core.");
    if (Reason==TEXT("resources")) return TEXT("You do not currently have the required resources.");
    if (Reason==TEXT("reconstitution")) return TEXT("Select the completed local recovery Project required for this lost heart.");
    if (Reason==TEXT("target")) return TEXT("The selected target is no longer available.");
    if (Reason==TEXT("concept_construction")) return TEXT("This action needs an explicit Concept construction with its actual inputs.");
    return TEXT("This action is currently unavailable.");
}
}
