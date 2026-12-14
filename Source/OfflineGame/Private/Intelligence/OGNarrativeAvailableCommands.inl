// Nomination only. A matching selector never supplies eligibility, presence,
// observations or permission to act. The ordinary command preview rechecks
// the whole selector, conditions, subject, costs and current availability.
struct FLocalContacts
{
    TMap<FOGContentId,TArray<FOGEntityId>> ByActor,ByIdentity;
    bool Consider(IOGWorldStore& Store,const FOGEntityId& Candidate,const FOGNarrativeContext& Context,
        const TSet<FName>& RelevantKinds,int64 Tick,FString& Error)
    {
        if (RelevantKinds.IsEmpty() || Candidate==Context.InteractorEntityId || !Candidate.IsValid()) return true;
        FOGWorldPresenceRecord Other; bool Found=false;
        if (!Store.TryReadWorldPresence(Candidate,Found,Other,Error)) return false;
        if (!Found || Other.LocationId!=Context.LocationId ||
            !OGNarrativePlayerControl::PresentAt(Other,Candidate,Tick)) return true;
        FName Kind; FString Raw; int64 Revision=0;
        if (!Store.TryReadEntity(Candidate,Found,Kind,Raw,Revision,Error)) return false;
        if (!Found || !RelevantKinds.Contains(Kind)) return true;
        FObject State; FString Actor;
        if (!Parse(Raw,State,Error)) return false;
        if (State->HasField(TEXT("diagnosticFixture"))) return true;
        if (State->TryGetStringField(TEXT("narrative_actor_id"),Actor) && !Actor.IsEmpty())
            ByActor.FindOrAdd(FOGContentId(Actor)).Add(Candidate);
        if (Kind==TEXT("character_manifestation"))
        {
            FOGCharacterManifestationRecord Copy;
            if (!Store.TryReadCharacterManifestation(Candidate,Found,Copy,Error)) return false;
            if (Found && Copy.ManifestationId==Candidate && Copy.IdentityId.IsValid() &&
                Copy.AcquisitionWorldTick>=0 && Copy.AcquisitionWorldTick<=Tick)
                ByIdentity.FindOrAdd(Copy.IdentityId).Add(Candidate);
        }
        return true;
    }

    const TArray<FOGEntityId>* Find(const FOGNarrativeSubjectRule& Rule) const
    { return Rule.ActorId.IsEmpty()?ByIdentity.Find(Rule.IdentityId):ByActor.Find(Rule.ActorId); }
};

// A large body of already completed or unavailable catalog entries must not
// erase the present conversation. Keep just one bounded window, reclaiming
// room from the largest represented class for a less represented one. In
// each class, retain the first admissible options in the current cause's
// traversal, not the first attempted commands. No ranking or action authority.
struct FAvailableCommands
{
    enum EGroup : int32 { Conversation,Continuing,Offer,GroupCount };
    struct FRow { FObject Body; int64 Bytes=0; };
    TArray<FRow> Rows[GroupCount];
    int32 Count=0;
    int64 Bytes=0;
    bool Complete=true;

    bool HasRoom(EGroup Group,int32 RecordBudget)
    {
        if (Count<RecordBudget) return true;
        Complete=false;
        for (const auto& Bucket:Rows)
            if (Bucket.Num()-Rows[Group].Num()>=2) return true;
        return false;
    }

    void Admit(EGroup Group,const FObject& Body,int32 RecordBudget,int64 ByteBudget)
    {
        const int64 Extent=static_cast<int64>(FTCHARToUTF8(*Encode(Body)).Length())+1;
        if (Extent>ByteBudget || RecordBudget<=0) { Complete=false; return; }
        int32 Keep[GroupCount]; int32 Needed=Count; int64 Cost=Bytes;
        for (int32 I=0;I<GroupCount;++I) Keep[I]=Rows[I].Num();
        while (Needed>=RecordBudget || Extent>ByteBudget-Cost)
        {
            Complete=false;
            int32 Largest=Group;
            for (int32 I=0;I<GroupCount;++I)
                if (Keep[I]>Keep[Largest]) Largest=I;
            // Do not lose an existing class or trade a tie for a tie.
            if (Largest==Group || Keep[Largest]-Keep[Group]<2) return;
            Cost-=Rows[Largest][--Keep[Largest]].Bytes; --Needed;
        }
        for (int32 I=0;I<GroupCount;++I) Rows[I].SetNum(Keep[I],EAllowShrinking::No);
        Rows[Group].Add(FRow{Body,Extent});
        Count=Needed+1; Bytes=Cost+Extent;
    }

    void Publish(FValues& Out,uint32 Start) const
    {
        Out.Reset(Count);
        for (int32 Row=0;Out.Num()<Count;++Row)
            for (int32 Offset=0;Offset<GroupCount;++Offset)
            {
                const auto& Group=Rows[(static_cast<int32>(Start%GroupCount)+Offset)%GroupCount];
                if (Group.IsValidIndex(Row)) Out.Add(MakeShared<FJsonValueObject>(Group[Row].Body));
            }
    }
};
