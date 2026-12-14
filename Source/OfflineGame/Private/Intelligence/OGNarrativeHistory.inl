// Private to OGNarrativeAuthorshipService. No global memory cache: read an
// address or one state at a time; retain actual bodies only inside this
// caller's projection budget. Ranking an unrelated record is not a statement
// about the order the fiction occurred.
namespace OGNarrativeHistory
{
struct FRetained { FOGEntityId Entity; FObject State; int64 Tick=0; };
struct FAddress { FOGEntityId Entity; int64 Tick=0; bool Local=false; };
inline bool Better(const FAddress& A,const FAddress& B)
{
    if (A.Local!=B.Local) return A.Local;
    if (A.Tick!=B.Tick) return A.Tick>B.Tick;
    return A.Entity.ToString()<B.Entity.ToString();
}

// A keyset pass for primary/ambient nominations and directed, breadth-first
// lookups for the selected premises. In particular a distant cited ancestor
// is never forced to compete with the newest unrelated background records.
template<typename FRead,typename FPrimary>
bool Select(IOGWorldStore& Store,FName Kind,const FOGEntityId& Thread,const FOGEntityId& Perspective,
    bool bFollowPremises,int32 Limit,int64 ByteLimit,int64 AvailableBytes,FRead&& Open,FPrimary&& IsPrimary,
    TArray<FRetained>& Rows,bool& Complete,FString& Error)
{
    Rows.Reset();
    if (Limit<=0 || ByteLimit<=0 || AvailableBytes<=0) { Complete=false; return true; }
    TArray<FAddress> Primary,Ambient;
    auto Worse=[](const FAddress& A,const FAddress& B){return Better(B,A);};
    auto Nominate=[&](TArray<FAddress>& Rank,const FOGEntityId& Entity,const FObject& State,int64 Tick)
    {
        const FAddress Address{Entity,Tick,Id(State,TEXT("thread_id"))==Thread ||
            Id(State,TEXT("subject_id"))==Perspective || Id(State,TEXT("viewer_id"))==Perspective};
        if (Rank.Num()>=Limit)
        {
            Complete=false;
            if (!Better(Address,Rank.HeapTop())) return;
        }
        // Do not allow one supersized document to hide a usable one.
        if (FTCHARToUTF8(*Encode(State)).Length()>AvailableBytes) { Complete=false; return; }
        if (Rank.Num()>=Limit) Rank.HeapPopDiscard(Worse,EAllowShrinking::No);
        Rank.HeapPush(Address,Worse);
    };
    FOGEntityId Cursor;
    do
    {
        TArray<FOGEntityId> Ids; FOGEntityId Next;
        if (!Store.ListEntityIdsByKindPage(Kind,Cursor,128,Ids,Next,Error)) return false;
        if (Next.IsValid() && (Ids.IsEmpty() || Next!=Ids.Last() ||
            (Cursor.IsValid() && Next.ToString()<=Cursor.ToString())))
        { Error=TEXT("Narrative history lost its ordered continuation."); return false; }
        for (const auto& Entity:Ids)
        {
            FObject State; int64 Tick=0;
            if (!Open(Entity,State,Tick)) return false;
            if (!State) continue;
            bool Relevant=false;
            if (!IsPrimary(Entity,State,Relevant)) return false;
            Nominate(Relevant?Primary:Ambient,Entity,State,Tick);
        }
        Cursor=Next;
    } while (Cursor.IsValid());

    TSet<FOGEntityId> Chosen;
    int64 Bytes=0;
    auto Append=[&](TArray<FAddress>& Rank)
    {
        Rank.Sort([](const FAddress& A,const FAddress& B){return Better(A,B);});
        for (const auto& Candidate:Rank)
        {
            if (Chosen.Contains(Candidate.Entity)) continue;
            if (Rows.Num()>=Limit || Bytes>=ByteLimit) { Complete=false; break; }
            FObject State; int64 Tick=0;
            if (!Open(Candidate.Entity,State,Tick)) return false;
            if (!State || Tick!=Candidate.Tick)
            { Error=TEXT("The authorship projection changed while its evidence was being read."); return false; }
            const int64 Extent=FTCHARToUTF8(*Encode(State)).Length();
            // The share is soft. A single genuine document may borrow
            // unused context but cannot exceed the installed total.
            if (Extent>AvailableBytes-Bytes || (!Rows.IsEmpty() && Extent>ByteLimit-Bytes))
            { Complete=false; continue; }
            Bytes+=Extent; Chosen.Add(Candidate.Entity);
            Rows.Add({Candidate.Entity,MoveTemp(State),Tick});
        }
        return true;
    };
    if (!Append(Primary)) return false;
    int32 Start=0;
    while (bFollowPremises && Start<Rows.Num())
    {
        const int32 End=Rows.Num();
        TArray<FAddress> Parents; TSet<FOGEntityId> Examined;
        for (;Start<End;++Start)
        {
            for (const auto& Ref:Rows[Start].State->GetArrayField(TEXT("premises")))
            {
                FGuid Guid;
                if (!Ref || !FGuid::Parse(Ref->AsString(),Guid) || !Guid.IsValid())
                { Error=TEXT("An immutable premise is not addressed to a retained claim."); return false; }
                const FOGEntityId Parent(Guid);
                if (Chosen.Contains(Parent) || Examined.Contains(Parent)) continue;
                if (Rows.Num()>=Limit || Bytes>=ByteLimit) { Complete=false; break; }
                Examined.Add(Parent);
                FObject State; int64 Tick=0;
                if (!Open(Parent,State,Tick)) return false;
                if (State) Nominate(Parents,Parent,State,Tick);
                else Complete=false;
            }
        }
        if (!Append(Parents)) return false;
    }
    return Append(Ambient);
}

// Recovery retains small addresses, not another copy of a lifetime of prose.
struct FPresentation { FOGEntityId Entity; FOGEntityId Receipt; int64 Tick=0; };
bool AddressOf(const FPresentation& Row,int64& Tick,FOGEntityId& Receipt,FString&)
{ Tick=Row.Tick; Receipt=Row.Receipt; return true; }
bool AddressOf(const FObject& Row,int64& Tick,FOGEntityId& Receipt,FString& Error)
{ Receipt=Id(Row,TEXT("receipt_id")); return OGNarrativeCausality::Created(Row,Tick,Error); }

// Compare ties by actual append order, with no fallible store reads hidden
// inside a sort predicate. Neither a UUID nor the storage revision is time.
template<typename TRow>
bool Chronological(IOGWorldStore& Store,TArray<TRow>& Rows,FString& Error)
{
    TArray<TRow> Buffer; const int64 N=Rows.Num();
    if (N<2) return true;
    Buffer.Reserve(Rows.Num());
    for (int64 Step=1;Step<N;Step*=2)
    {
        Buffer.Reset();
        for (int64 First=0;First<N;First+=2*Step)
        {
            const int64 Mid=FMath::Min(First+Step,N),End=FMath::Min(First+Step*2,N);
            int64 Left=First,Right=Mid;
            while (Left<Mid || Right<End)
            {
                bool Before=Right>=End;
                if (Left<Mid && Right<End)
                {
                    const auto& A=Rows[static_cast<int32>(Left)];
                    const auto& B=Rows[static_cast<int32>(Right)];
                    int64 Earlier=0,Later=0; FOGEntityId X,Y;
                    if (!AddressOf(A,Earlier,X,Error) || !AddressOf(B,Later,Y,Error)) return false;
                    Before=Earlier<Later;
                    if (Earlier==Later)
                    {
                        bool Comparable=false;
                        if (X==Y || !Store.WasEventAppendedBefore(X,Y,Comparable,Before,Error) || !Comparable)
                        { if (Error.IsEmpty()) Error=TEXT("Simultaneous narrative receipts have no provable append order."); return false; }
                    }
                }
                Buffer.Add(Rows[static_cast<int32>(Before?Left++:Right++)]);
            }
        }
        Swap(Buffer,Rows);
    }
    return true;
}
}
