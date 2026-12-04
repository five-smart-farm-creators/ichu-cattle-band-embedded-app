#ifndef POWER_PROFILE_H
#define POWER_PROFILE_H

#include <stdint.h>

#include "CollarConfig.h"

// Decides when the collar may sleep. Plain C++, so the rules can be checked without the board.
class PowerProfile {
public:
    // Called once per reporting interval; an active sample restarts the rest period.
    void observeActivity(float activityIndex, uint32_t nowMs);
    // Ends the rest period when the motion sensor cannot be read.
    void resetRest();
    // True once the animal has rested for kRestPeriodMs and the profile is enabled.
    bool shouldSleep(uint32_t nowMs) const;
    // Accepts only kMinSleepIntervalMs..kMaxSleepIntervalMs; any other value keeps the last valid one.
    bool applySleepInterval(uint32_t intervalMs);
    uint32_t sleepIntervalMs() const { return sleepIntervalMs_; }

private:
    bool resting_ = false;
    uint32_t restStartedMs_ = 0;
    uint32_t sleepIntervalMs_ = CollarConfig::kSleepIntervalMs;
};

#endif  // POWER_PROFILE_H
