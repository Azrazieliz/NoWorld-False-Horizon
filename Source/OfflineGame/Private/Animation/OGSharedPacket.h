#pragma once

#include "CoreMinimal.h"
#include "HAL/ThreadSafeBool.h"

struct FOGReferenceMotionClip;
class FJsonObject;

/** Original source manifest route. Paths only locate bytes; they never
 * identify motion. Existing v1 packets keep their own integrity/provenance
 * checks. New deliveries additionally carry exact transport measurements. */
struct FOGSharedPacket
{
    static constexpr uint32 MaxDecoded=64u*1024u*1024u; // NWMRJ001 format envelope
    FString Key,Relative,BundleHash,ObjectId,PacketDigest;
    float Rate=0,Duration=0;
    int32 PacketBytes=0,DecodedBytes=0,Frames=0,Tracks=0,Aliases=0;
    int32 Rotations=0,Translations=0,Scales=0;
    bool HasDelivery() const { return PacketBytes>0; }
    bool Read(const FJsonObject& Object,FString& Error);
    bool Measure(const uint8* Header,int64 FileBytes,int64& WorkingBytes,FString& Error) const;
    bool CheckTransport(TConstArrayView<uint8> Bytes,FString& Error) const;
    bool CheckDecoded(const FOGReferenceMotionClip& Clip,FString& Error) const;
    static bool IsBundleKey(const FString& Key);
    static bool MatchesSource(const FString& Key,const FString& Hash,const FString& SignedPath);
    static TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe> Decode(
        TConstArrayView<uint8> Bytes,FString& Error,const FThreadSafeBool* Cancel=nullptr);
};
