#include "PowerProfile.h"

void PowerProfile::observeActivity(const float activityIndex, const uint32_t nowMs) {
    if (activityIndex > CollarConfig::kRestActivityIndex) {
        resting_ = false;
    } else if (!resting_) {
        resting_ = true;
        restStartedMs_ = nowMs;
    }
}

void PowerProfile::resetRest() {
    resting_ = false;
}

bool PowerProfile::shouldSleep(const uint32_t nowMs) const {
    return CollarConfig::kLowPowerEnabled && resting_ && nowMs - restStartedMs_ >= CollarConfig::kRestPeriodMs;
}

bool PowerProfile::applySleepInterval(const uint32_t intervalMs) {
    if (intervalMs < CollarConfig::kMinSleepIntervalMs || intervalMs > CollarConfig::kMaxSleepIntervalMs) {
        return false;
    }
    sleepIntervalMs_ = intervalMs;
    return true;
}
