#include "OGIdentityPerspective.h"
#include "Characters/OGCharacterSourceDefinition.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGWorldIndividualDefinitions.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

namespace OGIdentityPerspectivePrivate
{
using FItem=FOGIdentityPerspective::FItem;
bool Invalid(FString& Error)
{
    if (Error.IsEmpty()) Error=TEXT("The Character lineage lacks its exact corresponding identity, Version or receipt.");
    return false;
}
FItem Layer(const TCHAR* Kind)
{
    auto Value=MakeShared<FJsonObject>();
    Value->SetStringField(TEXT("schema"),TEXT("noworld.character-coordinate.v1"));
    Value->SetStringField(TEXT("layer"),Kind);
    return Value;
}
FItem Authority(const FOGCanonicalIdentityResolution& Link)
{
    auto Value=MakeShared<FJsonObject>();
    Value->SetStringField(TEXT("state"),Link.bHistoricalAuthority?TEXT("historical"):TEXT("current"));
    Value->SetStringField(TEXT("authority_namespace"),Link.AuthorityNamespace);
    Value->SetStringField(TEXT("authority_revision"),Link.AuthorityRevision);
    Value->SetStringField(TEXT("canonical_namespace"),TEXT("CH"));
    Value->SetStringField(TEXT("canonical_id"),Link.CanonicalCharacterId);
    Value->SetStringField(TEXT("entry_digest"),Link.EntryDigest);
    Value->SetStringField(TEXT("mapping_receipt_id"),Link.MappingReceiptId.ToString());
    Value->SetStringField(TEXT("admitted_tick"),LexToString(Link.AdmittedTick));
    Value->SetStringField(TEXT("lifecycle"),Link.Lifecycle);
    Value->SetStringField(TEXT("association_status"),Link.AssociationStatus);
    if (Link.HasCurrentCharacterReference())
    {
        auto Reference=MakeShared<FJsonObject>();
        Reference->SetStringField(TEXT("authority"),Link.CharacterAuthority);
        Reference->SetStringField(TEXT("revision"),Link.CharacterRevision);
        Reference->SetStringField(TEXT("object"),Link.CharacterObject);
        Value->SetObjectField(TEXT("character_reference"),Reference);
    }
    // No K07 catalogue body, aliases, source paths, capabilities, public keys
    // or K01 payload. A local projection of a reference cannot execute K01.
    return Value;
}
const UOGCharacterVersionAsset* VersionSource(const FOGContentId& Id)
{
    auto* Library=UOGDefinitionLibrary::Get();
    return Library?Cast<UOGCharacterVersionAsset>(Library->Resolve(TEXT("character_version"),Id)):nullptr;
}
}

bool FOGIdentityPerspective::Attach(const FOGContentId& Identity,const FItem& Coordinates,FString& Error)
{
    using namespace OGIdentityPerspectivePrivate;
    if (!Identity.IsValid()) return Invalid(Error);
    Coordinates->SetStringField(TEXT("identity_id"),Identity.ToString());
    if (const auto* Cached=Authorities.Find(Identity))
    { Coordinates->SetObjectField(TEXT("authority"),*Cached); return true; }
    bool Found=false;
    FOGCanonicalIdentityResolution Link;
    if (!Links.ResolveLocal(Identity,Found,Link,Error)) return false;
    FItem Value=MakeShared<FJsonObject>();
    if (!Found)
    {
        // Absence of a mapping says nothing about where someone originated.
        Value->SetStringField(TEXT("state"),TEXT("unlinked_local"));
    }
    else
    {
        if (Link.bHistoricalLocalAlias)
        {
            FOGCanonicalIdentityResolution Prior;
            if (!Links.ResolveAtReceipt(Link.AuthorityNamespace,Link.CanonicalCharacterId,Link.RequestedAuthorityRevision,
                Link.RequestedMappingReceiptId,Found,Prior,Error)) return false;
            if (!Found || !Prior.bHistoricalAuthority || Link.RequestedEntryDigest!=Prior.EntryDigest) return Invalid(Error);
            Link=MoveTemp(Prior);
        }
        if (Link.NoWorldIdentity!=Identity || Link.AdmittedTick<0 || Link.AdmittedTick>Tick) return Invalid(Error);
        Value=Authority(Link);
    }
    Coordinates->SetObjectField(TEXT("authority"),Value); Authorities.Add(Identity,MoveTemp(Value));
    return true;
}

bool FOGIdentityPerspective::ForParticipant(const FOGEntityId& Id,FName Kind,const FItem& Entry,FString& Error)
{
    using namespace OGIdentityPerspectivePrivate;
    FItem Coordinates; bool Found=false;
    if (Kind==TEXT("character_manifestation"))
    {
        FOGCharacterManifestationRecord Copy;
        if (!Store.TryReadCharacterManifestation(Id,Found,Copy,Error)) return false;
        if (!Found || Copy.ManifestationId!=Id || !Copy.OwningRulerId.IsValid() || !Copy.ActiveVersionId.IsValid() ||
            Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Tick || Copy.AcquisitionOrdinal<0) return Invalid(Error);
        Coordinates=Layer(TEXT("manifestation"));
        Coordinates->SetStringField(TEXT("manifestation_id"),Id.ToString());
        Coordinates->SetStringField(TEXT("version_id"),Copy.ActiveVersionId.ToString());
        if (const auto* Asset=VersionSource(Copy.ActiveVersionId))
        {
            if (Asset->Version.VersionId!=Copy.ActiveVersionId || Asset->Version.IdentityId!=Copy.IdentityId ||
                Asset->Version.VersionKind.IsNone()) return Invalid(Error);
            Coordinates->SetStringField(TEXT("version_kind"),Asset->Version.VersionKind.ToString());
        }
        // A dormant source can still have a retained copy. No inference of
        // collection rights, location, possession, life state or active kit.
        if (!Attach(Copy.IdentityId,Coordinates,Error)) return false;
    }
    else if (Kind==TEXT("heroic_record"))
    {
        FOGHeroicRecord Record; FOGWorldEvent Death;
        if (!Store.TryReadHeroicRecord(Id,Found,Record,Error)) return false;
        if (!Found || Record.RecordId!=Id || !Record.SourceWorldEntityId.IsValid() ||
            Record.CreatedWorldTick<0 || Record.CreatedWorldTick>Tick || !Record.DeathEventId.IsValid()) return Invalid(Error);
        if (!Store.TryReadWorldEvent(Record.DeathEventId,Found,Death,Error)) return false;
        if (!Found || Death.EventId!=Record.DeathEventId || Death.EventType!=TEXT("individual.died") ||
            Death.PrimaryEntity!=Record.SourceWorldEntityId || Death.WorldTick<0 ||
            Death.WorldTick>Record.CreatedWorldTick) return Invalid(Error);
        Coordinates=Layer(TEXT("heroic_record"));
        Coordinates->SetStringField(TEXT("record_id"),Id.ToString());
        Coordinates->SetStringField(TEXT("source_individual_id"),Record.SourceWorldEntityId.ToString());
        Coordinates->SetStringField(TEXT("source_death_receipt_id"),Record.DeathEventId.ToString());
        if (Record.PatternId.IsValid()) Coordinates->SetStringField(TEXT("pattern_id"),Record.PatternId.ToString());
        if (!Attach(Record.IdentityId,Coordinates,Error)) return false;
    }
    else if (Kind==TEXT("npc"))
    {
        FOGWorldIndividualView Person;
        if (!FOGCharacterWorldStateService(Store).ReadIndividual(Id,Tick,Person,Error)) return false;
        if (Person.EntityId!=Id || !Person.bUniqueWorldIndividual || !Person.LifeId.IsValid()) return Invalid(Error);
        Coordinates=Layer(TEXT("world_individual"));
        Coordinates->SetStringField(TEXT("individual_id"),Id.ToString());
        Coordinates->SetStringField(TEXT("life_id"),Person.LifeId.ToString());
        if (Person.OriginDefinitionId.IsValid()) Coordinates->SetStringField(TEXT("origin_definition_id"),Person.OriginDefinitionId.ToString());
        // A generated person has a unique history, not an implied CH or copy.
    }
    else return true;
    Entry->SetObjectField(TEXT("identity_coordinates"),Coordinates);
    return true;
}

bool FOGIdentityPerspective::ForDefinition(FName System,const FOGContentId& Id,const FItem& Entry,FString& Error)
{
    using namespace OGIdentityPerspectivePrivate;
    FItem Coordinates;
    if (System==TEXT("character_identity"))
    {
        Coordinates=Layer(TEXT("identity"));
        if (!Attach(Id,Coordinates,Error)) return false;
    }
    else if (System==TEXT("character_version"))
    {
        const auto* Asset=VersionSource(Id);
        if (!Asset || Asset->Version.VersionId!=Id || Asset->Version.VersionKind.IsNone()) return Invalid(Error);
        Coordinates=Layer(TEXT("version"));
        Coordinates->SetStringField(TEXT("version_id"),Id.ToString());
        Coordinates->SetStringField(TEXT("version_kind"),Asset->Version.VersionKind.ToString());
        if (!Attach(Asset->Version.IdentityId,Coordinates,Error)) return false;
    }
    else return true;
    Entry->SetObjectField(TEXT("identity_coordinates"),Coordinates);
    return true;
}

bool FOGIdentityPerspective::ForDesign(const FOGDefinitionReference& Subject,const OGCharacterLineage::FDesign& Design,
    const FItem& Entry,FString& Error)
{
    using namespace OGIdentityPerspectivePrivate;
    if (!Design.IsDeclared()) return true;
    const FItem* Current=nullptr;
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Library || !Entry->TryGetObjectField(TEXT("identity_coordinates"),Current) || !Current || !*Current)
        return Invalid(Error);
    const FOGDefinitionResolver Lookup=[Library](FName System,const FOGContentId& Key)->UDataAsset*
    { return Library->Resolve(System,Key); };
    FOGContentId Identity,ReferenceIdentity;
    if (!OGCharacterLineage::Resolve(Design,Subject,Lookup,Identity,ReferenceIdentity,Error) ||
        (*Current)->GetStringField(TEXT("identity_id"))!=Identity.ToString()) return Invalid(Error);
    auto Declaration=MakeShared<FJsonObject>();
    Declaration->SetStringField(TEXT("schema"),TEXT("noworld.design-relationship.v1"));
    Declaration->SetStringField(TEXT("relation"),Design.Relation);
    bool Conflict=false;
    if (Design.Reference.Id.IsValid())
    {
        auto Ref=MakeShared<FJsonObject>();
        if (!ForDefinition(Design.Reference.System,Design.Reference.Id,Ref,Error)) return false;
        const FItem* Other=nullptr;
        if (!Ref->TryGetObjectField(TEXT("identity_coordinates"),Other) || !Other || !*Other ||
            (*Other)->GetStringField(TEXT("identity_id"))!=ReferenceIdentity.ToString()) return Invalid(Error);
        // Two different local IDs can be a migration of one CH address.
        // Keep the declaration for revision, never silently split the person.
        if (Design.Relation==TEXT("independent_counterpart"))
        {
            const auto A=(*Current)->GetObjectField(TEXT("authority"));
            const auto B=(*Other)->GetObjectField(TEXT("authority"));
            FString AN,BN,AK,BK;
            Conflict=A->TryGetStringField(TEXT("authority_namespace"),AN) &&
                B->TryGetStringField(TEXT("authority_namespace"),BN) && AN.Equals(BN,ESearchCase::CaseSensitive) &&
                A->TryGetStringField(TEXT("canonical_id"),AK) && B->TryGetStringField(TEXT("canonical_id"),BK) &&
                AK.Equals(BK,ESearchCase::CaseSensitive);
        }
        Declaration->SetObjectField(TEXT("reference"),*Other);
    }
    Declaration->SetStringField(TEXT("status"),Conflict?TEXT("authority_collision"):TEXT("declared_design"));
    Entry->SetObjectField(TEXT("design_relationship"),Declaration);
    return true;
}

bool FOGIdentityPerspective::ForLinkedEvent(const FOGWorldEvent& Event,const FItem& Cause,FString& Error)
{
    using namespace OGIdentityPerspectivePrivate;
    FItem Body; FString Namespace,Canonical,Revision; bool Found=false; FOGCanonicalIdentityResolution Link;
    if (Event.EventType!=TEXT("content.canonical_identity_linked") || !Event.PrimaryEntity.IsValid() ||
        !Event.EventId.IsValid() || Event.WorldTick<0 || Event.WorldTick>Tick ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Body) || !Body ||
        !Body->TryGetStringField(TEXT("authority_namespace"),Namespace) ||
        !Body->TryGetStringField(TEXT("canonical_id"),Canonical) ||
        !Body->TryGetStringField(TEXT("authority_revision"),Revision)) return Invalid(Error);
    if (!Links.ResolveAtReceipt(Namespace,Canonical,Revision,Event.EventId,Found,Link,Error)) return false;
    if (!Found || Link.AdmittedTick!=Event.WorldTick || !Link.NoWorldIdentity.IsValid()) return Invalid(Error);
    auto Coordinates=Layer(TEXT("mapping"));
    Coordinates->SetStringField(TEXT("identity_id"),Link.NoWorldIdentity.ToString());
    Coordinates->SetObjectField(TEXT("authority"),Authority(Link));
    Cause->SetObjectField(TEXT("identity_link"),Coordinates);
    return true;
}
