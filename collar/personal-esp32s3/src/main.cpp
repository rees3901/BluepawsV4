// Personal XIAO ESP32-S3 firmware. Canonical V4 sources are consumed unchanged.
#include <Arduino.h>
#include <SPI.h>
#include <RadioLib.h>
#include <TinyGPSPlus.h>
#include <BLEDevice.h>
#include <BLEAdvertising.h>
#include <Preferences.h>
#include <esp_sleep.h>
#include <esp_bt.h>
#include <driver/rtc_io.h>
#include <sys/time.h>
#include "hardware.h"
#include "personal_policy.h"
#include "gnss_recovery.h"
#include "gnss_accuracy.h"
#include "finder_flash.h"
#include "user_gestures.h"
#include "led_schedule.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>

#ifdef PERSONAL_COMPILE_CHECK
constexpr uint16_t PERSONAL_DEVICE_ID = 0xFFE1;
static const uint8_t PERSONAL_HMAC_KEY[32] = {};
#else
#include <personal_config.h>
#endif
static_assert(PERSONAL_DEVICE_ID > 0 && PERSONAL_DEVICE_ID < 0xFFFF && (PERSONAL_DEVICE_ID & 15), "Invalid collar ID");
static_assert(sizeof(PERSONAL_HMAC_KEY) == 32, "HMAC key must be 32 bytes");
#ifndef PERSONAL_HOME_BLE_ADDRESS
#define PERSONAL_HOME_BLE_ADDRESS ""
#endif
#ifndef PERSONAL_D1_LED
#define PERSONAL_D1_LED 0
#endif

namespace {
SPIClass radioSPI(HSPI);
SX1262 radio = new Module(RADIO_NSS, RADIO_DIO1, RADIO_RST, RADIO_BUSY, radioSPI);
HardwareSerial gnssSerial(1);
TinyGPSPlus gps;
personal::NmeaDiagnostics nmea;
Preferences prefs;
constexpr uint32_t STATE_MAGIC = 0x42505031;
struct DurableState {
    uint32_t magic = STATE_MAGIC;
    uint8_t profile = PROFILE_NORMAL;
    uint8_t cursor = 0;
    uint16_t owner = PERSONAL_DEVICE_ID;
    uint32_t lostUntil = 0;
    // Preserve the old 16 x 32-byte cache footprint for NVS upgrades and rollback.
    uint32_t cacheMagic = 0;
    bluepaws::v3::Applied applied[16]{};
    uint8_t reserved[380] = {};
} state;
static_assert(sizeof(DurableState) == 524, "Preserve field NVS layout");
struct RetainedState {
    uint32_t magic = STATE_MAGIC;
    uint32_t nextSequence = 0, sequenceEnd = 0;
    uint32_t fixTime = 0;
    int32_t lat = 0, lon = 0;
    uint32_t homeCycles = 0;
    uint8_t misses = 2;
    uint8_t satellites = 255;
    uint16_t accuracyMetres = 0;
    bool home = false;
} ;
RTC_DATA_ATTR RetainedState retained;
RTC_DATA_ATTR uint32_t scheduledWakeUtc = 0;
RTC_DATA_ATTR personal::LedSchedule ledSchedule;
bool radioReady = false, gpsRunning = false, freshFix = false, gpsFailed = false;
bool bleReady = false, bootReport = true, buttonReport = false;
uint32_t lostStartedMs = 0;
using bluepaws::v3::Type;
bool wakePresencePending = true;
uint32_t presenceRequests = 0;
personal::FinderFlash finder;
QueueHandle_t buttonEvents = nullptr;
volatile bool gestureBusy = false;
uint32_t buttonRequests = 0;
void pollButton(void* arg) {
    personal::UserGestures gestures;
    gestures.begin(bool(uintptr_t(arg)), millis());
    for (;;) {
        auto event = gestures.tick(digitalRead(USER_BUTTON) == LOW, millis());
        if (event != personal::Gesture::None) xQueueSend(buttonEvents, &event, portMAX_DELAY);
        gestureBusy = gestures.busy();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
void serviceButton();
void serviceLedSchedule();
constexpr int FINDER_PIN = 2; // XIAO D1, opt-in for this specific assembly.
void startFinder(uint8_t pattern, uint8_t count = 3) {
#if PERSONAL_D1_LED
    if (pattern == BUZZER_OFF) {
        finder.stop(); digitalWrite(FINDER_PIN, LOW);
        Serial.println("[FINDER LED] off");
    } else if (pattern == BUZZER_CHIRP) {
        finder.start(millis(), count);
        Serial.printf("[FINDER LED] %u flash(es) queued; one cycle only\n", count);
    } else Serial.println("[FINDER LED] unsupported pattern; only OFF/CHIRP supported");
#endif
}
void tickFinder() {
#if PERSONAL_D1_LED
    const bool wasActive = finder.active();
    digitalWrite(FINDER_PIN, finder.tick(millis()) ? HIGH : LOW);
    if (wasActive && !finder.active()) Serial.println("[FINDER LED] flashes complete; off");
    // Local bench control works without satellite UTC; not a remote protocol.
    static char input[24]; static uint8_t used = 0;
    while (Serial.available()) {
        const char c = char(Serial.read());
        if (c == '\n' || c == '\r') {
            input[used] = 0;
            if (!strcmp(input,"led flash")) startFinder(BUZZER_CHIRP);
            else if (!strcmp(input,"led off")) startFinder(BUZZER_OFF);
            used = 0;
        } else if (used < sizeof(input)-1) input[used++] = c;
        else used = 0;
    }
#endif
}
uint32_t utc() {
    const time_t value = time(nullptr);
    return value >= 1704067200 && value < 4102444800LL ? uint32_t(value) : 0;
}
void fatal(const char* message) {
    Serial.println(message);
    // Fail closed: do not transmit, initialise other hardware or silently reset NVS.
    while (true) delay(1000);
}
void saveState() {
    if (prefs.putBytes("led", &ledSchedule, sizeof(ledSchedule)) != sizeof(ledSchedule)) fatal("[LED] Save failed; stopped");
    if (prefs.putBytes("state", &state, sizeof(state)) != sizeof(state)) fatal("[STATE] Save failed; stopped");
}
#ifndef PERSONAL_SEQUENCE_START
#define PERSONAL_SEQUENCE_START 1
#endif
static_assert(PERSONAL_SEQUENCE_START > 0 && PERSONAL_SEQUENCE_START <= 65535,
              "Replacement sequence must fit the existing packet contract");
uint16_t nextSequence() {
    // Reserve blocks before use: a cold reset skips the unused block, never reuses it.
    if (retained.nextSequence >= retained.sequenceEnd) {
        uint32_t start = prefs.getUInt("seqEnd", PERSONAL_SEQUENCE_START);
        retained.nextSequence = start;
        retained.sequenceEnd = start + 64;
        if (prefs.putUInt("seqEnd", retained.sequenceEnd) != sizeof(uint32_t)) fatal("[STATE] Sequence reservation failed");
    }
    return uint16_t(retained.nextSequence++);
}
void applyProfile(uint8_t profile) {
    if (profile == PROFILE_LOST && state.profile != PROFILE_LOST) ledSchedule.enterLost();
    state.profile = profile;
    state.lostUntil = profile == PROFILE_LOST && utc() ? utc() + LOST_MODE_MAX_DURATION_S : 0;
    lostStartedMs = millis();
    retained.homeCycles = 0;
    if (radioReady) radio.setOutputPower(bp_profile_config(bp_profile_t(profile))->tx_power_dBm);
}
void serviceButton() {
    personal::Gesture event;
    while (buttonEvents && xQueueReceive(buttonEvents, &event, 0) == pdTRUE) {
        if (event == personal::Gesture::Single) {
            Serial.println("[BUTTON] single: seven rapid flashes only");
            startFinder(BUZZER_CHIRP, 7);
        } else {
            if (event == personal::Gesture::Long) {
                applyProfile(state.profile == PROFILE_LOST ? PROFILE_ACTIVE : PROFILE_LOST);
                saveState();
                Serial.printf("[BUTTON] 3s hold: %s\n", bp_profile_name(bp_profile_t(state.profile)));
            } else Serial.println("[BUTTON] double: requested GPS/report");
            buttonReport = true; ++buttonRequests;
        }
    }
}
void serviceLedSchedule() {
#if PERSONAL_D1_LED
    if (ledSchedule.due(utc(), state.profile == PROFILE_LOST)) {
        startFinder(BUZZER_CHIRP, 7);
        Serial.printf("[LED SCHEDULE] seven flashes; next cycle in %us\n", ledSchedule.until ? ledSchedule.intervalSeconds : 60);
    }
#endif
}
void enforceLostTimeout() {
    if (state.profile != PROFILE_LOST) return;
    if ((state.lostUntil && utc() >= state.lostUntil) || millis() - lostStartedMs >= LOST_MODE_MAX_DURATION_S * 1000UL) {
        applyProfile(LOST_MODE_FALLBACK);
        saveState();
    }
}
void startGps() {
    if (gpsRunning) return;
    gps = TinyGPSPlus();
    nmea = personal::NmeaDiagnostics();
    digitalWrite(GNSS_WAKE, HIGH);
    const uint32_t powering = millis();
    while (millis() - powering < 500) { serviceButton(); tickFinder(); delay(5); }
    gnssSerial.begin(GNSS_BAUD, SERIAL_8N1, GNSS_RX, GNSS_TX);
    gpsRunning = true;
}
void stopGps(uint16_t seconds) {
    if (gpsRunning) {
        // L76K CASIC timed standby. WAKE_UP remains low for the sleep period.
        char body[24], sentence[32]; uint8_t checksum = 0;
        snprintf(body, sizeof(body), "PCAS12,%u", seconds);
        for (const char* p = body; *p; ++p) checksum ^= uint8_t(*p);
        snprintf(sentence, sizeof(sentence), "$%s*%02X\r\n", body, checksum);
        gnssSerial.print(sentence);
        gnssSerial.flush();
        delay(30);
        gnssSerial.end();
        gpsRunning = false;
    }
    pinMode(GNSS_TX, OUTPUT);
    digitalWrite(GNSS_TX, LOW);
    digitalWrite(GNSS_WAKE, LOW);
}
void pumpGps() {
    serviceButton(); serviceLedSchedule(); tickFinder();
    if (!gpsRunning) return;
    while (gnssSerial.available()) {
        const char c = char(gnssSerial.read());
        gps.encode(c); nmea.feed(c);
        if (nmea.txtReady) {
            Serial.printf("[NMEA TXT] %s\n", nmea.txt); nmea.txtReady=false;
        }
    }
    if (gps.date.isValid() && gps.time.isValid() && gps.date.age() < 2000 && gps.time.age() < 2000 &&
        gps.date.year() >= 2024 && gps.date.year() <= 2099 && gps.date.month() >= 1 && gps.date.month() <= 12 &&
        gps.date.day() >= 1 && gps.date.day() <= 31 && gps.time.hour() < 24 && gps.time.minute() < 60 && gps.time.second() < 60) {
        const uint32_t value = bp_gps_to_unix(gps.date.year(), gps.date.month(), gps.date.day(),
                                            gps.time.hour(), gps.time.minute(), gps.time.second());
        if (!utc() || abs(int64_t(utc()) - value) > 2) {
            timeval tv{time_t(value), 0}; settimeofday(&tv, nullptr);
        }
    }
}
bool usableFix() {
    return utc() && gps.location.isValid() && gps.location.age() < 2000 &&
           gps.satellites.isValid() && gps.satellites.age() < 2000 && gps.satellites.value() >= 4 &&
           gps.hdop.isValid() && gps.hdop.age() < 2000 && gps.hdop.hdop() <= 5.0;
}
void acquireGps(bool cold) {
    const uint32_t begin = millis();
    personal::GnssAttempt attempt(begin);
    startGps();
    // An old collar fix does not prove the receiver retained its ephemeris.
    // Keep the same quality gate, allow recovery on every attempt, stop at 60s.
    Serial.printf("[GNSS] attempt=%s limit=60s stable=10s; receiver start type unknown\n",
                  cold ? "boot/first-fix" : "wake/recovery");
    uint32_t diagnosticAt = begin, firstNmeaMs = UINT32_MAX, firstGoodMs = UINT32_MAX;
    freshFix = false;
    while (!attempt.expired(millis())) {
        pumpGps();
        const uint32_t now=millis();
        if (nmea.valid && firstNmeaMs==UINT32_MAX) firstNmeaMs=now-begin;
        const bool good=usableFix();
        if (good && firstGoodMs==UINT32_MAX) firstGoodMs=now-begin;
        if (now-diagnosticAt>=5000) {
            diagnosticAt=now;
            Serial.printf("[NMEA] t=%lus valid=%lu bad=%lu GGA=%lu quality=%d GSA=%lu type=%d RMC=%c GSV=%lu visible(last)=%d maxSNR=%d used=%lu HDOP=%.2f locAge=%lu good=%d\n",
                (now-begin)/1000,nmea.valid,nmea.bad,nmea.gga,nmea.quality,nmea.gsa,nmea.fixType,
                nmea.rmcStatus,nmea.gsv,nmea.visible,nmea.maxSnr,gps.satellites.value(),gps.hdop.hdop(),gps.location.age(),good);
        }
        if (attempt.accept(good,now)) {
                retained.lat = int32_t(llround(gps.location.lat() * 1e7));
                retained.lon = int32_t(llround(gps.location.lng() * 1e7));
                retained.fixTime = utc();
                retained.satellites = uint8_t(min(gps.satellites.value(), uint32_t(254)));
                retained.accuracyMetres = personal::estimatedAccuracyMetres(gps.hdop.hdop());
                freshFix = true;
                break;
        }
        delay(10);
    }
    gpsFailed = !freshFix;
    Serial.printf("[GNSS] elapsed=%lums firstNMEA=%lums firstGood=%lums (4294967295=none)\n",
        millis()-begin,firstNmeaMs,firstGoodMs);
    Serial.printf("[GNSS] %s; UTC %s; chars=%lu sats=%lu HDOP=%.2f\n",
        freshFix ? "fresh fix" : "no fresh fix", utc() ? "valid" : "unavailable",
        gps.charsProcessed(), gps.satellites.value(), gps.hdop.hdop());
}
void initBle() {
    if (bleReady) return;
    BLEDevice::init("BluePaws personal collar");
    bleReady = true;
    Serial.printf("[BLE DIAG] controller=%d (2=enabled); antenna continuity unmeasured\n",
        int(esp_bt_controller_get_status()));
}
bool scanHome() {
    initBle();
    BLEDevice::getAdvertising()->stop();
    auto* scan = BLEDevice::getScan();
    scan->setActiveScan(true);
    scan->setInterval(160);
    scan->setWindow(80);
    // Async BLE scan keeps gestures and LED timing serviced during discovery.
    const bool scanStartedOk = scan->start(BLE_SCAN_DURATION_S, [](BLEScanResults) {}, false);
    Serial.printf("[BLE DIAG] scan_start=%u duration=%us gate=-90dBm address_filter=%u\n",
        scanStartedOk, BLE_SCAN_DURATION_S, strlen(PERSONAL_HOME_BLE_ADDRESS) != 0);
    const uint32_t scanStarted = millis();
    while (millis() - scanStarted < BLE_SCAN_DURATION_S * 1000UL + 100) {
        pumpGps(); delay(5);
    }
    auto results = scan->getResults();
    bool seen = false;
    int strongest = -127, strongestHome = -127;
    unsigned homeCandidates = 0, weakHome = 0, filteredHome = 0;
    for (int i = 0; i < results.getCount(); ++i) {
        auto device = results.getDevice(i);
        strongest = max(strongest, device.getRSSI());
        if (!device.haveName() || device.getName() != BLE_HOME_BEACON_NAME) continue;
        ++homeCandidates;
        strongestHome = max(strongestHome, device.getRSSI());
        if (device.getRSSI() < -90) { ++weakHome; continue; }
        if (strlen(PERSONAL_HOME_BLE_ADDRESS) && strcasecmp(device.getAddress().toString().c_str(), PERSONAL_HOME_BLE_ADDRESS)) { ++filteredHome; continue; }
        Serial.printf("[BLE] Home beacon %s RSSI=%d\n", device.getAddress().toString().c_str(), device.getRSSI());
        seen = true;
    }
    // Aggregate nearby RF evidence without logging other devices' names/MACs.
    Serial.printf("[BLE DIAG] devices=%d strongest=%ddBm home_candidates=%u home_strongest=%ddBm weak=%u filtered=%u (-127=none)\n",
        results.getCount(), strongest, homeCandidates, strongestHome, weakHome, filteredHome);
    scan->clearResults();
    if (seen) { retained.home = true; retained.misses = 0; }
    else if (++retained.misses >= 2) { retained.misses = 2; retained.home = false; retained.homeCycles = 0; }
    Serial.printf("[BLE] seen=%u home=%u missed=%u\n", seen, retained.home, retained.misses);
    return seen;
}
void advertiseFind() {
    initBle();
    char name[20]; snprintf(name, sizeof(name), "%s%04X", BLE_FIND_BEACON_PREFIX, PERSONAL_DEVICE_ID);
    BLEAdvertisementData data;
    data.setFlags(ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT);
    data.setName(name);
    auto* adv = BLEDevice::getAdvertising();
    adv->setAdvertisementData(data);
    adv->setMinInterval(320); adv->setMaxInterval(320);
    adv->start();
}
namespace link3 = bluepaws::v3;
bool verifyHub(uint16_t id, const uint8_t* data, size_t n) {
    if (id != link3::wio) return false;
    uint8_t tag[8];
    bp_hmac_sha256_truncated8(PERSONAL_HMAC_KEY, 32, data, n, tag);
    uint8_t diff = 0;
    for (unsigned i = 0; i < sizeof(tag); ++i) diff |= tag[i] ^ data[n+i];
    return !diff;
}

bool applyCommand(const link3::Payload& m) {
    if (state.cacheMagic != 0x5633434D) {
        for (auto& item : state.applied) item = {};
        state.cacheMagic = 0x5633434D;
        state.cursor = 0;
    }
    for (const auto& item : state.applied)
        if (item.seq == m.sequence)
            return item.matches(m) && (m.action != link3::Profile || m.value == state.profile);

    switch (m.action) {
        case link3::Profile:
            applyProfile(m.value);
            break;
        case link3::Flash:
            if (!PERSONAL_D1_LED) return false;
            startFinder(BUZZER_CHIRP, 7);
            break;
        case link3::Repeat:
            if (!PERSONAL_D1_LED || !ledSchedule.repeat(utc(), m.duration, m.interval)) return false;
            serviceLedSchedule();
            break;
        case link3::Stop:
            if (!PERSONAL_D1_LED) return false;
            ledSchedule.stop();
            startFinder(BUZZER_OFF);
            break;
        case link3::ForceReport:
            buttonReport = true;
            ++buttonRequests;
            break;
        case link3::Status: break;
        default: return false;
    }
    state.applied[state.cursor++ % 16] = {m.sequence,m.duration,m.interval,m.action,m.value};
    saveState();
    return true;
}

void listenForHub(uint16_t seq) {
    const uint32_t start = millis();
    bool received = false;
    if (radio.startReceive() != RADIOLIB_ERR_NONE) return;
    while (millis() - start < link3::windowMs) {
        pumpGps();
        enforceLostTimeout();
        delay(5);
        if (!digitalRead(RADIO_DIO1)) continue;
        link3::Frame bytes{};
        link3::Payload m{};
        if (radio.getPacketLength() == sizeof(bytes) &&
            radio.readData(bytes, sizeof(bytes)) == RADIOLIB_ERR_NONE &&
            link3::decode(bytes, sizeof(bytes), verifyHub, m) &&
            link3::downlink(m, PERSONAL_DEVICE_ID, seq)) {
            if (m.type == Type::Ack) {
                received = true;
                Serial.printf("[V3] Hub received %u\n", seq);
            } else if (applyCommand(m)) {
                auto ack = link3::reply(m, nextSequence());
                ack.action = m.action;
                ack.value = m.value;
                ack.profile = state.profile;
                ack.status = state.profile == PROFILE_LOST ? STATUS_LOST :
                    retained.home ? STATUS_HOME : STATUS_OUT_AND_ABOUT;
                delay(120);
                if (link3::encode(ack, PERSONAL_HMAC_KEY, bytes)) {
                    const int result = radio.transmit(bytes, sizeof(bytes));
                    Serial.printf("[V3] Applied command %u ACK TX=%d\n", m.sequence, result);
                }
                return;
            }
        }
        if (radio.startReceive() != RADIOLIB_ERR_NONE) break;
    }
    radio.standby();
    if (!received) Serial.println("[V3] No hub receipt");
}

void sendReport(Type type, bool homeSeen) {
    if (!radioReady) return;
    bluepaws::v3::Frame bytes{};
    const uint16_t seq = nextSequence();
    if (!personal::report(bytes, PERSONAL_HMAC_KEY, PERSONAL_DEVICE_ID, seq, type,
                          state.profile, retained.home, homeSeen, gpsFailed, utc(),
                          {retained.fixTime, retained.lat, retained.lon,
                           retained.accuracyMetres, retained.satellites})) {
        Serial.println("[RADIO] Invalid V3 report suppressed");
        return;
    }
    radio.standby();
    bool clear = false;
    for (int i = 0; i < LORA_LBT_RETRIES; ++i) {
        if (radio.scanChannel() == RADIOLIB_CHANNEL_FREE) { clear = true; break; }
        delay(random(LORA_LBT_BACKOFF_MIN, LORA_LBT_BACKOFF_MAX));
    }
    const int16_t result = clear ? radio.transmit(bytes, sizeof(bytes)) : RADIOLIB_LORA_DETECTED;
    if (result == RADIOLIB_ERR_NONE) listenForHub(seq);
    Serial.printf("[RADIO] V3 seq=%u type=%u bytes=%u result=%d\n",
                  seq, unsigned(type), unsigned(sizeof(bytes)), result);
}
void sleepFor(uint16_t seconds, bool preserveCadence = false) {
    // Finish a pending gesture/feedback before sleep; never swallow a report request.
    do { serviceButton(); tickFinder(); delay(5); }
    while (gestureBusy || finder.active() || uxQueueMessagesWaiting(buttonEvents));
    if (buttonReport) return;
    const uint32_t now = utc();
    if (!preserveCadence) scheduledWakeUtc = now ? now + seconds : 0;
#if PERSONAL_D1_LED
    const uint32_t ledWake = ledSchedule.wake(now, state.profile == PROFILE_LOST);
    if (ledWake) seconds = uint16_t(min(uint32_t(seconds), ledWake - now));
#endif
    finder.stop();
#if PERSONAL_D1_LED
    digitalWrite(FINDER_PIN, LOW); // External LED off throughout sleep.
    gpio_hold_en(gpio_num_t(FINDER_PIN));
#endif
    stopGps(seconds);
    if (radioReady) radio.sleep(false);
    if (bleReady) BLEDevice::deinit(false);
    bleReady = false;
    digitalWrite(USER_LED, LOW);
    gpio_hold_en(gpio_num_t(GNSS_WAKE));
    gpio_hold_en(gpio_num_t(GNSS_TX));
    gpio_deep_sleep_hold_en();
    esp_sleep_enable_timer_wakeup(uint64_t(seconds) * 1000000ULL);
    // Held gestures finish above. Always arm wake to catch a press at the sleep boundary.
    rtc_gpio_pullup_en(gpio_num_t(USER_BUTTON));
    rtc_gpio_pulldown_dis(gpio_num_t(USER_BUTTON));
    esp_sleep_enable_ext0_wakeup(gpio_num_t(USER_BUTTON), 0);
    Serial.printf("[SLEEP] %us\n", seconds);
    Serial.flush();
    esp_deep_sleep_start();
}
} // namespace

void setup() {
    Serial.begin(115200);
#ifdef PERSONAL_COMPILE_CHECK
    fatal("Compile-check image: hardware disabled");
#endif
    uint8_t keyBits = 0; for (uint8_t b : PERSONAL_HMAC_KEY) keyBits |= b;
    if (!keyBits) fatal("[AUTH] Missing HMAC key");
    gpio_deep_sleep_hold_dis();
#if PERSONAL_D1_LED
    gpio_hold_dis(gpio_num_t(FINDER_PIN));
    digitalWrite(FINDER_PIN, LOW);
    pinMode(FINDER_PIN, OUTPUT);
    Serial.println("[FINDER LED] D1/GPIO2 active-high; idle off");
#endif
    gpio_hold_dis(gpio_num_t(GNSS_WAKE)); gpio_hold_dis(gpio_num_t(GNSS_TX));
    rtc_gpio_deinit(gpio_num_t(USER_BUTTON));
    pinMode(USER_BUTTON, INPUT_PULLUP); pinMode(USER_LED, OUTPUT);
    pinMode(GNSS_WAKE, OUTPUT); digitalWrite(GNSS_WAKE, LOW);
    const auto wake = esp_sleep_get_wakeup_cause();
    const bool deepWake = wake == ESP_SLEEP_WAKEUP_TIMER || wake == ESP_SLEEP_WAKEUP_EXT0;
    if (!deepWake || retained.magic != STATE_MAGIC) retained = RetainedState{};
    bootReport = !deepWake;
    buttonReport = false;
    if (!prefs.begin("bp-personal", false)) fatal("[STATE] Cannot open NVS");
    const size_t stored = prefs.getBytesLength("state");
    if (stored) {
        if (stored != sizeof(state) || prefs.getBytes("state", &state, sizeof(state)) != sizeof(state) ||
            state.magic != STATE_MAGIC || state.owner != PERSONAL_DEVICE_ID || state.profile > PROFILE_LOST)
            fatal("[STATE] Invalid or different-device state; explicit reprovision required");
    }
    if (!deepWake && prefs.getBytesLength("led") == sizeof(ledSchedule))
        prefs.getBytes("led", &ledSchedule, sizeof(ledSchedule));
    // After power loss, an unknown clock cannot safely extend a lost-mode timer.
    if (state.profile == PROFILE_LOST && (!utc() || !state.lostUntil || utc() >= state.lostUntil)) {
        applyProfile(LOST_MODE_FALLBACK); saveState();
    }
    lostStartedMs = millis();
    buttonEvents = xQueueCreate(8, sizeof(personal::Gesture));
    if (!buttonEvents) fatal("[BUTTON] queue allocation failed");
    const bool buttonWake = wake == ESP_SLEEP_WAKEUP_EXT0;
    gestureBusy = buttonWake || digitalRead(USER_BUTTON) == LOW;
    if (xTaskCreate(pollButton, "user-button", 2048,
        reinterpret_cast<void*>(uintptr_t(gestureBusy)), 1, nullptr) != pdPASS)
        fatal("[BUTTON] task allocation failed");
    Serial.printf("[PERSONAL] collar=%u hub=%04X profile=%s; real GNSS, LoRa only\n",
        PERSONAL_DEVICE_ID, personal::wioDestination, bp_profile_name(bp_profile_t(state.profile)));
    radioSPI.begin(RADIO_SCK, RADIO_MISO, RADIO_MOSI, RADIO_NSS);
    const int16_t result = radio.begin(LORA_FREQUENCY, LORA_BANDWIDTH, LORA_SPREADING,
        LORA_CODING_RATE, LORA_SYNC_WORD, bp_profile_config(bp_profile_t(state.profile))->tx_power_dBm,
        LORA_PREAMBLE_LEN);
    radioReady = result == RADIOLIB_ERR_NONE;
    Serial.printf("[RADIO] Init result=%d\n", result);
    if (!radioReady) { Serial.printf("[RADIO] Init failed %d\n", result); sleepFor(60); }
    if (radio.setCRC(LORA_CRC_ENABLED) != RADIOLIB_ERR_NONE) { radioReady = false; sleepFor(60); }
    startFinder(BUZZER_CHIRP, 4); // Visible feedback on every hardware wake.
    // Every hardware wake, including a button flicker or LED-only timer,
    // announces presence before any return to sleep or BLE/GNSS acquisition.
    sendReport(Type::Wake, false);
    wakePresencePending = false;
    presenceRequests = buttonRequests;
    if (buttonWake) {
        // After wake presence, a single tap resumes the scheduled sleep.
        do { serviceButton(); tickFinder(); delay(5); }
        while (gestureBusy || finder.active() || uxQueueMessagesWaiting(buttonEvents));
        if (!buttonReport) {
            const uint32_t now = utc();
            if (!scheduledWakeUtc || !now || scheduledWakeUtc > now) {
                const uint16_t remaining = scheduledWakeUtc && now
                    ? uint16_t(min(scheduledWakeUtc - now, uint32_t(65535)))
                    : bp_profile_config(bp_profile_t(state.profile))->sleep_interval_s;
                sleepFor(remaining, true);
            }
        }
    }
    if (wake == ESP_SLEEP_WAKEUP_TIMER && scheduledWakeUtc && utc() && utc() < scheduledWakeUtc) {
        serviceLedSchedule();
        while (finder.active()) { serviceButton(); tickFinder(); delay(5); }
        if (!buttonReport && utc() < scheduledWakeUtc)
            sleepFor(uint16_t(min(scheduledWakeUtc - utc(), uint32_t(65535))), true);
    }

}

void loop() {
    serviceButton(); enforceLostTimeout();
    const uint32_t cycleStart = millis();
    freshFix = false; gpsFailed = false;
    if (wakePresencePending || (buttonReport && buttonRequests != presenceRequests)) {
        // Presence precedes BLE/GNSS work. Timestamp zero explicitly means no
        // collar UTC yet; Wio reception establishes liveness.
        sendReport(Type::Wake, false);
        wakePresencePending = false;
        presenceRequests = buttonRequests;
    }
    const bool seen = state.profile == PROFILE_LOST ? false : scanHome();
    // Count scheduled Home wakes, including the first missed-beacon scan.
    // Hysteresis retains Home for that scan; it must not suppress the check-in.
    if (retained.home) ++retained.homeCycles;
    const auto* profile = bp_profile_config(bp_profile_t(state.profile));
    const bool lost = state.profile == PROFILE_LOST;
    // Home suppression is safe only after at least one real position exists.
    const bool gnssDue = bootReport || buttonReport || !utc() || !retained.fixTime || !retained.home || lost ||
        (retained.home && retained.homeCycles % profile->home_gnss_refresh_ratio == 0);
    if (lost) advertiseFind();
    if (gnssDue) acquireGps(bootReport || !retained.fixTime);
    if (state.profile == PROFILE_LOST && !state.lostUntil && utc()) {
        const uint32_t spent = (millis() - lostStartedMs) / 1000;
        state.lostUntil = utc() + (spent < LOST_MODE_MAX_DURATION_S ? LOST_MODE_MAX_DURATION_S - spent : 0);
        saveState();
    }
    // Personal collars check in on every scheduled Home wake in every profile.
    // Keep the canonical profile table unchanged; Power Save still sleeps 30m.
    // Confirm the current home scan separately from provisional wake presence.
    const bool reportDue = bootReport || buttonReport || lost || gnssDue || retained.home;
    // No build-time or invented timestamps: wait for GNSS time on first boot.
    const uint32_t servicedRequests = buttonRequests;
    if (reportDue && (utc() || (retained.home && !gnssDue))) {
        const Type type = buttonReport ? Type::Requested :
            retained.home && !gnssDue ? Type::Wake : Type::Report;
        sendReport(type, seen);
        bootReport = false;
    } else if (!utc()) Serial.println("[TIME] Report suppressed until GNSS UTC is available");
    serviceButton();
    buttonReport = buttonRequests != servicedRequests;
    if (buttonReport) return;
    enforceLostTimeout();
    profile = bp_profile_config(bp_profile_t(state.profile));
    if (state.profile != PROFILE_LOST) { sleepFor(profile->sleep_interval_s); return; }
    advertiseFind();
    // Lost mode keeps GNSS running, with bounded reporting and a two-hour exit.
    while (millis() - cycleStart < LOST_MODE_CYCLE_INTERVAL_S * 1000UL) {
        pumpGps(); enforceLostTimeout();
        if (buttonReport || state.profile != PROFILE_LOST) break;
        digitalWrite(USER_LED, (millis() % 2000) < 100 ? HIGH : LOW);
        delay(20);
    }
}
