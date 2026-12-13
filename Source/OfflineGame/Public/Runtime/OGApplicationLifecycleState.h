#pragma once

// Two independently paired platform notification streams. An app can be
// foregrounded yet inactive (permission dialog, overlay), or reactivated
// before its background transition is fully reversed. Neither is sufficient
// to resume physical simulation while the other reason remains active.
enum class EOGApplicationSuspensionReason
{
    Deactivated,
    Background
};

class FOGApplicationLifecycleState
{
public:
    bool IsSuspended() const { return bDeactivated || bBackground; }

    /** True only on the first transition into any inactive state. */
    bool Enter(EOGApplicationSuspensionReason Reason)
    {
        const bool bWasSuspended = IsSuspended();
        Flag(Reason) = true;
        return !bWasSuspended;
    }

    /** True only on the last matching transition out of inactivity. */
    bool Leave(EOGApplicationSuspensionReason Reason)
    {
        const bool bWasSuspended = IsSuspended();
        Flag(Reason) = false;
        return bWasSuspended && !IsSuspended();
    }

private:
    bool& Flag(EOGApplicationSuspensionReason Reason)
    {
        return Reason == EOGApplicationSuspensionReason::Deactivated ?
            bDeactivated : bBackground;
    }
    bool bDeactivated = false;
    bool bBackground = false;
};
