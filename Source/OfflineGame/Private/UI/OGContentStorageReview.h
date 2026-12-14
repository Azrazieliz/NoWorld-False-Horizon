#pragma once

#include "CoreMinimal.h"

#if PLATFORM_ANDROID
/** One visible Content Library's aggregate file-size observation. Never an
 * installation, declassification, deletion, or free-space authority. */
class FOGContentStorageReview final
{
public:
    struct FSize
    {
        int64 Managed=0;
        int64 Drafts=0;
        bool bComplete=false;
    };
    FOGContentStorageReview();
    ~FOGContentStorageReview();
    FOGContentStorageReview(const FOGContentStorageReview&)=delete;
    FOGContentStorageReview& operator=(const FOGContentStorageReview&)=delete;

    FString BaseCaption;
    void Invalidate();
    bool Pump(bool bChanging);
    const TOptional<FSize>& Read() const;
private:
    struct FState;
    TUniquePtr<FState> State;
    void Background();
    void Foreground();
    void Deactivated();
    void Reactivated();
};
#endif
