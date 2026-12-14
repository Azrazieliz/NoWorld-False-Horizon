// Private to OGCharacterKnowledgeExecution.cpp, in namespace OGKnowledge.
// The existing strategic clock remains the sole scheduler. Keep only the head
// and tail on its profile: a burst of distinct observations may arrive before
// that clock can run the first review. Each causal link names a real receipt,
// never a cached copy of the witness's private payload.
class FReviewCauses
{
public:
    FReviewCauses(IOGWorldStore& InStore,const FOGEntityId& InRuntime,const TSharedPtr<FJsonObject>& InProfile,
        int64 InTick,FString& InError)
        : Store(InStore),Runtime(InRuntime),Profile(InProfile),Owner(Id(Profile,TEXT("owner_id"))),Tick(InTick),Error(InError) {}

    bool Append(const FOGEntityId& Cause)
    {
        if (!Open()) return false;
        bool Found=false; TSharedPtr<FJsonObject> Link;
        if (!ReadLink(Cause,Found,Link)) return false;
        if (Found)
        {
            // A retry never appends a receipt a second time.
            if (Link->HasField(TEXT("reviewed_by")))
            {
                FOGWorldEvent Previous; TSharedPtr<FJsonObject> Proof;
                if (!Source(Store,Id(Link,TEXT("reviewed_by")),Tick,Previous,Error) ||
                    Previous.EventType!=TEXT("knowledge.reviewed") || Previous.PrimaryEntity!=Owner ||
                    !Previous.RelatedEntities.Contains(Runtime) || !Parse(Previous.PayloadJson,Proof,Error) ||
                    Id(Proof,TEXT("review_source_event_id"))!=Cause || Id(Proof,TEXT("profile_id"))!=Runtime) return Invalid();
            }
            else if (!Head.IsValid()) return Invalid();
            return true;
        }
        if (Tail.IsValid())
        {
            TSharedPtr<FJsonObject> Last;
            if (!ReadLink(Tail,Found,Last) || !Found || Last->HasField(TEXT("reviewed_by")) ||
                Last->HasField(TEXT("next_source_event_id"))) return Invalid();
            Last->SetStringField(TEXT("next_source_event_id"),Cause.ToString());
            if (!WriteLink(Tail,Last)) return false;
        }
        else Profile->SetStringField(TEXT("review_source_event_id"),Cause.ToString());
        if (!CreateLink(Cause,Tick)) return false;
        Profile->SetStringField(TEXT("review_tail_event_id"),Cause.ToString());
        int64 Sequence=0,Due=-1;
        if (!Integer(Profile,TEXT("sequence"),Sequence,Error) || Sequence<0 || Sequence==MAX_int64 ||
            !Integer(Profile,TEXT("next_due_tick"),Due,Error)) return Invalid();
        Integer(Profile,TEXT("sequence"),Sequence+1);
        Integer(Profile,TEXT("next_due_tick"),Due<0?Tick:FMath::Min(Due,Tick));
        Integer(Profile,TEXT("updated_tick"),Tick);
        return Store.UpsertEntity(Runtime,TEXT("knowledge_runtime"),Tick,Json(Profile),Error);
    }

    bool Begin(FOGWorldEvent& Cause,TSharedPtr<FJsonObject>& Perceived)
    {
        Cause={}; Perceived.Reset();
        if (!Open()) return false;
        if (!Head.IsValid()) return true; // Ordinary authored interval.
        bool Found=false; int64 Created=0,Queued=0; TSharedPtr<FJsonObject> Raw;
        if (!ReadLink(Head,Found,Active) || !Found || Active->HasField(TEXT("reviewed_by")) ||
            !Integer(Profile,TEXT("created_tick"),Created,Error) || !Integer(Active,TEXT("queued_tick"),Queued,Error) ||
            !Source(Store,Head,Queued,Cause,Error) || Cause.WorldTick<Created ||
            !Parse(Cause.PayloadJson,Raw,Error)) return Invalid();
        // Historical receipts can predate today's privacy projection. An
        // inaccessible cause is acknowledged below, never fed to a predicate.
        if (!OGIndividualObservation::Project(Cause,Owner,Raw,Perceived)) Perceived.Reset();
        return true;
    }

    bool Complete(const FOGEntityId& Review,bool& Pending)
    {
        Pending=false;
        if (!Head.IsValid()) return true;
        if (!Active) return Invalid();
        const auto Next=Id(Active,TEXT("next_source_event_id"));
        if (Next.IsValid()!=Active->HasField(TEXT("next_source_event_id")) || Next==Head ||
            (Head==Tail)==Next.IsValid()) return Invalid();
        if (Next.IsValid())
        {
            bool Found=false; TSharedPtr<FJsonObject> Following;
            if (!ReadLink(Next,Found,Following) || !Found || Following->HasField(TEXT("reviewed_by"))) return Invalid();
            Profile->SetStringField(TEXT("review_source_event_id"),Next.ToString());
            Pending=true;
        }
        else
        {
            Profile->RemoveField(TEXT("review_source_event_id"));
            Profile->RemoveField(TEXT("review_tail_event_id"));
        }
        Active->SetStringField(TEXT("reviewed_by"),Review.ToString());
        Active->RemoveField(TEXT("next_source_event_id"));
        return WriteLink(Head,Active);
    }

private:
    bool Open()
    {
        Head=Id(Profile,TEXT("review_source_event_id")); Tail=Id(Profile,TEXT("review_tail_event_id"));
        if (Head.IsValid()!=Profile->HasField(TEXT("review_source_event_id")) ||
            Tail.IsValid()!=Profile->HasField(TEXT("review_tail_event_id")) || (!Head.IsValid() && Tail.IsValid())) return Invalid();
        if (Head.IsValid() && !Tail.IsValid())
        {
            // An older save can have one queued source but no links yet.
            int64 Due=-1; bool Found=false; TSharedPtr<FJsonObject> Old;
            if (!Integer(Profile,TEXT("next_due_tick"),Due,Error) || Due<0 || Due>Tick ||
                !ReadLink(Head,Found,Old) || Found || !CreateLink(Head,Due)) return Invalid();
            Tail=Head; Profile->SetStringField(TEXT("review_tail_event_id"),Tail.ToString());
            if (!Store.UpsertEntity(Runtime,TEXT("knowledge_runtime"),Tick,Json(Profile),Error)) return false;
        }
        return true;
    }

    FOGEntityId Key(const FOGEntityId& Cause) const
    { return Stable(TEXT("knowledge_review_input:")+Runtime.ToString()+TEXT(":")+Cause.ToString()); }

    bool CreateLink(const FOGEntityId& Cause,int64 Queued)
    {
        auto Link=MakeShared<FJsonObject>();
        Link->SetStringField(TEXT("profile_id"),Runtime.ToString()); Link->SetStringField(TEXT("owner_id"),Owner.ToString());
        Link->SetStringField(TEXT("source_event_id"),Cause.ToString()); Integer(Link,TEXT("queued_tick"),Queued);
        return WriteLink(Cause,Link);
    }

    bool WriteLink(const FOGEntityId& Cause,const TSharedPtr<FJsonObject>& Link)
    { return Store.UpsertEntity(Key(Cause),TEXT("knowledge_review_input"),Tick,Json(Link),Error); }

    bool ReadLink(const FOGEntityId& Cause,bool& Found,TSharedPtr<FJsonObject>& Link)
    {
        if (!Read(Store,Key(Cause),TEXT("knowledge_review_input"),Found,Link,Error)) return false;
        int64 Queued=0;
        if (Found && (Id(Link,TEXT("source_event_id"))!=Cause || Id(Link,TEXT("profile_id"))!=Runtime ||
            Id(Link,TEXT("owner_id"))!=Owner || !Integer(Link,TEXT("queued_tick"),Queued,Error) || Queued<0 || Queued>Tick)) return Invalid();
        return true;
    }

    bool Invalid()
    { if (Error.IsEmpty()) Error=TEXT("Knowledge review lost its retained causal order, ownership or chronology."); return false; }

    IOGWorldStore& Store;
    FOGEntityId Runtime;
    TSharedPtr<FJsonObject> Profile;
    FOGEntityId Owner;
    int64 Tick;
    FString& Error;
    FOGEntityId Head,Tail;
    TSharedPtr<FJsonObject> Active;
};
