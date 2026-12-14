#include "Gacha/OGGachaService.h"
#include "Gacha/OGAcquisitionRequest.h"
#include "Gacha/OGSharedGachaBannerDefinition.h"
#include "Gacha/OGRulerGachaAccessService.h"
#include "World/OGSovereigntyJson.h"
#include "Events/OGWorldEvent.h"

using namespace OGSovereigntyJson;

namespace
{
const FName PlanKind=TEXT("acquisition_plan");
FOGEntityId TransitionId(const FOGEntityId& Plan,int64 Generation)
{
    return Generation==1?Plan:StableId(TEXT("gacha_plan_transition"),Plan.ToString()+TEXT(":")+LexToString(Generation));
}
int32 RarityRank(FName Rarity)
{
    const FName Order[]={TEXT("R"),TEXT("SR"),TEXT("SSR"),TEXT("UR"),TEXT("LR"),TEXT("MR")};
    for (int32 I=0;I<UE_ARRAY_COUNT(Order);++I) if (Order[I]==Rarity) return I;
    return INDEX_NONE;
}
bool HasTarget(const FOGAcquisitionPlanRequest& R)
{ return R.TargetIdentityId.IsValid() || R.TargetVersionId.IsValid() || !R.MinimumRarity.IsNone() || R.bRequireFeatured; }
bool Matches(const FOGAcquisitionPlanRequest& R,const FOGGachaPullResult& Result)
{
    return HasTarget(R) && (!R.TargetIdentityId.IsValid() || R.TargetIdentityId==Result.IdentityId) &&
        (!R.TargetVersionId.IsValid() || R.TargetVersionId==Result.VersionId) &&
        (R.MinimumRarity.IsNone() || RarityRank(Result.Rarity)>=RarityRank(R.MinimumRarity)) &&
        (!R.bRequireFeatured || Result.bFeatured);
}
bool MatchesOffer(const FOGAcquisitionPlanRequest& R,const FOGGachaPoolEntry& Entry)
{
    FOGGachaPullResult Candidate;
    Candidate.IdentityId=Entry.IdentityId; Candidate.VersionId=Entry.VersionId;
    Candidate.Rarity=Entry.Rarity; Candidate.bFeatured=Entry.bFeatured;
    return Matches(R,Candidate);
}
TSharedPtr<FJsonObject> RequestJson(const FOGAcquisitionPlanRequest& R)
{
    auto O=MakeShared<FJsonObject>();
    O->SetStringField(TEXT("request_id"),R.RequestId.ToString()); O->SetStringField(TEXT("ruler_id"),R.RulerId.ToString());
    O->SetStringField(TEXT("banner_id"),R.BannerId.ToString()); PutInteger(O,TEXT("maximum_pulls"),R.MaximumPulls);
    PutInteger(O,TEXT("seed"),R.Seed); PutInteger(O,TEXT("matching_results"),R.MatchingResults);
    O->SetStringField(TEXT("target_identity"),R.TargetIdentityId.ToString()); O->SetStringField(TEXT("target_version"),R.TargetVersionId.ToString());
    O->SetStringField(TEXT("minimum_rarity"),R.MinimumRarity.ToString()); O->SetBoolField(TEXT("featured"),R.bRequireFeatured);
    TArray<FOGAcquisitionBudget> Ordered=R.Budgets;
    Ordered.Sort([](const auto& A,const auto& B){return A.ResourceId.ToString()<B.ResourceId.ToString();});
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& B:Ordered)
    { auto V=MakeShared<FJsonObject>(); V->SetStringField(TEXT("resource"),B.ResourceId.ToString()); PutInteger(V,TEXT("limit"),B.MaximumSpend); Rows.Add(MakeShared<FJsonValueObject>(V)); }
    O->SetArrayField(TEXT("budgets"),Rows); return O;
}
bool DecodeRequest(const TSharedPtr<FJsonObject>& O,FOGAcquisitionPlanRequest& R,FString& Error)
{
    R={}; FString Text; const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Id(O,TEXT("request_id"),R.RequestId) || !Id(O,TEXT("ruler_id"),R.RulerId) ||
        !O->TryGetStringField(TEXT("banner_id"),Text)) return false;
    R.BannerId=FOGContentId(Text);
    if (!Integer(O,TEXT("maximum_pulls"),R.MaximumPulls) || !Integer(O,TEXT("seed"),R.Seed) ||
        !Integer(O,TEXT("matching_results"),R.MatchingResults) || !O->TryGetArrayField(TEXT("budgets"),Rows) || !Rows) return false;
    if (!O->TryGetStringField(TEXT("target_identity"),Text)) return false; R.TargetIdentityId=FOGContentId(Text);
    if (!O->TryGetStringField(TEXT("target_version"),Text)) return false; R.TargetVersionId=FOGContentId(Text);
    if (!O->TryGetStringField(TEXT("minimum_rarity"),Text) || Text.Len()>=NAME_SIZE) return false; R.MinimumRarity=FName(*Text);
    if (!O->TryGetBoolField(TEXT("featured"),R.bRequireFeatured)) return false;
    TSet<FOGContentId> Seen;
    for (const auto& Row:*Rows)
    {
        const auto B=Row.IsValid() && Row->Type==EJson::Object?Row->AsObject():nullptr; FOGAcquisitionBudget Budget;
        if (!B || !B->TryGetStringField(TEXT("resource"),Text) || !Integer(B,TEXT("limit"),Budget.MaximumSpend)) return false;
        Budget.ResourceId=FOGContentId(Text);
        if (!Budget.ResourceId.IsValid() || Budget.MaximumSpend<0 || Seen.Contains(Budget.ResourceId)) return false;
        Seen.Add(Budget.ResourceId); R.Budgets.Add(Budget);
    }
    if (!R.BannerId.IsValid() || R.MaximumPulls<1 || R.MatchingResults<1 ||
        (!R.TargetIdentityId.IsEmpty() && !R.TargetIdentityId.IsValid()) ||
        (!R.TargetVersionId.IsEmpty() && !R.TargetVersionId.IsValid()) ||
        (!R.MinimumRarity.IsNone() && RarityRank(R.MinimumRarity)<0))
    { Error=TEXT("The acquisition plan has an invalid quantity, target or budget."); return false; }
    return true;
}
bool DecodeState(const TSharedPtr<FJsonObject>& State,FOGAcquisitionPlanView& V,FString& Error)
{
    V={}; const TSharedPtr<FJsonObject>* R=nullptr; FString Status,Pin; int64 Generation=0,Block=0; bool Floor=false;
    if (!State || !State->TryGetObjectField(TEXT("request"),R) || !R || !*R || !DecodeRequest(*R,V.Request,Error) ||
        !State->TryGetStringField(TEXT("source_pin"),Pin) || Pin.IsEmpty() ||
        !State->HasField(TEXT("completed")) || !State->HasField(TEXT("matched")) || !State->HasField(TEXT("next_seed")) ||
        !State->HasField(TEXT("updated_tick")) || !State->HasField(TEXT("block_completed")) ||
        !Integer(State,TEXT("block_completed"),Block) || !State->TryGetBoolField(TEXT("block_floor_met"),Floor) ||
        !State->TryGetStringField(TEXT("status"),Status) || !Integer(State,TEXT("completed"),V.CompletedPulls) ||
        !Integer(State,TEXT("matched"),V.MatchedResults) || !Integer(State,TEXT("next_seed"),V.NextSeed) ||
        !Integer(State,TEXT("updated_tick"),V.UpdatedWorldTick) || !Integer(State,TEXT("generation"),Generation) ||
        !Id(State,TEXT("last_result"),V.LastResultReceipt,false) || Generation<1 ||
        V.CompletedPulls<0 || V.CompletedPulls>V.Request.MaximumPulls || V.MatchedResults<0 ||
        V.MatchedResults>V.CompletedPulls || V.UpdatedWorldTick<0 || Status.Len()>=NAME_SIZE ||
        Generation<=V.CompletedPulls || Block!=V.CompletedPulls%10 || (Block==0 && Floor) ||
        !Id(State,TEXT("receipt_id"),V.LastTransitionReceipt) || V.LastTransitionReceipt!=TransitionId(V.Request.RequestId,Generation) ||
        V.LastResultReceipt!=FOGAcquisitionRequest::PlanResult(V.Request.RequestId,V.CompletedPulls) ||
        (V.CompletedPulls==0 && V.NextSeed!=V.Request.Seed))
    { if (Error.IsEmpty()) Error=TEXT("The retained acquisition plan is incomplete."); return false; }
    V.Status=FName(*Status);
    V.BlockCompleted=static_cast<int32>(Block); V.bBlockFloorMet=Floor;
    const TSet<FName> Valid={TEXT("active"),TEXT("quantity_reached"),TEXT("target_reached"),TEXT("budget_reached"),
        TEXT("unavailable"),TEXT("cancelled"),TEXT("offer_changed")};
    const bool Reached=HasTarget(V.Request) && V.MatchedResults==V.Request.MatchingResults;
    if (!Valid.Contains(V.Status) || V.MatchedResults>V.Request.MatchingResults ||
        (!HasTarget(V.Request) && V.MatchedResults!=0) ||
        (V.Status==TEXT("target_reached"))!=Reached ||
        (V.Status==TEXT("quantity_reached"))!=(!Reached && V.CompletedPulls==V.Request.MaximumPulls))
    { Error=TEXT("The acquisition plan has an inconsistent stopping condition."); return false; }
    const TSharedPtr<FJsonObject>* Spent=nullptr;
    if (!State->TryGetObjectField(TEXT("spent"),Spent) || !Spent || !*Spent) return false;
    for (const auto& Entry:(*Spent)->Values)
        if (!V.Request.Budgets.ContainsByPredicate([&](const auto& Budget){return Budget.ResourceId.ToString()==Entry.Key;}))
        { Error=TEXT("The plan retained a debit outside the reviewed resources."); return false; }
    for (const auto& B:V.Request.Budgets)
    {
        FOGAcquisitionBudget S; S.ResourceId=B.ResourceId;
        if (!Integer(*Spent,*B.ResourceId.ToString(),S.MaximumSpend) || S.MaximumSpend<0 || S.MaximumSpend>B.MaximumSpend ||
            (V.CompletedPulls==0 && S.MaximumSpend!=0)) return false;
        V.Spent.Add(S);
    }
    return true;
}
bool LoadPlan(IOGWorldStore& Store,const FOGEntityId& Plan,const FOGEntityId& Owner,
    TSharedPtr<FJsonObject>& State,FOGAcquisitionPlanView& V,FString& Error)
{
    bool Found=false;
    if (!Plan.IsValid() || !Owner.IsValid() || !Load(Store,Plan,PlanKind,Found,State,Error) || !Found ||
        !DecodeState(State,V,Error) || V.Request.RequestId!=Plan || V.Request.RulerId!=Owner)
    { if (Error.IsEmpty()) Error=TEXT("This acquisition plan is not available to the current Ruler."); return false; }
    FOGEntityId StoredPlan; FOGWorldEvent Receipt; TSharedPtr<FJsonObject> Payload; FString Saved;
    if (!Store.TryReadWorldEvent(V.LastTransitionReceipt,Found,Receipt,Error) || !Found ||
        Receipt.EventId!=V.LastTransitionReceipt || !Receipt.RelatedEntities.Contains(Plan) ||
        Receipt.PrimaryEntity!=Owner || Receipt.WorldTick!=V.UpdatedWorldTick ||
        (Receipt.EventType!=TEXT("gacha.plan_started") && Receipt.EventType!=TEXT("gacha.plan_progressed") && Receipt.EventType!=TEXT("gacha.plan_changed")) ||
        (Receipt.EventType==TEXT("gacha.plan_started"))!=(Receipt.EventId==Plan) ||
        !Read(Receipt.PayloadJson,Payload,Error) || !Id(Payload,TEXT("plan_id"),StoredPlan) || StoredPlan!=Plan ||
        !Payload->TryGetStringField(TEXT("state_json"),Saved) || !Saved.Equals(Write(State),ESearchCase::CaseSensitive))
    { if (Error.IsEmpty()) Error=TEXT("The acquisition cursor does not match its committed receipt."); return false; }
    // Older Worlds have an immutable state snapshot but no explicit edge
    // references. Where the links exist, never ignore a contradictory one.
    const bool Linked=Payload->HasField(TEXT("previous_transition_id")) || Payload->HasField(TEXT("result_receipt_id"));
    if (Linked)
    {
        int64 Generation=0; FOGEntityId Previous,Result; FOGWorldEvent Prior;
        const bool Progressed=Receipt.EventType==TEXT("gacha.plan_progressed");
        if (!Integer(State,TEXT("generation"),Generation) || Generation<=1 ||
            !Id(Payload,TEXT("previous_transition_id"),Previous) || Previous!=TransitionId(Plan,Generation-1) ||
            !Store.TryReadWorldEvent(Previous,Found,Prior,Error) || !Found || Prior.EventId!=Previous ||
            Prior.PrimaryEntity!=Owner || Prior.WorldTick<0 || Prior.WorldTick>Receipt.WorldTick ||
            !Prior.RelatedEntities.Contains(Plan) ||
            (Prior.EventType!=TEXT("gacha.plan_started") && Prior.EventType!=TEXT("gacha.plan_progressed") &&
                Prior.EventType!=TEXT("gacha.plan_changed")) ||
            (Prior.EventType==TEXT("gacha.plan_started"))!=(Previous==Plan) ||
            Progressed!=Payload->HasField(TEXT("result_receipt_id")) ||
            (Progressed && (!Id(Payload,TEXT("result_receipt_id"),Result) ||
                Result!=V.LastResultReceipt || !Receipt.RelatedEntities.Contains(Result))))
        { if (Error.IsEmpty()) Error=TEXT("The saved plan has a conflicting prior transition or draw receipt."); return false; }
    }
    return true;
}
bool SavePlan(IOGWorldStore& Store,const FOGAcquisitionPlanRequest& R,const TSharedPtr<FJsonObject>& State,
    int64 Tick,FName EventType,FOGAcquisitionPlanView& Out,FString& Error)
{
    int64 Generation=0;
    if (!Integer(State,TEXT("generation"),Generation) || Generation==MAX_int64)
    { Error=TEXT("The acquisition transition counter is unavailable or exhausted."); return false; }
    ++Generation; PutInteger(State,TEXT("generation"),Generation); PutInteger(State,TEXT("updated_tick"),Tick);
    const auto Receipt=TransitionId(R.RequestId,Generation);
    State->SetStringField(TEXT("receipt_id"),Receipt.ToString());
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("plan_id"),R.RequestId.ToString());
    if (Generation>1) Payload->SetStringField(TEXT("previous_transition_id"),TransitionId(R.RequestId,Generation-1).ToString());
    Payload->SetStringField(TEXT("state_json"),Write(State));
    TArray<FOGEntityId> Related={R.RequestId};
    if (EventType==TEXT("gacha.plan_progressed"))
    {
        FOGEntityId Committed;
        if (!Id(State,TEXT("last_result"),Committed)) return false;
        Related.AddUnique(Committed);
        Payload->SetStringField(TEXT("result_receipt_id"),Committed.ToString());
    }
    if (!Save(Store,R.RequestId,PlanKind,Tick,State,Error) ||
        !Emit(Store,Receipt,EventType,R.RulerId,Tick,Payload,Related,Error)) return false;
    return DecodeState(State,Out,Error);
}
FString HashParts(const TArray<FString>& Parts)
{
    FString Material;
    for (const auto& P:Parts) Material+=LexToString(P.Len())+TEXT(":")+P;
    FTCHARToUTF8 Bytes(*Material); uint8 Digest[20]; FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest);
    return BytesToHex(Digest,UE_ARRAY_COUNT(Digest));
}
bool SourcePin(const FOGGachaBannerDefinition& Banner,const FOGDefinitionConsumerLease* Lease,FString& Pin,FString& Error)
{
    FString Text; FOGGachaBannerDefinition::StaticStruct()->ExportText(Text,&Banner,nullptr,nullptr,PPF_None,nullptr);
    TArray<FString> Sources;
    if (Lease)
    {
        TArray<FOGContentPackageRecord> Packages;
        if (!Lease->DescribeClosure(Packages,Error)) return false;
        Sources=Lease->GetDefinitionSources();
        for (const auto& P:Packages) Sources.Add(P.PackageId.ToString()+TEXT(":")+LexToString(P.Version)+TEXT(":")+P.ContentHash);
    }
    Sources.Sort(); Sources.Insert(Text,0); Pin=HashParts(Sources); return true;
}
FString EligiblePoolPin(const FOGGachaBannerDefinition& Banner,const FString& HeroicBindings)
{
    // The source pin already covers the static banner definition and
    // package closure. Availability of Heroic Patterns is instead a fact
    // about this Ruler's actual World and can change between draws.
    TArray<FString> Parts={TEXT("noworld.ordinary-eligible-pool.v1"),Banner.BannerId.ToString(),HeroicBindings};
    for (const auto& Entry:Banner.Entries)
    {
        Parts.Add(Entry.IdentityId.ToString()); Parts.Add(Entry.VersionId.ToString());
        Parts.Add(Entry.HeroicPatternId.ToString()); Parts.Add(Entry.Rarity.ToString().ToLower());
        Parts.Add(LexToString(Entry.Weight)); Parts.Add(LexToString(Entry.bFeatured));
    }
    return HashParts(Parts);
}
int64 BudgetRemaining(const FOGAcquisitionPlanRequest& R,const TArray<FOGAcquisitionBudget>& Spent,const FOGContentId& Id)
{
    const auto* Budget=R.Budgets.FindByPredicate([&](const auto& B){return B.ResourceId==Id;});
    const auto* Used=Spent.FindByPredicate([&](const auto& B){return B.ResourceId==Id;});
    return Budget?Budget->MaximumSpend-(Used?Used->MaximumSpend:0):0;
}
bool HasPayableLimit(const FOGGachaBannerDefinition& Banner,const FOGAcquisitionPlanRequest& R,
    const TArray<FOGAcquisitionBudget>& Spent)
{
    for (const auto& Budget:R.Budgets)
    {
        const int64 Left=BudgetRemaining(R,Spent,Budget.ResourceId);
        if (Budget.ResourceId==Banner.CurrencyId ? Left>=Banner.PullCost :
            (Left>=1 && Banner.CompatibleTicketIds.Contains(Budget.ResourceId))) return true;
    }
    return false;
}
bool SelectPayment(IOGWorldStore& Store,const FOGGachaBannerDefinition& Banner,const FOGAcquisitionPlanRequest& R,
    const TArray<FOGAcquisitionBudget>& Spent,int64 Tick,FOGContentId& Resource,int64& Amount,bool& HasBudget,FString& Error)
{
    Resource={}; Amount=0; HasBudget=false;
    for (const auto& Ticket:Banner.CompatibleTicketIds)
    {
        if (BudgetRemaining(R,Spent,Ticket)<1) continue;
        HasBudget=true; bool Found=false; int64 Balance=0;
        if (!Store.TryReadResourceBalance(R.RulerId,Ticket,Found,Balance,Error,Tick)) return false;
        if (Found && Balance>0) { Resource=Ticket; Amount=1; return true; }
    }
    const auto* CurrencyBudget=R.Budgets.FindByPredicate([&](const auto& B){return B.ResourceId==Banner.CurrencyId;});
    if (CurrencyBudget && BudgetRemaining(R,Spent,Banner.CurrencyId)>=Banner.PullCost)
    {
        HasBudget=true; bool Found=false; int64 Balance=0;
        if (!Store.TryReadResourceBalance(R.RulerId,Banner.CurrencyId,Found,Balance,Error,Tick)) return false;
        if (Banner.PullCost==0 || (Found && Balance>=Banner.PullCost)) { Resource=Banner.CurrencyId; Amount=Banner.PullCost; }
    }
    return true;
}
bool Review(IOGWorldStore& Store,const FOGGachaBannerDefinition& Banner,const FOGAcquisitionPlanRequest& R,
    int64 Tick,const FString& Pin,const FString& PoolPin,FOGAcquisitionPlanPreview& Out,FString& Error,
    const FOGAcquisitionPlanView* Existing=nullptr)
{
    Out={}; Out.Request=R; FOGAcquisitionPlanRequest Checked;
    if (Existing) { Out.ReviewedTransition=Existing->LastTransitionReceipt; Out.CompletedAtReview=Existing->CompletedPulls; }
    if (!DecodeRequest(RequestJson(R),Checked,Error) || Tick<0) return false;
    bool Found=false; FName Kind; FString OwnerState; int64 Revision=0;
    if (!Store.TryReadEntity(R.RulerId,Found,Kind,OwnerState,Revision,Error)) return false;
    if (!Found || OwnerState.Contains(TEXT("\"diagnosticFixture\"")) ||
        (Kind!=TEXT("ruler") && Kind!=TEXT("character_manifestation") && Kind!=TEXT("npc")))
    { Error=TEXT("Acquisition requires the actual canonical Ruler."); return false; }
    if (Kind==TEXT("character_manifestation"))
    {
        FOGCharacterManifestationRecord Sovereign;
        if (!Store.TryReadCharacterManifestation(R.RulerId,Found,Sovereign,Error)) return false;
        if (!Found || !Sovereign.IsLiveLifecycle() || Sovereign.AcquisitionWorldTick>Tick)
        { Error=TEXT("This acquisition owner is not a current living Ruler."); return false; }
    }
    bool Access=false;
    if (!FOGRulerGachaAccessService(Store).CanUseGacha(R.RulerId,Tick,Access,Error)) return false;
    if (!Access) { Out.MissingRequirements.Add(TEXT("Acquisition access is not available.")); return true; }
    const bool TargetInPool=!HasTarget(R) || Banner.Entries.ContainsByPredicate([&](const auto& Entry)
    { return MatchesOffer(R,Entry); });
    if (!TargetInPool) Out.MissingRequirements.Add(TEXT("The selected target is not currently offered by this banner."));
    const int32 Block=Existing?Existing->BlockCompleted:0;
    const bool FloorMet=Existing && Existing->bBlockFloorMet;
    Out.TopRarity=Banner.TopRarity; Out.FloorRarity=Banner.TenPullFloorRarity;
    Out.bNextDrawUsesFloor=Block==9 && !FloorMet;
    if (R.MaximumPulls>=10-Block && !Banner.Entries.ContainsByPredicate([&](const auto& Entry)
        { return RarityRank(Entry.Rarity)>=RarityRank(Banner.TenPullFloorRarity); }))
        Out.MissingRequirements.Add(TEXT("The offered entries cannot honor this banner's ten-draw floor."));
    TArray<FString> Witness={Write(RequestJson(R)),Pin,PoolPin,OwnerState,LexToString(Revision)};
    if (Existing)
    {
        Witness.Add(Out.ReviewedTransition.ToString()); Witness.Add(LexToString(Out.CompletedAtReview));
        Witness.Add(LexToString(Block)); Witness.Add(LexToString(FloorMet));
    }
    int64 Affordable=0;
    for (const auto& Budget:Checked.Budgets)
    {
        if (Budget.ResourceId!=Banner.CurrencyId && !Banner.CompatibleTicketIds.Contains(Budget.ResourceId))
        { Error=TEXT("Bulk plans use compatible ordinary tickets and currency; special tickets retain their separate authored draw."); return false; }
        int64 Balance=0;
        if (!Store.TryReadResourceBalance(R.RulerId,Budget.ResourceId,Found,Balance,Error,Tick)) return false;
        if (!Found) Balance=0;
        if (Balance<0) { Error=TEXT("This acquisition resource has an invalid balance."); return false; }
        const int64 Available=FMath::Min(Budget.MaximumSpend,Balance);
        FOGAcquisitionBudget Row; Row.ResourceId=Budget.ResourceId; Row.MaximumSpend=Balance; Out.Available.Add(Row);
        const int64 Quantity=Budget.ResourceId==Banner.CurrencyId?(Banner.PullCost==0?R.MaximumPulls:Available/Banner.PullCost):Available;
        Affordable+=FMath::Min(Quantity,R.MaximumPulls-Affordable);
        Witness.Add(Budget.ResourceId.ToString()); Witness.Add(LexToString(Balance));
    }
    Out.AffordablePulls=Affordable;
    bool HasBudget=false;
    if (!SelectPayment(Store,Banner,R,{},Tick,Out.NextPaymentResource,Out.NextPaymentAmount,HasBudget,Error)) return false;
    if (!Out.NextPaymentResource.IsValid()) Out.MissingRequirements.Add(HasBudget?
        TEXT("No selected draw resource is currently available."):TEXT("The selected budget cannot pay for another draw."));
    auto& Pity=Out.Pity;
    if (!Store.TryReadGachaState(R.RulerId,Banner.PityCategory,Found,Pity,Error)) return false;
    if (!Found) { Pity.RulerId=R.RulerId; Pity.PityCategory=Banner.PityCategory; }
    if (Pity.RulerId!=R.RulerId || Pity.PityCategory!=Banner.PityCategory || Pity.UpdatedWorldTick<0 ||
        Pity.UpdatedWorldTick>Tick || Pity.TotalPulls<0 || Pity.TotalPulls==MAX_int64)
    { Error=TEXT("This plan cannot continue from the current shared pity position."); return false; }
    if (!FOGGachaService::CalculateOrdinaryRates(Banner,Pity,Out.NextDrawRates,Error,Out.bNextDrawUsesFloor)) return false;
    for (const auto& Row:Out.NextDrawRates)
        if (MatchesOffer(R,Row.Entry)) Out.NextTargetProbability+=Row.Probability;
    Witness.Add(LexToString(Found)); Witness.Add(LexToString(Pity.TotalPulls)); Witness.Add(LexToString(Pity.PullsSinceTopRarity));
    Witness.Add(LexToString(Pity.bFeaturedGuarantee)); Witness.Add(LexToString(Pity.UpdatedWorldTick));
    Out.bCanStart=Out.MissingRequirements.IsEmpty();
    if (Out.bCanStart) Out.ConfirmationToken=HashParts(Witness);
    return true;
}
}

bool FOGGachaService::PreviewPlan(const FOGAcquisitionPlanRequest& R,int64 Tick,FOGAcquisitionPlanPreview& Out,FString& Error) const
{
    Out={}; Error.Reset();
    if (Store.IsWriteTransactionActive()) { Error=TEXT("Review acquisition outside another command."); return false; }
    TArray<FOGGachaBannerDefinition> Banners;
    if (!FOGInstalledGachaBannerLibrary::Collect(Tick,Banners,Error,nullptr,PackageHost)) return false;
    const auto* Source=Banners.FindByPredicate([&](const auto& B){return B.BannerId==R.BannerId;});
    if (!Source) { Error=TEXT("The selected banner is not currently available."); return false; }
    TUniquePtr<FOGDefinitionConsumerLease> Lease; FString Pin;
    if (!FOGInstalledGachaBannerLibrary::AcquireDrawSource(*Source,Tick,PackageHost,Lease,Error) || !SourcePin(*Source,Lease.Get(),Pin,Error)) return false;
    FOGGachaBannerDefinition Eligible;
    FString Bindings;
    if (!ResolveEligibleBanner(*Source,R.RulerId,Tick,Eligible,Error,nullptr,&Bindings)) return false;
    return Review(Store,Eligible,R,Tick,Pin,EligiblePoolPin(Eligible,Bindings),Out,Error);
}

bool FOGGachaService::StartPlan(const FOGAcquisitionPlanRequest& R,int64 Tick,const FString& Token,FOGAcquisitionPlanView& Out,FString& Error)
{
    Out={}; Error.Reset();
    if (Store.IsWriteTransactionActive() || Token.IsEmpty() || !R.RequestId.IsValid())
    { Error=TEXT("Review this acquisition plan before confirming it."); return false; }
    FTransaction Transaction(Store,Error); if (!Transaction) return false;
    bool Exists=false; TSharedPtr<FJsonObject> State;
    if (!Load(Store,R.RequestId,PlanKind,Exists,State,Error)) return false;
    if (Exists)
    {
        if (!LoadPlan(Store,R.RequestId,R.RulerId,State,Out,Error) ||
            !Write(RequestJson(Out.Request)).Equals(Write(RequestJson(R)),ESearchCase::CaseSensitive) ||
            Out.UpdatedWorldTick>Tick)
        { if (Error.IsEmpty()) Error=TEXT("This acquisition request already belongs to a different plan."); return false; }
        return Transaction.Commit();
    }
    TArray<FOGGachaBannerDefinition> Banners; TMap<FOGContentId,TUniquePtr<FOGDefinitionConsumerLease>> Sources;
    if (!FOGInstalledGachaBannerLibrary::CollectForAction(Store,Tick,Banners,Error,PackageHost,Sources)) return false;
    const auto* Source=Banners.FindByPredicate([&](const auto& B){return B.BannerId==R.BannerId;});
    if (!Source) { Error=TEXT("The selected banner is no longer available."); return false; }
    FString Pin; const auto* Lease=Sources.Find(R.BannerId);
    if (!SourcePin(*Source,Lease?Lease->Get():nullptr,Pin,Error)) return false;
    FOGGachaBannerDefinition Eligible; FOGAcquisitionPlanPreview ReviewResult;
    FString Bindings;
    if (!ResolveEligibleBanner(*Source,R.RulerId,Tick,Eligible,Error,nullptr,&Bindings)) return false;
    const FString PoolPin=EligiblePoolPin(Eligible,Bindings);
    if (!Review(Store,Eligible,R,Tick,Pin,PoolPin,ReviewResult,Error)) return false;
    if (!ReviewResult.bCanStart || !ReviewResult.ConfirmationToken.Equals(Token,ESearchCase::CaseSensitive))
    { Error=TEXT("The acquisition offer or resources changed. Review the current plan again."); return false; }
    State->SetObjectField(TEXT("request"),RequestJson(R)); State->SetStringField(TEXT("source_pin"),Pin);
    State->SetStringField(TEXT("eligible_pool_pin"),PoolPin);
    State->SetStringField(TEXT("status"),TEXT("active")); PutInteger(State,TEXT("completed"),0); PutInteger(State,TEXT("matched"),0);
    PutInteger(State,TEXT("next_seed"),R.Seed); PutInteger(State,TEXT("block_completed"),0);
    State->SetBoolField(TEXT("block_floor_met"),false); State->SetObjectField(TEXT("spent"),MakeShared<FJsonObject>());
    if (!SavePlan(Store,R,State,Tick,TEXT("gacha.plan_started"),Out,Error)) return false;
    return Transaction.Commit();
}

bool FOGGachaService::ReadPlan(const FOGEntityId& Plan,const FOGEntityId& Ruler,FOGAcquisitionPlanView& Out,FString& Error) const
{
    TSharedPtr<FJsonObject> State;
    if (!LoadPlan(Store,Plan,Ruler,State,Out,Error)) return false;
    FOGGachaPullResult Last;
    return !Out.CompletedPulls || ReadCommittedPlanDraw(Out,Out.CompletedPulls,Last,Error);
}

bool FOGGachaService::ReadCommittedPlanDraw(const FOGAcquisitionPlanView& View,int64 Ordinal,
    FOGGachaPullResult& Out,FString& Error,bool* FromHeroic) const
{
    if (FromHeroic) *FromHeroic=false;
    Out={}; const auto& R=View.Request;
    const auto Receipt=FOGAcquisitionRequest::PlanResult(R.RequestId,Ordinal);
    bool Found=false;
    TArray<FOGGachaPullResult> Results; TSet<FOGEntityId> Heroic;
    if (Ordinal<1 || Ordinal>View.CompletedPulls || !Receipt.IsValid() ||
        !FOGAcquisitionRequest::Read(Store,Receipt,R.RulerId,Found,Results,Error,{},{},R.RequestId,Ordinal,
            FromHeroic?&Heroic:nullptr) ||
        !Found || Results.Num()!=1)
    { if (Error.IsEmpty()) Error=TEXT("This acquisition position has no retained result."); return false; }
    const auto& Draw=Results[0];
    const auto* Debit=View.Spent.FindByPredicate([&](const auto& Row){return Row.ResourceId==Draw.PaymentResourceId;});
    if (!Debit || Draw.BannerId!=R.BannerId || Draw.PaymentBatchId.IsValid() || !Draw.bAdvancedBannerPity ||
        (Draw.bUsedTicket && Draw.PaymentAmount!=1) || Draw.PaymentAmount>Debit->MaximumSpend ||
        Draw.UpdatedState.UpdatedWorldTick>View.UpdatedWorldTick ||
        (Ordinal==1 && Draw.Seed!=R.Seed) ||
        (Ordinal==View.CompletedPulls && (Receipt!=View.LastResultReceipt ||
            NextAcquisitionSeed(Draw.Seed,Draw.RngDrawCount)!=View.NextSeed ||
            (View.Status==TEXT("target_reached") && !Matches(R,Draw)))))
    { Error=TEXT("The retained draw is inconsistent with the confirmed acquisition, payment or continuation."); return false; }
    if (FromHeroic) *FromHeroic=Heroic.Contains(Draw.ManifestationId);
    Out=MoveTemp(Results[0]); return true;
}

bool FOGGachaService::ReadPlanResults(const FOGEntityId& Plan,const FOGEntityId& Ruler,int64 Tick,int64 ThroughOrdinal,
    int32 Limit,FOGAcquisitionResultPage& Out,FString& Error) const
{
    // This is a read, not an AdvancePlan retry. It never pumps the clock,
    // acquires a live draw source, opens an RNG or writes a plan transition.
    Out={}; Error.Reset();
    FOGCanonicalReadStamp Begin,End; TSharedPtr<FJsonObject> State; FOGAcquisitionPlanView View;
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || ThroughOrdinal<0 || Limit<1 ||
        !Store.TryGetCanonicalReadStamp(Begin) || !LoadPlan(Store,Plan,Ruler,State,View,Error) ||
        View.UpdatedWorldTick>Tick || ThroughOrdinal>View.CompletedPulls)
    { if (Error.IsEmpty()) Error=TEXT("Reopen the saved plan to read its current history."); return false; }
    FOGAcquisitionResultPage Page;
    Page.Plan=Plan; Page.CompletedAtRead=View.CompletedPulls;
    Page.NewestOrdinal=ThroughOrdinal?ThroughOrdinal:View.CompletedPulls;
    int64 Cursor=Page.NewestOrdinal;
    // Verify one overlap at a page boundary. An intervening ordinary draw
    // on another plan can change shared pity, but never this seed sequence.
    FOGGachaPullResult Following;
    if (Cursor<View.CompletedPulls && !ReadCommittedPlanDraw(View,Cursor+1,Following,Error)) return false;
    while (Cursor>0 && Page.Results.Num()<Limit)
    {
        FOGGachaPullResult Draw; bool Heroic=false;
        if (!ReadCommittedPlanDraw(View,Cursor,Draw,Error,&Heroic)) return false;
        if (Heroic) Page.HeroicCopies.Add(Draw.ManifestationId);
        if (Cursor<View.CompletedPulls)
        {
            const auto& Newer=Page.Results.IsEmpty()?Following:Page.Results.Last();
            if (NextAcquisitionSeed(Draw.Seed,Draw.RngDrawCount)!=Newer.Seed ||
                Newer.UpdatedState.UpdatedWorldTick<Draw.UpdatedState.UpdatedWorldTick ||
                Newer.UpdatedState.PityCategory!=Draw.UpdatedState.PityCategory ||
                Newer.UpdatedState.TotalPulls<=Draw.UpdatedState.TotalPulls)
            { Error=TEXT("The saved acquisition page does not match the retained draw sequence."); return false; }
        }
        Page.Results.Add(MoveTemp(Draw)); --Cursor;
    }
    if (!Store.TryGetCanonicalReadStamp(End) || Begin!=End)
    { Error=TEXT("Your saved acquisition history changed while it was open."); return false; }
    Page.NextOlderOrdinal=Cursor; Out=MoveTemp(Page); return true;
}

bool FOGGachaService::ListPlans(const FOGEntityId& Ruler,TArray<FOGAcquisitionPlanView>& Out,FString& Error) const
{
    Out.Reset(); TArray<FOGEntityId> Ids;
    if (!Store.ListEntityIdsByKind(PlanKind,Ids,Error)) return false;
    for (const auto& Id:Ids)
    {
        bool Found=false; TSharedPtr<FJsonObject> State; FOGAcquisitionPlanView View;
        if (!Load(Store,Id,PlanKind,Found,State,Error) || !Found || !DecodeState(State,View,Error)) return false;
        if (View.Request.RulerId!=Ruler) continue;
        if (!ReadPlan(Id,Ruler,View,Error)) return false;
        Out.Add(MoveTemp(View));
    }
    Out.Sort([](const auto& A,const auto& B){return A.UpdatedWorldTick!=B.UpdatedWorldTick?A.UpdatedWorldTick>B.UpdatedWorldTick:
        A.Request.RequestId.ToString()<B.Request.RequestId.ToString();}); return true;
}

bool FOGGachaService::AdvancePlan(const FOGEntityId& Plan,const FOGEntityId& Ruler,int64 Tick,int64 Expected,
    FOGAcquisitionPlanView& Out,TArray<FOGGachaPullResult>& Results,FString& Error)
{
    Results.Reset(); Out={}; Error.Reset();
    if (Store.IsWriteTransactionActive() || Tick<0 || Expected<0 || Expected==MAX_int64)
    { Error=TEXT("Acquisition continuation needs its own canonical command and exact progress cursor."); return false; }
    FTransaction Transaction(Store,Error); if (!Transaction) return false;
    TSharedPtr<FJsonObject> State;
    if (!LoadPlan(Store,Plan,Ruler,State,Out,Error)) return false;
    if (Tick<Out.UpdatedWorldTick)
    { Error=TEXT("Acquisition cannot read a result from a later World tick."); return false; }
    const auto ResultReceipt=FOGAcquisitionRequest::PlanResult(Plan,Expected+1);
    if (Expected<Out.CompletedPulls)
    {
        FOGGachaPullResult Draw;
        if (!ReadCommittedPlanDraw(Out,Expected+1,Draw,Error) || !Transaction.Commit()) return false;
        Results.Add(MoveTemp(Draw)); return true;
    }
    if (Expected!=Out.CompletedPulls)
    { Error=TEXT("The acquisition progress changed. Recover its latest committed position."); return false; }
    if (!Out.CanAdvance()) return Transaction.Commit();
    FOGGachaPullResult Previous;
    if (Expected>0 && !ReadCommittedPlanDraw(Out,Expected,Previous,Error)) return false;
    const auto R=Out.Request;
    auto Stop=[&](const TCHAR* Status)
    {
        FOGAcquisitionPlanView Saved;
        State->SetStringField(TEXT("status"),Status);
        if (!SavePlan(Store,R,State,Tick,TEXT("gacha.plan_changed"),Saved,Error) || !Transaction.Commit()) return false;
        Out=MoveTemp(Saved); return true;
    };
    if (Out.CompletedPulls>=R.MaximumPulls) return Stop(TEXT("quantity_reached"));
    if (HasTarget(R) && Out.MatchedResults>=R.MatchingResults) return Stop(TEXT("target_reached"));
    TArray<FOGGachaBannerDefinition> Banners; TMap<FOGContentId,TUniquePtr<FOGDefinitionConsumerLease>> Sources;
    if (!FOGInstalledGachaBannerLibrary::CollectForAction(Store,Tick,Banners,Error,PackageHost,Sources)) return false;
    const auto* Source=Banners.FindByPredicate([&](const auto& B){return B.BannerId==R.BannerId;});
    if (!Source) return Stop(TEXT("unavailable"));
    FString Pin,OriginalPin; const auto* Lease=Sources.Find(R.BannerId);
    if (!SourcePin(*Source,Lease?Lease->Get():nullptr,Pin,Error) || !State->TryGetStringField(TEXT("source_pin"),OriginalPin)) return false;
    if (!Pin.Equals(OriginalPin,ESearchCase::CaseSensitive)) return Stop(TEXT("unavailable"));
    if (!HasPayableLimit(*Source,R,Out.Spent)) return Stop(TEXT("budget_reached"));
    bool Access=false;
    if (!FOGRulerGachaAccessService(Store).CanUseGacha(Ruler,Tick,Access,Error)) return false;
    if (!Access) return Stop(TEXT("unavailable"));
    FOGGachaBannerDefinition Banner;
    bool IneligiblePool=false; FString Bindings;
    if (!ResolveEligibleBanner(*Source,Ruler,Tick,Banner,Error,&IneligiblePool,&Bindings))
    {
        if (!IneligiblePool) return false;
        Error.Reset(); return Stop(TEXT("unavailable"));
    }
    const FString CurrentPool=EligiblePoolPin(Banner,Bindings);
    FString OfferedPool;
    if (!State->TryGetStringField(TEXT("eligible_pool_pin"),OfferedPool))
    {
        // A pre-upgrade plan can prove its original pool from the same
        // static source only when no ordinary entry was ever conditional.
        if (State->HasField(TEXT("eligible_pool_pin")) || Source->Entries.ContainsByPredicate(
            [](const auto& Entry){return Entry.HeroicPatternId.IsValid();})) return Stop(TEXT("offer_changed"));
        OfferedPool=CurrentPool;
        State->SetStringField(TEXT("eligible_pool_pin"),CurrentPool);
    }
    if (!CurrentPool.Equals(OfferedPool,ESearchCase::CaseSensitive) ||
        (HasTarget(R) && !Banner.Entries.ContainsByPredicate([&](const auto& Entry){return MatchesOffer(R,Entry);})))
        return Stop(TEXT("offer_changed"));
    FOGContentId Payment; int64 Amount=0; bool HasBudget=false;
    if (!SelectPayment(Store,Banner,R,Out.Spent,Tick,Payment,Amount,HasBudget,Error)) return false;
    if (!Payment.IsValid()) return Stop(HasBudget?TEXT("unavailable"):TEXT("budget_reached"));
    int64 BlockCompleted=Out.BlockCompleted; bool FloorMet=Out.bBlockFloorMet;
    FName Replacement;
    // A logical ten-draw group is conserved across interruption. Stopping early
    // never grants its unperformed final draw or fabricates a floor reward.
    const bool FullBlock=R.MaximumPulls-(Out.CompletedPulls-BlockCompleted)>=10;
    if (FullBlock && BlockCompleted==9 && !FloorMet && !ResolveTenPullReplacementRarity(Banner,Replacement,Error)) return false;
    FOGGachaPullResult Result;
    if (!PullInternal(Banner,Ruler,Tick,Out.NextSeed,Result,Error,false,Replacement,{}, {},false,false,nullptr,Payment,&Bindings)) return false;
    if (Result.PaymentResourceId!=Payment || Result.PaymentAmount!=Amount)
    { Error=TEXT("The acquisition payment differed from the retained budget authorization."); return false; }
    if (Expected>0 && (Previous.UpdatedState.PityCategory!=Result.UpdatedState.PityCategory ||
        Result.UpdatedState.TotalPulls<=Previous.UpdatedState.TotalPulls))
    { Error=TEXT("The shared pity history does not continue from the last saved acquisition."); return false; }
    if (!FOGAcquisitionRequest::Commit(Store,ResultReceipt,Ruler,R.BannerId,Tick,{Result},Error,{},{},Plan,Expected+1)) return false;
    auto Spent=Child(State,TEXT("spent")); int64 AlreadySpent=0;
    if (!Integer(Spent,*Payment.ToString(),AlreadySpent) || AlreadySpent>MAX_int64-Amount) return false;
    PutInteger(Spent,*Payment.ToString(),AlreadySpent+Amount);
    const int64 Completed=Out.CompletedPulls+1,Matched=Out.MatchedResults+(Matches(R,Result)?1:0);
    PutInteger(State,TEXT("completed"),Completed); PutInteger(State,TEXT("matched"),Matched);
    PutInteger(State,TEXT("next_seed"),NextAcquisitionSeed(Out.NextSeed,Result.RngDrawCount));
    FloorMet|=RarityRank(Result.Rarity)>=RarityRank(Banner.TenPullFloorRarity);
    ++BlockCompleted; if (BlockCompleted==10) { BlockCompleted=0; FloorMet=false; }
    PutInteger(State,TEXT("block_completed"),BlockCompleted); State->SetBoolField(TEXT("block_floor_met"),FloorMet);
    State->SetStringField(TEXT("last_result"),ResultReceipt.ToString());
    if (HasTarget(R) && Matched>=R.MatchingResults) State->SetStringField(TEXT("status"),TEXT("target_reached"));
    else if (Completed>=R.MaximumPulls) State->SetStringField(TEXT("status"),TEXT("quantity_reached"));
    else
    {
        // A final authorized debit ends the plan in that same transaction,
        // even when the owner closes or backgrounds before the next tick.
        // A temporarily low balance is different: its unused limit survives.
        auto Updated=Out.Spent;
        auto* Used=Updated.FindByPredicate([&](const auto& Budget){return Budget.ResourceId==Payment;});
        if (!Used || Used->MaximumSpend!=AlreadySpent)
        { Error=TEXT("The saved payment did not match its approved spending line."); return false; }
        Used->MaximumSpend+=Amount;
        if (!HasPayableLimit(Banner,R,Updated)) State->SetStringField(TEXT("status"),TEXT("budget_reached"));
    }
    FOGAcquisitionPlanView Saved;
    if (!SavePlan(Store,R,State,Tick,TEXT("gacha.plan_progressed"),Saved,Error) || !Transaction.Commit()) return false;
    Out=MoveTemp(Saved); Results.Add(MoveTemp(Result)); return true;
}

bool FOGGachaService::CancelPlan(const FOGEntityId& Plan,const FOGEntityId& Ruler,int64 Tick,FOGAcquisitionPlanView& Out,FString& Error)
{
    if (Store.IsWriteTransactionActive()) { Error=TEXT("Cancel acquisition outside another command."); return false; }
    FTransaction Transaction(Store,Error); if (!Transaction) return false;
    TSharedPtr<FJsonObject> State;
    if (!LoadPlan(Store,Plan,Ruler,State,Out,Error) || Tick<Out.UpdatedWorldTick) return false;
    if (Out.Status==TEXT("quantity_reached") || Out.Status==TEXT("target_reached") || Out.Status==TEXT("cancelled")) return Transaction.Commit();
    State->SetStringField(TEXT("status"),TEXT("cancelled"));
    return SavePlan(Store,Out.Request,State,Tick,TEXT("gacha.plan_changed"),Out,Error) && Transaction.Commit();
}

bool FOGGachaService::ReviewContinuationOffer(const FOGAcquisitionPlanView& View,int64 Tick,const FString& OriginalPin,
    FOGAcquisitionPlanPreview& Out,FString& EligiblePin,FString& Error) const
{
    Out={}; EligiblePin.Reset();
    if (!View.NeedsOfferReview() || Tick<View.UpdatedWorldTick || OriginalPin.IsEmpty())
    { Error=TEXT("The saved acquisition is not awaiting this offer review."); return false; }
    TArray<FOGGachaBannerDefinition> Banners;
    TMap<FOGContentId,TUniquePtr<FOGDefinitionConsumerLease>> Leases;
    TUniquePtr<FOGDefinitionConsumerLease> PreviewLease;
    if (Store.IsWriteTransactionActive())
    {
        if (!FOGInstalledGachaBannerLibrary::CollectForAction(Store,Tick,Banners,Error,PackageHost,Leases)) return false;
    }
    else if (!FOGInstalledGachaBannerLibrary::Collect(Tick,Banners,Error,nullptr,PackageHost)) return false;
    const auto& R=View.Request;
    const auto* Source=Banners.FindByPredicate([&](const auto& Entry){return Entry.BannerId==R.BannerId;});
    if (!Source) { Error=TEXT("The original banner is not currently offered."); return false; }
    if (!Store.IsWriteTransactionActive() &&
        !FOGInstalledGachaBannerLibrary::AcquireDrawSource(*Source,Tick,PackageHost,PreviewLease,Error)) return false;
    const auto* Current=Leases.Find(R.BannerId);
    FString Pin;
    if (!SourcePin(*Source,Current?Current->Get():PreviewLease.Get(),Pin,Error)) return false;
    if (!Pin.Equals(OriginalPin,ESearchCase::CaseSensitive))
    { Error=TEXT("The original banner terms have changed. This plan cannot substitute another offer."); return false; }
    FOGGachaBannerDefinition Eligible;
    FString Bindings;
    if (!ResolveEligibleBanner(*Source,R.RulerId,Tick,Eligible,Error,nullptr,&Bindings)) return false;
    FOGAcquisitionPlanRequest Remaining=R;
    Remaining.MaximumPulls-=View.CompletedPulls;
    if (HasTarget(R)) Remaining.MatchingResults-=View.MatchedResults;
    Remaining.Seed=View.NextSeed;
    for (auto& Budget:Remaining.Budgets) Budget.MaximumSpend=BudgetRemaining(R,View.Spent,Budget.ResourceId);
    EligiblePin=EligiblePoolPin(Eligible,Bindings);
    return Review(Store,Eligible,Remaining,Tick,Pin,EligiblePin,Out,Error,&View);
}

bool FOGGachaService::PreviewContinuation(const FOGEntityId& Plan,const FOGEntityId& Ruler,int64 Tick,
    FOGAcquisitionPlanPreview& Out,FString& Error) const
{
    Out={}; Error.Reset();
    TSharedPtr<FJsonObject> State; FOGAcquisitionPlanView View; FString Pin,EligiblePin;
    FOGCanonicalReadStamp Begin,End; FOGAcquisitionPlanPreview Prepared;
    if (Store.IsWriteTransactionActive() || !Store.TryGetCanonicalReadStamp(Begin) ||
        !LoadPlan(Store,Plan,Ruler,State,View,Error) || !State->TryGetStringField(TEXT("source_pin"),Pin) ||
        !ReviewContinuationOffer(View,Tick,Pin,Prepared,EligiblePin,Error) ||
        !Store.TryGetCanonicalReadStamp(End) || Begin!=End)
    { if (Error.IsEmpty()) Error=TEXT("The acquisition offer changed. Review the saved plan again."); return false; }
    Out=MoveTemp(Prepared); return true;
}

bool FOGGachaService::ResumePlan(const FOGEntityId& Plan,const FOGEntityId& Ruler,int64 Tick,
    FOGAcquisitionPlanView& Out,FString& Error,const FString& ReviewedContinuation)
{
    if (Store.IsWriteTransactionActive()) { Error=TEXT("Resume acquisition outside another command."); return false; }
    FTransaction Transaction(Store,Error); if (!Transaction) return false;
    TSharedPtr<FJsonObject> State;
    if (!LoadPlan(Store,Plan,Ruler,State,Out,Error) || Tick<Out.UpdatedWorldTick) return false;
    if (Out.NeedsOfferReview())
    {
        FOGAcquisitionPlanPreview Current; FString Pin,EligiblePin;
        if (ReviewedContinuation.IsEmpty() || !State->TryGetStringField(TEXT("source_pin"),Pin) ||
            !ReviewContinuationOffer(Out,Tick,Pin,Current,EligiblePin,Error) || !Current.bCanStart ||
            !Current.ConfirmationToken.Equals(ReviewedContinuation,ESearchCase::CaseSensitive))
        { if (Error.IsEmpty()) Error=TEXT("Review the current eligible entries and remaining limits before continuing."); return false; }
        // Never replace request, original source, cursor, seed, floor group
        // or already spent rows. This transition itself authorizes no debit.
        State->SetStringField(TEXT("eligible_pool_pin"),EligiblePin);
        State->SetStringField(TEXT("reviewed_transition_id"),Out.LastTransitionReceipt.ToString());
        State->SetStringField(TEXT("continuation_review"),ReviewedContinuation);
    }
    else
    {
        if (!ReviewedContinuation.IsEmpty())
        { Error=TEXT("The plan already moved beyond this offer review."); return false; }
        if (Out.CanAdvance()) return Transaction.Commit();
        if (Out.Status!=TEXT("unavailable")) { Error=TEXT("This acquisition plan has reached its stopping condition."); return false; }
    }
    // The following AdvancePlan rechecks exact source, budget, access and owner.
    // Resuming cannot change the approved request or replace its banner revision.
    State->SetStringField(TEXT("status"),TEXT("active"));
    return SavePlan(Store,Out.Request,State,Tick,TEXT("gacha.plan_changed"),Out,Error) && Transaction.Commit();
}
