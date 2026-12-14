#pragma once

#include "Animation/OGSharedMotionMatching.h"

/** Transfers sole write ownership to one worker at a time. The raw pose bank
 * is not a member: once a source has contributed its measurements it can be
 * evicted. No query can observe the builder before global normalization. */
struct FOGSharedMotionIndexBuilder
{
    FOGSharedMotionIndexBuilder(const FOGSharedMotionFeatureProgram& InProgram,
        const FOGSharedMotionSearchRig& InRig) : Program(InProgram), Rig(InRig) {}
    bool Append(const FOGSharedMotionSearchSource& Source,int32 SourceIndex,FString& Error,
        const FThreadSafeBool* Cancellation,int64 AdditionalMemory=MAX_int64);
    bool Finish(FOGSharedMotionSearchIndex& Out,FString& Error,const FThreadSafeBool* Cancellation) &&;
private:
    FOGSharedMotionFeatureProgram Program;
    FOGSharedMotionSearchRig Rig;
    FOGSharedMotionSearchIndex Index;
    TArray<double> Weights,Variance;
    int64 ValuesBytes=0;
    int32 SourceCount=0;
    bool bFailed=false;
    int64 TotalBytes() const;
};
