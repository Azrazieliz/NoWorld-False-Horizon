#include "World/OGDomainConstructionManagement.h"
#include "Persistence/OGWorldStore.h"
#include "OGSovereigntyJson.h"

bool FOGDomainConstructionManagement::Review(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGDomainConceptConstructionRequest& Request,int64 Tick,
    FOGDomainConstructionReview& Out,FString& Error)
{
    Out={}; Error.Reset(); FOGCanonicalReadStamp Before,After;
    if (!IsInGameThread() || Tick<0 || !Request.RequestId.IsValid() || Store.IsWriteTransactionActive() || !Store.TryGetCanonicalReadStamp(Before))
    { Error=TEXT("The explicit Domain input review requires stable current canonical state."); return false; }
    FOGDomainConstructionReview Candidate;
    if (!FOGDomainManagement::ReviewOperation(Store,Host,Request.ActorId,Request.CoreId,
        Request.OperationId,Request.TargetId,Tick,Candidate.Costs,Error) ||
        !FOGDomainConceptSynthesisService::Review(Store,Host,Request,Tick,Candidate.Construction,Error)) return false;
    // Generic management correctly refuses a constructor without its explicit
    // inputs. Only the actual constructor's independent qualification enables
    // this intent; the ordinary management flag is never promoted to authority.
    Candidate.bMayRequest=Candidate.Construction.bQualified && Candidate.Construction.Power.IsValid() &&
        Candidate.Construction.Power->Definition.Get()!=nullptr && Candidate.Construction.Proof.IsValid();
    if (Candidate.bMayRequest)
    {
        FString Recipe;
        if (!Candidate.Construction.Proof->TryGetStringField(TEXT("recipe_hash"),Recipe) || Recipe.IsEmpty() ||
            !Candidate.Construction.ResultConcept.ConceptId.IsValid())
        { Error=TEXT("The qualified Domain construction has no exact retained recipe identity."); return false; }
        auto Witness=MakeShared<FJsonObject>();
        Witness->SetStringField(TEXT("request_id"),Request.RequestId.ToString());
        Witness->SetObjectField(TEXT("request"),FOGDomainConceptSynthesisService::SerializeRequest(Request));
        Witness->SetStringField(TEXT("operation_state"),Candidate.Costs.Witness);
        Witness->SetStringField(TEXT("recipe"),Recipe);
        Witness->SetStringField(TEXT("result"),Candidate.Construction.ResultConcept.ConceptId.ToString());
        Witness->SetNumberField(TEXT("grade"),Candidate.Construction.ResultConcept.Grade);
        // The compiler's recipe binds full source definitions, exact ordered
        // Concept state and native mechanics, while omitting attempt ID and
        // query clock. The operation witness adds actual balances/Reserve and
        // current Core/target identity. Both are re-read; this is staleness only.
        const FString Json=OGSovereigntyJson::Write(Witness); const FTCHARToUTF8 Bytes(*Json);
        uint8 Digest[20]; FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest);
        Candidate.Witness=BytesToHex(Digest,20).ToLower();
    }
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("The Domain inputs or costs changed during review."); return false; }
    Out=MoveTemp(Candidate); return true;
}

bool FOGDomainConstructionManagement::ReadApplied(IOGWorldStore& Store,
    const FOGDomainConceptConstructionRequest& Request,int64 Tick,bool& Applied,FOGContentId& Result,FString& Error)
{
    Applied=false; Result={}; Error.Reset(); FOGCanonicalReadStamp Before,After;
    if (!IsInGameThread() || Tick<0 || !Request.RequestId.IsValid() || Store.IsWriteTransactionActive() || !Store.TryGetCanonicalReadStamp(Before))
    { Error=TEXT("The construction receipt requires stable canonical identities."); return false; }
    bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Request.RequestId,Found,Event,Error)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> Payload; const TSharedPtr<FJsonObject>* Saved=nullptr;
        const TSharedPtr<FJsonObject>* Proof=nullptr; const TSharedPtr<FJsonObject>* ProofRequest=nullptr;
        FOGEntityId Actor,Core,ProofReceipt; FString Operation,Concept,Schema,ProofConcept; int64 ProofTick=-1;
        if (Event.EventId!=Request.RequestId || Event.EventType!=TEXT("domain_core.operation_resolved") || Event.PrimaryEntity!=Request.CoreId ||
            Event.WorldTick<0 || Event.WorldTick>Tick || !Event.RelatedEntities.Contains(Request.ActorId) ||
            !UOGDefinitionLibrary::ValidateUnambiguousJson(Event.PayloadJson,Error) || !OGSovereigntyJson::Read(Event.PayloadJson,Payload,Error) ||
            !OGSovereigntyJson::Id(Payload,TEXT("ruler_id"),Actor) || Actor!=Request.ActorId ||
            !OGSovereigntyJson::Id(Payload,TEXT("core_id"),Core) || Core!=Request.CoreId ||
            !Payload->TryGetStringField(TEXT("operation_id"),Operation) || FOGContentId(Operation)!=Request.OperationId ||
            !Payload->TryGetObjectField(TEXT("construction_request"),Saved) ||
            !Payload->TryGetStringField(TEXT("result_concept_id"),Concept) || !FOGContentId(Concept).IsValid() ||
            !Payload->TryGetObjectField(TEXT("concept_construction"),Proof) ||
            !(*Proof)->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.domain_concept_construction.v1") ||
            !(*Proof)->TryGetStringField(TEXT("concept_id"),ProofConcept) || ProofConcept!=Concept ||
            !OGSovereigntyJson::Id(*Proof,TEXT("receipt_id"),ProofReceipt) || ProofReceipt!=Request.RequestId ||
            !(*Proof)->HasField(TEXT("world_tick")) || !OGSovereigntyJson::Integer(*Proof,TEXT("world_tick"),ProofTick) ||
            ProofTick<0 || ProofTick!=Event.WorldTick || !(*Proof)->TryGetObjectField(TEXT("request"),ProofRequest))
        { if (Error.IsEmpty()) Error=TEXT("The request identity does not retain this exact construction result."); return false; }
        // ReadInputs parses the saved named arrays using the same canonical
        // grammar. SerializeRequest sorts group names while retaining order.
        FString TargetText; FGuid TargetGuid;
        if (!Payload->TryGetStringField(TEXT("target_id"),TargetText) || !FGuid::Parse(TargetText,TargetGuid))
        { Error=TEXT("The original construction target is unavailable."); return false; }
        const auto MatchesRequest=[&](const TSharedPtr<FJsonObject>& Object)
        {
            FOGDomainConceptConstructionRequest Actual; FString SavedOperation,SavedTarget; FGuid Target;
            if (!OGSovereigntyJson::Id(Object,TEXT("actor_id"),Actual.ActorId) ||
                !OGSovereigntyJson::Id(Object,TEXT("core_id"),Actual.CoreId) ||
                !Object->TryGetStringField(TEXT("operation_id"),SavedOperation) ||
                !Object->TryGetStringField(TEXT("target_id"),SavedTarget) || !FGuid::Parse(SavedTarget,Target) ||
                !Actual.ReadInputs(Object,Error)) return false;
            Actual.OperationId=FOGContentId(SavedOperation); Actual.TargetId=FOGEntityId(Target);
            return OGSovereigntyJson::Write(FOGDomainConceptSynthesisService::SerializeRequest(Actual))==
                OGSovereigntyJson::Write(FOGDomainConceptSynthesisService::SerializeRequest(Request));
        };
        if (FOGEntityId(TargetGuid)!=Request.TargetId || !MatchesRequest(*Saved) || !MatchesRequest(*ProofRequest))
        { if (Error.IsEmpty()) Error=TEXT("The request identity belongs to different ordered Concept inputs."); return false; }
        Result=FOGContentId(Concept); Applied=true;
    }
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Applied=false; Result={}; Error=TEXT("The construction receipt changed during inspection."); return false; }
    return true;
}
