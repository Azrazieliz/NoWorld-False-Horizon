#pragma once

#include <cstdint>
#include <limits>

// A completed own-action index remains signed 64-bit. A deadline can be
// several actions beyond the last representable index: saturating it would
// falsely unlock a cooldown at INT64_MAX. Encode time+1 in an unsigned
// word (0 = historical -1 sentinel, 1 = action zero/default map value).
// No authored duration or comparison boundary changes.
class FOGOwnerActionDeadline
{
    using I=std::int64_t;
    using U=std::uint64_t;
    static constexpr U MaxEncoded=static_cast<U>(std::numeric_limits<I>::max())+8;
    static constexpr U Invalid=std::numeric_limits<U>::max();
    U Value=1;
    static constexpr U Encode(I Index)
    { return Index==-1 ? 0 : Index<0 ? Invalid : static_cast<U>(Index)+1; }
public:
    constexpr FOGOwnerActionDeadline()=default;
    constexpr FOGOwnerActionDeadline(I Index):Value(Encode(Index)) {}
    static constexpr FOGOwnerActionDeadline After(I Index,U Offset)
    {
        FOGOwnerActionDeadline Out;
        Out.Value=Index<0 || Offset>7 ? Invalid : static_cast<U>(Index)+Offset+1;
        return Out;
    }
    constexpr bool IsValid() const { return Value<=MaxEncoded; }
    constexpr U Encoded() const { return Value; }
    constexpr bool RestoreEncoded(U EncodedValue)
    {
        if (EncodedValue>MaxEncoded) return false;
        Value=EncodedValue; return true;
    }
    constexpr bool TryLegacyValue(std::int32_t& Out) const
    {
        if (Value>static_cast<U>(std::numeric_limits<std::int32_t>::max())+1) return false;
        Out=Value==0 ? -1 : static_cast<std::int32_t>(Value-1); return true;
    }
    friend constexpr bool operator<(FOGOwnerActionDeadline A,I B) { return A.Value<Encode(B); }
    friend constexpr bool operator>(FOGOwnerActionDeadline A,I B) { return A.Value>Encode(B); }
    friend constexpr bool operator<=(FOGOwnerActionDeadline A,I B) { return A.Value<=Encode(B); }
    friend constexpr bool operator>=(FOGOwnerActionDeadline A,I B) { return A.Value>=Encode(B); }
    friend constexpr bool operator<(I A,FOGOwnerActionDeadline B) { return Encode(A)<B.Value; }
    friend constexpr bool operator>(I A,FOGOwnerActionDeadline B) { return Encode(A)>B.Value; }
    friend constexpr bool operator<=(I A,FOGOwnerActionDeadline B) { return Encode(A)<=B.Value; }
    friend constexpr bool operator>=(I A,FOGOwnerActionDeadline B) { return Encode(A)>=B.Value; }
};
