#pragma once

#include "CoreMinimal.h"
#include "HAL/ThreadSafeBool.h"

struct FOGReferenceMotionClip;
class FJsonObject;
class FOGOptionalPackageHost;
class UWorld;
struct FOGSharedReferenceStream;
enum class EOGOriginalPreparation : uint8 { Waiting, Resident, Unavailable };

/** Automatic presentations may wait without replacing a body. This object
 * belongs to one application of the route, not to the catalog or WorldStore. */
struct FOGSharedMotionAcquisition
{
    TSharedPtr<FOGSharedReferenceStream> Stream;
    TSet<FName> Unsupported;
    int32 Route=INDEX_NONE;
    uint64 SourceRevision=0,NativeRigRevision=0;
    FName Outfit;
    TArray<FName> Capabilities;
    /** Set only for the synchronous game-thread dispatch to the controller. */
    TFunction<bool()> StillOwned;
    bool bWaiting=false;
};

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
    using FVerifier=TUniqueFunction<bool(TConstArrayView<uint8>,FString&,const FThreadSafeBool*)>;
    FVerifier MakeVerifier() const;
    bool CheckTransport(TConstArrayView<uint8> Bytes,FString& Error) const;
    bool CheckDecoded(const FOGReferenceMotionClip& Clip,FString& Error) const;
    static bool IsBundleKey(const FString& Key);
    static bool MatchesSource(const FString& Key,const FString& Hash,const FString& SignedPath);
    static TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe> Decode(
        TConstArrayView<uint8> Bytes,FString& Error,const FThreadSafeBool* Cancel=nullptr);
    static EOGOriginalPreparation Prepare(FName Key,FOGOptionalPackageHost* Host,UWorld* World,
        TSharedPtr<FOGSharedReferenceStream>& Ticket,FString& Error);
};
