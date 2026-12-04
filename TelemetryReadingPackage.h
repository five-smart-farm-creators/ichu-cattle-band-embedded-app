#ifndef TELEMETRY_READING_PACKAGE_H
#define TELEMETRY_READING_PACKAGE_H

#include "TelemetryPackage.h"
#include "TelemetryReading.h"

// Carries one reading through the framework queue; the network task builds the Edge body from it.
class TelemetryReadingPackage : public TelemetryPackage {
public:
    TelemetryReadingPackage(const TelemetryReading& reading, const bool lastBeforeSleep)
        : reading_(reading), lastBeforeSleep_(lastBeforeSleep) {}

    const TelemetryReading& reading() const {
        return reading_;
    }

    // Marks the reading after which the collar sleeps; the network task sleeps once it has handled it.
    bool isLastBeforeSleep() const {
        return lastBeforeSleep_;
    }

    // The Edge body is built by TelemetryPayload, so the flat writer only names the event.
    void write(TelemetryWriter& writer) const override {
        writer.field("event_id", reading_.eventId);
    }

private:
    TelemetryReading reading_;
    bool lastBeforeSleep_;
};

#endif  // TELEMETRY_READING_PACKAGE_H
