#include "Characters/OGCharacterVersionReceipts.h"
#include "Persistence/OGWorldStore.h"

namespace OGCharacterVersionReceipts
{
bool VisitAfter(IOGWorldStore& Store,const FOGEntityId& Copy,const FOGWorldEvent& Frontier,
    TFunctionRef<bool(const FOGWorldEvent&)> Visitor,FString& Error)
{
    if (!Copy.IsValid() || !Frontier.EventId.IsValid() || Frontier.WorldTick<0)
    { Error=TEXT("Version continuity requires a real copy and retained receipt."); return false; }
    const auto Earlier=[&](const FOGEntityId& A,const FOGEntityId& B,bool& Prior)
    {
        bool Comparable=false;
        if (A==B || !Store.WasEventAppendedBefore(A,B,Comparable,Prior,Error) || !Comparable)
        { if (Error.IsEmpty()) Error=TEXT("Two Version receipts have no distinct retained append order."); return false; }
        return true;
    };
    FOGEntityId Last;
    // The store is keyset-paged by tick and GUID. Reorder only the current
    // equal-tick group and keep payloads outside that group out of memory.
    TArray<FOGWorldEvent> Group;
    const auto Flush=[&]()
    {
        for (const auto& Event:Group)
        {
            bool Prior=false;
            if (Last.IsValid() && (!Earlier(Event.EventId,Last,Prior) || !Prior))
            { if (Error.IsEmpty()) Error=TEXT("Version changes disagree on time and append order."); return false; }
            if (!Visitor(Event)) return false;
            Last=Event.EventId;
        }
        Group.Reset();
        return true;
    };
    FOGWorldEventCursor Cursor;
    for (;;)
    {
        FOGWorldEventCursor Next;
        TArray<FOGWorldEvent> Page;
        if (!Store.ListWorldEventsPage(Copy,TEXT("character.version_transition"),false,32,Cursor,Page,Next,Error))
            return false;
        for (auto& Event:Page)
        {
            if (Event.WorldTick<Frontier.WorldTick) return Flush();
            if (Event.PrimaryEntity!=Copy || Event.EventId==Frontier.EventId) continue;
            bool Later=false;
            if (Event.EventType!=TEXT("character.version_transition") || !Earlier(Frontier.EventId,Event.EventId,Later))
                return false;
            if (!Later)
            {
                if (Event.WorldTick>Frontier.WorldTick)
                { Error=TEXT("A Version later than the review had already been committed."); return false; }
                continue;
            }
            if (!Group.IsEmpty() && Group[0].WorldTick!=Event.WorldTick && !Flush()) return false;
            int32 Left=0,Right=Group.Num();
            while (Left<Right)
            {
                const int32 At=Left+(Right-Left)/2;
                bool Prior=false;
                if (!Earlier(Event.EventId,Group[At].EventId,Prior)) return false;
                if (Prior) Left=At+1; else Right=At;
            }
            Group.Insert(MoveTemp(Event),Left);
        }
        if (!Next.EventId.IsValid()) return Flush();
        if (Page.IsEmpty() || Cursor.EventId==Next.EventId)
        { Error=TEXT("Version history has no advancing key."); return false; }
        Cursor=Next;
    }
}

bool IsCurrent(IOGWorldStore& Store,const FOGEntityId& Copy,const FOGEntityId& Transition,
    int64 Tick,FString& Error)
{
    bool Found=false;
    FOGWorldEvent Receipt;
    if (!Transition.IsValid() || !Store.TryReadWorldEvent(Transition,Found,Receipt,Error) || !Found ||
        Receipt.EventId!=Transition || Receipt.EventType!=TEXT("character.version_transition") ||
        Receipt.PrimaryEntity!=Copy || Receipt.WorldTick!=Tick)
    { if (Error.IsEmpty()) Error=TEXT("The exact committed Version receipt is unavailable."); return false; }
    return VisitAfter(Store,Copy,Receipt,[&](const FOGWorldEvent&)
    { Error=TEXT("A subsequent committed Version owns this body."); return false; },Error);
}
}
