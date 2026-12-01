#include "CollarDevice.h"

#include <Arduino.h>
#include <Preferences.h>
#include <Wire.h>
#include <algorithm>
#include <esp_sleep.h>
#include <memory>
#include <stdlib.h>

#include "CollarConfig.h"
#include "TelemetryPayload.h"
#include "TelemetryReadingPackage.h"

namespace {

// One line per reading; the Wokwi scenarios match substrings of these fields.
void printSummary(const TelemetryReading& reading) {
    Serial.printf("[telemetry] event=%s", reading.eventId);
    if (reading.hasBodyTemperature) {
        Serial.printf(" temp=%.2fC", reading.bodyTemperature);
    } else if (reading.bodyTemperatureFailed) {
        Serial.print(" temp=failed");
    } else if (reading.bodyTemperatureOutOfRange) {
        Serial.print(" temp=out-of-range");
    }
    if (reading.hasActivityIndex) {
        Serial.printf(" activity=%.2f", reading.activityIndex);
    } else if (reading.activityIndexFailed) {
        Serial.print(" activity=failed");
    }
    if (reading.hasBatteryLevel) {
        Serial.printf(" battery=%.2f%%", reading.batteryLevel);
    }
    if (reading.hasHeartRate) {
        Serial.printf(" heart=%.2fbpm", reading.heartRate);
    } else if (reading.heartRateFailure == HeartRateFailure::OutOfRange) {
        Serial.print(" heart=out-of-range");
    } else if (reading.heartRateFailure == HeartRateFailure::NoContact) {
        Serial.print(" heart=no-contact");
    }
    if (reading.hasMethaneIndex) {
        Serial.printf(" methane=%.2f", reading.methaneIndex);
    } else if (reading.methaneIndexWarmingUp) {
        Serial.print(" methane=warming-up");
    }
    if (reading.hasPosition) {
        Serial.printf(" position=%.6f,%.6f", reading.latitude, reading.longitude);
    }
    Serial.println();
}

// Only a deep sleep wake has a cause worth printing; a power-on reset stays silent.
void reportWakeCause() {
    switch (esp_sleep_get_wakeup_cause()) {
        case ESP_SLEEP_WAKEUP_TIMER:
            Serial.println("[power] woke by timer");
            break;
        case ESP_SLEEP_WAKEUP_EXT0:
            Serial.println("[power] woke by motion");
            break;
        default:
            break;
    }
}

// Same namespace as the boot counter in CollarClock, so the collar keeps one NVS namespace.
constexpr char kPreferencesNamespace[] = "ichu";
constexpr char kSleepIntervalKey[] = "sleepMs";

uint32_t loadSleepInterval() {
    Preferences preferences;
    preferences.begin(kPreferencesNamespace, false);
    const uint32_t stored = preferences.getUInt(kSleepIntervalKey, 0);
    preferences.end();
    return stored;
}

void storeSleepInterval(const uint32_t intervalMs) {
    Preferences preferences;
    preferences.begin(kPreferencesNamespace, false);
    preferences.putUInt(kSleepIntervalKey, intervalMs);
    preferences.end();
}

// MPU-6050 registers of the motion wake; the framework keeps its own copies private.
constexpr uint8_t kRegisterAccelConfig = 0x1C;
constexpr uint8_t kRegisterMotionThreshold = 0x1F;
constexpr uint8_t kRegisterMotionDuration = 0x20;
constexpr uint8_t kRegisterIntPinConfig = 0x37;
constexpr uint8_t kRegisterIntEnable = 0x38;
constexpr uint8_t kRegisterIntStatus = 0x3A;
// The 0.63 Hz high-pass filter removes gravity, so the threshold compares movement only.
constexpr uint8_t kAccelConfigMotionWake = static_cast<uint8_t>(ImuSensor::IMU_ACCEL_FS_4G | 0x04);
// Holds INT high until INT_STATUS is read, so a short pulse cannot be missed by the wake.
constexpr uint8_t kIntPinLatchEnabled = 0x20;
constexpr uint8_t kIntEnableMotion = 0x40;

bool writeMotionRegister(const uint8_t registerAddress, const uint8_t value) {
    Wire.beginTransmission(ImuSensor::DEFAULT_I2C_ADDRESS);
    Wire.write(registerAddress);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

// Reading INT_STATUS clears the latched flag, so a flag left from before the sleep cannot wake the collar at once.
void clearMotionInterruptStatus() {
    Wire.beginTransmission(ImuSensor::DEFAULT_I2C_ADDRESS);
    Wire.write(kRegisterIntStatus);
    if (Wire.endTransmission(false) == 0 && Wire.requestFrom(ImuSensor::DEFAULT_I2C_ADDRESS, static_cast<uint8_t>(1)) == 1) {
        Wire.read();
    }
}

// Runs at boot and whenever an armed sleep is abandoned, so the sensor returns to normal readings.
void disarmMotionWake() {
    writeMotionRegister(kRegisterIntEnable, 0);
    writeMotionRegister(kRegisterAccelConfig, ImuSensor::IMU_ACCEL_FS_4G);
    clearMotionInterruptStatus();
}

// Returns false, with the sensor restored, when the MPU-6050 rejects one of the writes.
bool armMotionWake() {
    const bool armed = writeMotionRegister(kRegisterAccelConfig, kAccelConfigMotionWake) &&
                       writeMotionRegister(kRegisterMotionThreshold, CollarConfig::kMotionWakeThreshold) &&
                       writeMotionRegister(kRegisterMotionDuration, CollarConfig::kMotionWakeDurationMs) &&
                       writeMotionRegister(kRegisterIntPinConfig, kIntPinLatchEnabled) &&
                       writeMotionRegister(kRegisterIntEnable, kIntEnableMotion);
    if (!armed) {
        MODEST_LOG_W("Collar", "MPU-6050 did not accept the motion wake, staying awake");
        disarmMotionWake();
    }
    return armed;
}

}  // namespace

CollarDevice::CollarDevice(WiFiConnectivityDriver& wifi, HttpGatewayClient& gateway)
    : Device(CollarConfig::kSchedulerTickMs),
      wifi_(wifi),
      gateway_(gateway),
      // Only the motion sensor and the GPS report to this device; the other sensors are read at report time.
      motion_(CollarConfig::kI2cSdaPin, ImuSensor::DEFAULT_I2C_ADDRESS, ImuSensor::IMU_ACCEL_FS_4G,
              ImuSensor::IMU_GYRO_FS_250, this),
      gps_(Serial1, CollarConfig::kGpsRxPin, CollarConfig::kGpsTxPin, CollarConfig::kGpsBaud, this),
      gas_(CollarConfig::kGasPin) {
    reportWakeCause();
    // A stored value that the current bounds reject keeps the default interval.
    if (const uint32_t storedMs = loadSleepInterval(); storedMs != 0) {
        power_.applySleepInterval(storedMs);
    }
    clock_.begin();
    // The framework OneWireTemperatureSensor misreads the DS18B20 in Wokwi, so the DallasTemperature driver stays.
    temperature_.begin();
    if (!motion_.initialize()) {
        MODEST_LOG_W("Collar", "MPU-6050 did not answer at startup");
    }
    motion_.setFaultThreshold(CollarConfig::kMotionFaultReads);
    disarmMotionWake();

    // Registration must precede initializeAsynchronousEngine(), which rejects later calls.
    appendSensorToScheduler(this, kReadingEvent, CollarConfig::kReadingIntervalMs, 0);
    appendSensorToScheduler(&motion_, Sensor::MEASURE_DATA_REQUESTED_EVENT_IDENTIFIER,
                            CollarConfig::kMotionSampleIntervalMs, 0);
    appendSensorToScheduler(&gps_, Sensor::MEASURE_DATA_REQUESTED_EVENT_IDENTIFIER,
                            CollarConfig::kGpsSampleIntervalMs, 0);
    appendSensorToScheduler(&gas_, Sensor::MEASURE_DATA_REQUESTED_EVENT_IDENTIFIER,
                            CollarConfig::kGasSampleIntervalMs, 0);
    appendSensorToScheduler(this, kPulseSampleEvent, CollarConfig::kPulseSampleIntervalMs, 0);
    initializeAsynchronousEngine(CollarConfig::kTelemetryQueueLength);
}

void CollarDevice::on(Event event) {
    if (event.identifier == Sensor::DATA_READ_EVENT_IDENTIFIER) {
        // The GPS tags its events with its RX pin; the motion sensor leaves its events untagged.
        if (event.sourceId == CollarConfig::kGpsRxPin) {
            gpsUpdatedAtMs_ = millis();
        } else {
            motionFailed_ = false;
            activity_.addSample(motion_.getAccelerationMagnitudeInGForce());
        }
    } else if (event.identifier == Sensor::SENSOR_FAULT_EVENT_IDENTIFIER) {
        // Only the motion sensor reports read faults; the flag clears with its next changed sample.
        motionFailed_ = true;
    } else if (event.identifier == kPulseSampleEvent) {
        heart_.addSample(millis());
    } else if (event.identifier == kReadingEvent && millis() >= CollarConfig::kReadingIntervalMs && !restSleepQueued_) {
        // The first report fires right after boot, before any interval has filled.
        buildAndQueueReading();
    }
}

void CollarDevice::buildAndQueueReading() {
    clock_.setFromGpsWhenOffline(wifi_.isConnected(), gps_.getLocationData());
    TelemetryReading reading;
    clock_.nextEventId(reading.eventId, sizeof(reading.eventId));
    if (clock_.isValid()) {
        clock_.formatUtc(reading.recordedAt, sizeof(reading.recordedAt));
    }

    float celsius = 0.0f;
    if (!temperature_.read(celsius)) {
        reading.bodyTemperatureFailed = true;
    } else if (celsius < CollarConfig::kMinBodyTemperatureC || celsius > CollarConfig::kMaxBodyTemperatureC) {
        // The edge rejects the whole reading for this value, so only the temperature is dropped.
        reading.bodyTemperatureOutOfRange = true;
    } else {
        reading.hasBodyTemperature = true;
        reading.bodyTemperature = celsius;
    }

    if (motionFailed_) {
        reading.activityIndexFailed = true;
        power_.resetRest();
    } else {
        reading.hasActivityIndex = true;
        reading.activityIndex = activity_.index();
        power_.observeActivity(reading.activityIndex, millis());
    }
    activity_.reset();

    if (!heart_.hasHeartRate()) {
        reading.heartRateFailure = HeartRateFailure::NoContact;
    } else {
        const float bpm = heart_.heartRate();
        if (bpm < CollarConfig::kMinHeartRateBpm || bpm > CollarConfig::kMaxHeartRateBpm) {
            reading.heartRateFailure = HeartRateFailure::OutOfRange;
        } else {
            reading.hasHeartRate = true;
            reading.heartRate = bpm;
        }
    }
    heart_.reset();

    if (millis() < CollarConfig::kGasWarmupMs) {
        reading.methaneIndexWarmingUp = true;
    } else {
        const float rawCounts = static_cast<float>(gas_.getRawAnalogValue());
        reading.hasMethaneIndex = true;
        reading.methaneIndex = std::clamp(100.0f * rawCounts / static_cast<float>(ADC_MAX_VALUE), 0.0f, 100.0f);
    }

    reading.hasBatteryLevel = true;
    reading.batteryLevel = PowerManager::getBatteryLevelInPercentage();

    // Stale data or a sentence without a fix must not place the animal, so both are checked.
    const LocationData& location = gps_.getLocationData();
    const bool positionFresh = millis() - gpsUpdatedAtMs_ <= CollarConfig::kGpsMaxAgeMs;
    if (positionFresh && location.fixQuality > 0 && location.isDataValid &&
        location.horizontalDilutionOfPrecision > 0.0f) {
        reading.hasPosition = true;
        reading.latitude = location.latitudeInDegrees;
        reading.longitude = location.longitudeInDegrees;
        reading.accuracyMeters = location.horizontalDilutionOfPrecision * CollarConfig::kGpsUereMeters;
    }

    // Armed before the packet is queued: the network task sleeps as soon as that packet is handled.
    const bool sleepAfterSend = power_.shouldSleep(millis()) && armMotionWake();
    const bool queued = enqueueTelemetryPayload(std::make_unique<TelemetryReadingPackage>(reading, sleepAfterSend));
    if (sleepAfterSend && queued) {
        // Readings stop here, so nothing can queue behind the one that precedes sleep.
        restSleepQueued_ = true;
    } else if (sleepAfterSend) {
        disarmMotionWake();
    }
    printSummary(reading);
}

SendOutcome CollarDevice::post(const char* body) const {
    if (gateway_.sendRequest(HttpGatewayClient::HttpMethod::Post, body)) {
        return SendOutcome::Delivered;
    }
    const int status = gateway_.getLastResponseStatusCode();
    // The edge answers an identical body the same way every time, so resending cannot help.
    if (status == 400 || status == 409) {
        return SendOutcome::Rejected;
    }
    // Timeouts (negative codes), 401 and 5xx may clear up, so the body stays queued.
    return SendOutcome::Retry;
}

void CollarDevice::processQueuedTelemetryData(const TelemetryPackage* rawQueueItemPayload) const {
    // The device enqueues only TelemetryReadingPackage; the framework's diagnostics package is never requested.
    const auto* package = static_cast<const TelemetryReadingPackage*>(rawQueueItemPayload);
    // The queue is first in, first out, so this packet is the last one left before sleep.
    if (package->isLastBeforeSleep()) {
        sleepPending_ = true;
    }
    const TelemetryReading& reading = package->reading();
    char body[TelemetryPayload::kMaxLength];
    if (TelemetryPayload::serialize(reading, body, sizeof(body)) == 0) {
        Serial.printf("[edge] %s exceeds the payload buffer, dropped\n", reading.eventId);
        return;
    }
    // sendRequest() would report a stale status code without Wi-Fi, so the link is checked first.
    if (!wifi_.canTransmit()) {
        wifi_.connect();
        TelemetryBuffer::store(String(body));
        return;
    }
    const SendOutcome outcome = post(body);
    const int status = gateway_.getLastResponseStatusCode();
    switch (outcome) {
        case SendOutcome::Delivered:
            Serial.printf("[edge] delivered %s (%d)\n", reading.eventId, status);
            replayBufferedBodies();
            break;
        case SendOutcome::Rejected:
            Serial.printf("[edge] rejected %s (%d), resending the same body cannot succeed\n", reading.eventId, status);
            break;
        case SendOutcome::Retry:
            Serial.printf("[edge] retry %s (%d)\n", reading.eventId, status);
            TelemetryBuffer::store(String(body));
            break;
    }
}

void CollarDevice::replayBufferedBodies() const {
    String stored;
    int sent = 0;
    while (wifi_.canTransmit() && TelemetryBuffer::retrieveNext(stored)) {
        if (post(stored.c_str()) == SendOutcome::Retry) {
            // Stopping at the first failure keeps an unreachable edge from being hammered.
            TelemetryBuffer::store(stored);
            break;
        }
        ++sent;
    }
    if (sent > 0) {
        Serial.printf("[buffer] sent %d buffered readings\n", sent);
    }
}

void CollarDevice::maintainNetworkServices() const {
    const bool connected = wifi_.isConnected();
    if (connected != wasConnected_) {
        wasConnected_ = connected;
        if (connected) {
            Serial.printf("[wifi] connected, IP %s\n", wifi_.getLocalIpAddress().toString().c_str());
        } else {
            Serial.println("[wifi] disconnected");
        }
    }
    if (connected && !ntpStarted_) {
        // Started once: the call waits up to 5 s for the first sync, and SNTP keeps the clock current afterwards.
        ntpStarted_ = true;
        Serial.println("[clock] NTP sync started");
        TimeSynchronizationDriver::initialize(CollarConfig::kTimeZone, CollarConfig::kNtpServer);
    }
    if (sleepPending_) {
        enterRestSleep();
    }
}

// Runs after the reading before sleep has been handled, so no packet is left in the queue.
void CollarDevice::enterRestSleep() const {
    const uint32_t sleepMs = power_.sleepIntervalMs();
    Serial.printf("[power] resting, sleeping for %lu s\n", static_cast<unsigned long>(sleepMs / 1000));
    wifi_.disconnect();
    esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(CollarConfig::kMotionWakePin), 1);
    esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(sleepMs) * 1000ULL);
    // Deep sleep cuts the UART, so the log line has to leave the transmit FIFO first.
    Serial.flush();
    esp_deep_sleep_start();
}

void CollarDevice::handleSerialLine(const String& line) {
    static constexpr char kSleepIntervalCommand[] = "sleep-interval ";
    if (!line.startsWith(kSleepIntervalCommand)) {
        return;
    }
    const auto requestedMs = static_cast<uint32_t>(strtoul(line.c_str() + sizeof(kSleepIntervalCommand) - 1, nullptr, 10));
    if (power_.applySleepInterval(requestedMs)) {
        storeSleepInterval(requestedMs);
        Serial.printf("[power] sleep interval set to %lu ms\n", static_cast<unsigned long>(requestedMs));
    } else {
        Serial.printf("[power] rejected sleep interval %lu, keeping %lu\n", static_cast<unsigned long>(requestedMs),
                      static_cast<unsigned long>(power_.sleepIntervalMs()));
    }
}
