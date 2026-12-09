#pragma once
#include "CoreMinimal.h"
#include "Serialization/Archive.h"

// Shared byte-level field codec. Preserve the v1/v2 layout for migration.
class FCheckpointFields
{
public:
    explicit FCheckpointFields(FArchive& In):Ar(In) {}
    FArchive& Ar;
    template<class T> auto Field(T& V)->decltype(T::StaticStruct(),void())
    { T::StaticStruct()->SerializeItem(Ar,&V,nullptr); }
    void Field(FString& V) { Ar<<V; }
    void Field(FName& V) { Ar<<V; }
    void Field(int32& V) { Ar<<V; }
    void Field(uint32& V) { Ar<<V; }
    void Field(uint8& V) { Ar<<V; }
    void Field(int64& V) { Ar<<V; }
    void Field(uint64& V) { Ar<<V; }
    void Field(bool& V) { Ar<<V; }
    int32 Count(int32 Saving)
    {
        int32 N=Saving; Ar<<N;
        if (N<0 || N>100000) { Ar.SetError(); return 0; }
        return N;
    }
    template<class T,class F> void ArrayWith(TArray<T>& Values,F SerializeValue)
    {
        const int32 N=Count(Values.Num());
        if (Ar.IsLoading()) Values.SetNum(N);
        for (auto& Value:Values) { if (Ar.IsError()) break; SerializeValue(Value); }
    }
    template<class T> void Array(TArray<T>& Values)
    {
        const int32 N=Count(Values.Num());
        if (Ar.IsLoading()) Values.SetNum(N);
        for (auto& Value:Values) { if (Ar.IsError()) break; Field(Value); }
    }
    template<class T> void Set(TSet<T>& Values)
    {
        const int32 N=Count(Values.Num());
        if (Ar.IsLoading())
        {
            Values.Reset();
            for (int32 I=0;I<N && !Ar.IsError();++I)
            { T V{}; Field(V); if (Values.Contains(V)) Ar.SetError(); else Values.Add(MoveTemp(V)); }
        }
        else for (auto& V:Values) Field(V);
    }
    template<class K,class V,class F> void MapWith(TMap<K,V>& Values,F SerializeValue)
    {
        const int32 N=Count(Values.Num());
        if (Ar.IsLoading())
        {
            Values.Reset();
            for (int32 I=0;I<N && !Ar.IsError();++I)
            {
                K Key{}; V Value{}; Field(Key); SerializeValue(Value);
                if (Values.Contains(Key)) Ar.SetError(); else Values.Add(MoveTemp(Key),MoveTemp(Value));
            }
        }
        else for (auto& Pair:Values) { Field(Pair.Key); SerializeValue(Pair.Value); }
    }
    template<class K,class V> void Map(TMap<K,V>& Values)
    { MapWith(Values,[&](V& Value){Field(Value);}); }
};
