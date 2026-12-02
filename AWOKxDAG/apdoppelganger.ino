// AxD — focused, passive AP clock comparison on one C5.
// A conflicting beacon clock is evidence of a possible concurrent transmitter,
// not proof of who transmitted it. The selected AP's RF channel stays fixed.

#include <atomic>
#include <new>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include "beacon_clock.h"

namespace {

constexpr char kApDoppelCsvPath[] = "/awokxdag/ap_doppelganger.csv";
constexpr uint32_t kApDoppelRedrawMs = 500;
constexpr uint64_t kApDoppelMaxTimestampGapUs = 30000000ULL;
constexpr int kApDoppelQueueSlots = 64;
constexpr int kApDoppelEvidenceSlots = 32;
constexpr int kApDoppelMaxPerTick = 32;

struct ApDoppelQueuedSample {
  BeaconClock::Sample sample;
  uint32_t timebaseEpoch;
};

// These buffers are only needed while this tool owns the radio. Keeping them
// in internal BSS costs over 7 KB of DMA-capable RAM even during wardriving,
// where the resident Wi-Fi and BLE controllers need that memory to coexist.
struct ApDoppelStorage {
  ApDoppelQueuedSample queue[kApDoppelQueueSlots];
  BeaconClock::Detector detector;
  BeaconClock::Sample recent[kApDoppelEvidenceSlots];
};

ApDoppelStorage* apDoppelStorage = nullptr;
std::atomic<uint8_t> apDoppelHead{0};
std::atomic<uint8_t> apDoppelTail{0};
std::atomic<uint32_t> apDoppelDropped{0};
std::atomic<bool> apDoppelCaptureEnabled{false};
std::atomic<uint32_t> apDoppelCallbacksInFlight{0};
BeaconClock::Evidence apDoppelEvidence = {};
uint8_t apDoppelRecentHead = 0;
uint8_t apDoppelRecentCount = 0;
bool apDoppelHasEvidence = false;
uint32_t apDoppelAlerts = 0;
uint32_t apDoppelBeacons = 0;
uint32_t apDoppelStartMs = 0;
uint32_t apDoppelLastDrawMs = 0;
uint32_t apDoppelLastTelemetryMs = 0;
bool apDoppelLogReady = false;
uint8_t apDoppelBssid[6] = {0};
uint8_t apDoppelChannel = 0;
String apDoppelSsid;

// Only the Wi-Fi callback touches these fields. The main loop observes the
// epoch carried with each queued sample and resets the detector after a gap.
bool apDoppelHaveRxClock = false;
uint32_t apDoppelLastRawRxUs = 0;
uint64_t apDoppelLastCallbackUs = 0;
uint64_t apDoppelExtendedRxUs = 0;
uint32_t apDoppelTimebaseEpoch = 0;
uint32_t apDoppelProcessedEpoch = 0;

void apDoppelNotify(const char* line) {
  Serial.println(line);
#ifdef AWOK_HEADLESS
  bridgeNotifyResult(kSourceApDoppelganger,
                     reinterpret_cast<const uint8_t*>(line), strlen(line));
#endif
}

struct ApDoppelCallbackExit {
  ~ApDoppelCallbackExit() {
    apDoppelCallbacksInFlight.fetch_sub(1, std::memory_order_release);
  }
};

bool apDoppelWaitForCallback() {
  const uint32_t started = millis();
  while (apDoppelCallbacksInFlight.load(std::memory_order_acquire) != 0 &&
         millis() - started < 250) {
    delay(1);
  }
  return apDoppelCallbacksInFlight.load(std::memory_order_acquire) == 0;
}

bool apDoppelPauseCapture() {
  apDoppelCaptureEnabled.store(false, std::memory_order_release);
  esp_wifi_set_promiscuous(false);
  return apDoppelWaitForCallback();
}

bool apDoppelEnsureStorage() {
  if (apDoppelStorage) return true;
  void* memory = heap_caps_malloc(sizeof(ApDoppelStorage),
                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!memory) {
    memory = heap_caps_malloc(sizeof(ApDoppelStorage),
                              MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  }
  if (!memory) return false;
  apDoppelStorage = new (memory) ApDoppelStorage();
  return true;
}

void apDoppelReleaseStorage() {
  if (!apDoppelStorage ||
      apDoppelCaptureEnabled.load(std::memory_order_acquire) ||
      apDoppelCallbacksInFlight.load(std::memory_order_acquire) != 0) return;
  apDoppelStorage->~ApDoppelStorage();
  heap_caps_free(apDoppelStorage);
  apDoppelStorage = nullptr;
}

bool apDoppelOpenLog(const char* sessionEvent) {
  if (!ensureSdCard()) return false;
  File file = SD.open(kApDoppelCsvPath, FILE_APPEND);
  if (!file) return false;
  if (file.size() == 0) {
    file.println("uptime_ms,event,bssid,ssid,channel,rx_us,tsf_us,sequence,rssi,"
                 "clock_separation_us,track_a_samples,track_b_samples,"
                 "track_a_runs,track_b_runs,observed_span_us,beacons,dropped,"
                 "latitude,longitude,altitude_m");
  }
  file.printf("%lu,%s,%s,%s,%u,,,,,,,,,,,%lu,%lu",
              static_cast<unsigned long>(millis()), sessionEvent,
              macToString(apDoppelBssid).c_str(),
              csvField(apDoppelSsid).c_str(), apDoppelChannel,
              static_cast<unsigned long>(apDoppelBeacons),
              static_cast<unsigned long>(apDoppelDropped.load(std::memory_order_relaxed)));
  file.print(gpsCsvFields());
  file.println();
  file.flush();
  const bool ok = file.getWriteError() == 0;
  file.close();
  return ok;
}

void apDoppelWriteAlert(const BeaconClock::Evidence& evidence) {
  if (!apDoppelLogReady || !apDoppelStorage) return;
  File file = SD.open(kApDoppelCsvPath, FILE_APPEND);
  if (!file) {
    apDoppelLogReady = false;
    return;
  }
  file.print(millis());
  file.print(",clock_conflict,");
  file.print(macToString(evidence.bssid));
  file.print(',');
  file.print(csvField(apDoppelSsid));
  file.print(',');
  file.print(evidence.channel);
  file.print(",,,,,");
  file.printf("%llu", static_cast<unsigned long long>(evidence.clockSeparationUs));
  file.print(',');
  file.print(evidence.trackSamples[0]);
  file.print(',');
  file.print(evidence.trackSamples[1]);
  file.print(',');
  file.print(evidence.qualifiedRuns[0]);
  file.print(',');
  file.print(evidence.qualifiedRuns[1]);
  file.print(',');
  file.printf("%llu", static_cast<unsigned long long>(evidence.observedSpanUs));
  file.print(',');
  file.print(apDoppelBeacons);
  file.print(',');
  file.print(apDoppelDropped.load(std::memory_order_relaxed));
  file.print(gpsCsvFields());
  file.println();
  // Keep a recent raw receive/TSF window alongside the summary. It may include
  // rejected/outlier samples; the detector's accepted-run counts are above.
  const String location = gpsCsvFields();
  for (uint8_t i = 0; i < apDoppelRecentCount; ++i) {
    const uint8_t index = static_cast<uint8_t>(
        (apDoppelRecentHead + kApDoppelEvidenceSlots - apDoppelRecentCount + i) %
        kApDoppelEvidenceSlots);
    const BeaconClock::Sample& sample = apDoppelStorage->recent[index];
    file.printf("%lu,recent_beacon,%s,%s,%u,%llu,%llu,%u,%d,,,,,,,,",
                static_cast<unsigned long>(millis()),
                macToString(sample.bssid).c_str(),
                csvField(apDoppelSsid).c_str(), sample.channel,
                static_cast<unsigned long long>(sample.rxUs),
                static_cast<unsigned long long>(sample.tsfUs),
                sample.sequence, sample.rssi);
    file.print(location);
    file.println();
  }
  file.flush();
  if (file.getWriteError() != 0) apDoppelLogReady = false;
  file.close();
}

// Called in the Wi-Fi task. Copy only fixed-size evidence into a bounded queue;
// String, SD, telemetry, and UI work all remain in the main loop.
void apDoppelCallback(void* buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT) return;
  apDoppelCallbacksInFlight.fetch_add(1, std::memory_order_acq_rel);
  ApDoppelCallbackExit callbackExit;
  if (!apDoppelCaptureEnabled.load(std::memory_order_acquire)) return;
  ApDoppelStorage* const storage = apDoppelStorage;
  if (!storage) return;
  const wifi_promiscuous_pkt_t* packet =
      static_cast<const wifi_promiscuous_pkt_t*>(buf);
#if defined(CONFIG_IDF_TARGET_ESP32C5)
  if (packet->rx_ctrl.rx_state != 0) return;
  const int length = packet->rx_ctrl.dump_len;
#else
  const int length = packet->rx_ctrl.sig_len;
#endif
  if (length < 36 || packet->rx_ctrl.channel != apDoppelChannel) return;
  const uint8_t* payload = packet->payload;
  if (payload[0] != 0x80 || (payload[1] & 0x03) != 0) return;
  if (memcmp(payload + 16, apDoppelBssid, 6) != 0) return;

  const uint64_t callbackUs = static_cast<uint64_t>(esp_timer_get_time());
  const uint32_t rawRxUs = packet->rx_ctrl.timestamp;
  if (!apDoppelHaveRxClock) {
    apDoppelExtendedRxUs = callbackUs;
    apDoppelHaveRxClock = true;
  } else {
    const uint64_t callbackDeltaUs = callbackUs - apDoppelLastCallbackUs;
    const uint32_t rawDeltaUs = rawRxUs - apDoppelLastRawRxUs;
    const uint64_t skewUs = callbackDeltaUs > rawDeltaUs
                                ? callbackDeltaUs - rawDeltaUs
                                : rawDeltaUs - callbackDeltaUs;
    if (callbackDeltaUs > kApDoppelMaxTimestampGapUs ||
        rawDeltaUs > kApDoppelMaxTimestampGapUs || skewUs > 50000ULL) {
      // After a long gap or driver clock change, discard prior track state in
      // the consumer. A normal reset must not become two concurrent clocks.
      apDoppelExtendedRxUs = callbackUs;
      ++apDoppelTimebaseEpoch;
    } else {
      // Unsigned subtraction extends the C5's 32-bit receive timestamp over
      // its ~71-minute wrap while keeping its precise packet timing.
      apDoppelExtendedRxUs += rawDeltaUs;
    }
  }
  apDoppelLastRawRxUs = rawRxUs;
  apDoppelLastCallbackUs = callbackUs;

  const uint8_t head = apDoppelHead.load(std::memory_order_relaxed);
  const uint8_t next = static_cast<uint8_t>((head + 1) % kApDoppelQueueSlots);
  if (next == apDoppelTail.load(std::memory_order_acquire)) {
    apDoppelDropped.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  ApDoppelQueuedSample& queued = storage->queue[head];
  memcpy(queued.sample.bssid, payload + 16, 6);
  queued.sample.channel = packet->rx_ctrl.channel;
  queued.sample.tsfUs = 0;
  for (int i = 7; i >= 0; --i) {
    queued.sample.tsfUs = (queued.sample.tsfUs << 8) | payload[24 + i];
  }
  queued.sample.rxUs = apDoppelExtendedRxUs;
  queued.sample.sequence =
      static_cast<uint16_t>((payload[22] | (payload[23] << 8)) >> 4);
  queued.sample.rssi = packet->rx_ctrl.rssi;
  queued.timebaseEpoch = apDoppelTimebaseEpoch;
  apDoppelHead.store(next, std::memory_order_release);
}

}  // namespace

void drawApDoppelganger() {
  currentView = View::kApDoppelganger;
  display.fillScreen(kBackground);
  drawMonitorHeader("AP DOPPELGANGER", apDoppelgangerActive,
                    apDoppelHasEvidence ? "POSSIBLE CONCURRENT AP" :
                    "Listening on one channel");
  display.setTextSize(1);
  display.setTextColor(kMuted, kBackground);
  display.setCursor(scaleX(6), scaleY(52));
  display.print("Target: ");
  display.setTextColor(ILI9341_WHITE, kBackground);
  display.print(clipped(apDoppelSsid.length() ? apDoppelSsid : "<hidden>", 24));
  display.setCursor(scaleX(6), scaleY(67));
  display.print(macToString(apDoppelBssid));
  display.setCursor(scaleX(6), scaleY(82));
  display.printf("Channel %u | beacons %lu | dropped %lu",
                 apDoppelChannel, static_cast<unsigned long>(apDoppelBeacons),
                 static_cast<unsigned long>(apDoppelDropped.load(std::memory_order_relaxed)));
  display.drawFastHLine(scaleX(6), scaleY(103), scaleX(228), kPanel);
  display.setTextSize(2);
  display.setTextColor(apDoppelHasEvidence ? kBad : kGood, kBackground);
  display.setCursor(scaleX(6), scaleY(114));
  display.print(apDoppelHasEvidence ? "CLOCK CONFLICT" : "LEARNING");
  display.setTextSize(1);
  display.setTextColor(ILI9341_WHITE, kBackground);
  display.setCursor(scaleX(6), scaleY(150));
  if (apDoppelHasEvidence) {
    char line[64];
    snprintf(line, sizeof(line), "Clock separation: %llu ms",
             static_cast<unsigned long long>(apDoppelEvidence.clockSeparationUs / 1000));
    display.print(line);
    display.setCursor(scaleX(6), scaleY(168));
    display.printf("Tracks: %u / %u beacons",
                   apDoppelEvidence.trackSamples[0],
                   apDoppelEvidence.trackSamples[1]);
    display.setCursor(scaleX(6), scaleY(184));
    display.printf("Interleaved runs: %u / %u",
                   apDoppelEvidence.qualifiedRuns[0],
                   apDoppelEvidence.qualifiedRuns[1]);
    display.setCursor(scaleX(6), scaleY(202));
    display.printf("Alerts: %lu", static_cast<unsigned long>(apDoppelAlerts));
  } else {
    display.print("Watching beacon clock and sequence");
    display.setCursor(scaleX(6), scaleY(166));
    display.print("from the selected BSSID.");
    display.setCursor(scaleX(6), scaleY(188));
    display.print("One reset is inconclusive.");
  }
  display.setTextColor(kMuted, kBackground);
  display.setCursor(scaleX(6), scaleY(220));
  display.printf("Listening: %lus",
                 static_cast<unsigned long>((millis() - apDoppelStartMs) / 1000));
  display.setTextColor(kMuted, kBackground);
  display.setCursor(scaleX(6), scaleY(238));
  display.print(apDoppelLogReady ? "SD: ap_doppelganger.csv" :
                               "SD unavailable; live evidence only");
  display.setCursor(scaleX(6), scaleY(255));
  display.print("Possible clone; verify before acting.");
  drawFooter(apDoppelgangerActive ? "Stop" : "Back", "Reset");
}

void resetApDoppelganger() {
  if (!apDoppelStorage) {
    if (apDoppelgangerActive) {
      apDoppelgangerActive = false;
      apDoppelPauseCapture();
    }
    apDoppelNotify("$DOPPEL,ERROR,NO_MEMORY");
    return;
  }
  const bool running = apDoppelgangerActive;
  if (running && !apDoppelPauseCapture()) {
    apDoppelgangerActive = false;
    apDoppelNotify("$DOPPEL,ERROR,RESET_BUSY");
    return;
  }
  apDoppelHead.store(0, std::memory_order_relaxed);
  apDoppelTail.store(0, std::memory_order_relaxed);
  apDoppelDropped.store(0, std::memory_order_relaxed);
  apDoppelStorage->detector.reset();
  apDoppelEvidence = BeaconClock::Evidence();
  apDoppelRecentHead = 0;
  apDoppelRecentCount = 0;
  apDoppelHasEvidence = false;
  apDoppelAlerts = 0;
  apDoppelBeacons = 0;
  apDoppelHaveRxClock = false;
  apDoppelLastRawRxUs = 0;
  apDoppelLastCallbackUs = 0;
  apDoppelExtendedRxUs = 0;
  apDoppelTimebaseEpoch = 0;
  apDoppelProcessedEpoch = 0;
  apDoppelStartMs = millis();
  apDoppelLastDrawMs = 0;
  apDoppelLastTelemetryMs = 0;
  apDoppelLogReady = apDoppelOpenLog(running ? "session_reset" : "session_start");
  if (running) {
    if (esp_wifi_set_promiscuous(true) == ESP_OK) {
      apDoppelCaptureEnabled.store(true, std::memory_order_release);
    } else {
      apDoppelgangerActive = false;
      apDoppelNotify("$DOPPEL,ERROR,RESET_RESTART_FAILED");
      apDoppelReleaseStorage();
    }
  }
}

void startApDoppelganger() {
  uint8_t target[6];
  if (selectedWifi.channel < 1 || selectedWifi.channel > 177 ||
      !parseBssid(selectedWifi.bssid, target)) {
    apDoppelNotify("$DOPPEL,ERROR,SELECT_AP");
    startWifiScanContinuous();
    return;
  }
  if (!stopActiveTools()) return;
  if (!apDoppelWaitForCallback()) {
    apDoppelNotify("$DOPPEL,ERROR,CAPTURE_BUSY");
    return;
  }
  if (!apDoppelEnsureStorage()) {
    apDoppelNotify("$DOPPEL,ERROR,NO_MEMORY");
    drawReconMenu();
    return;
  }
  memcpy(apDoppelBssid, target, 6);
  apDoppelChannel = static_cast<uint8_t>(selectedWifi.channel);
  apDoppelSsid = selectedWifi.ssid;
  apDoppelgangerActive = false;
  resetApDoppelganger();

  WiFi.disconnect(true, false);
  WiFi.mode(WIFI_MODE_STA);
  esp_wifi_set_ps(WIFI_PS_NONE);
  esp_wifi_set_promiscuous(false);
  wifi_promiscuous_filter_t filter = {};
  filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT;
  const esp_err_t filterErr = esp_wifi_set_promiscuous_filter(&filter);
  const esp_err_t callbackErr = esp_wifi_set_promiscuous_rx_cb(&apDoppelCallback);
  const esp_err_t promiscuousErr = esp_wifi_set_promiscuous(true);
  const esp_err_t channelErr =
      esp_wifi_set_channel(apDoppelChannel, WIFI_SECOND_CHAN_NONE);
  if (filterErr != ESP_OK || callbackErr != ESP_OK ||
      promiscuousErr != ESP_OK || channelErr != ESP_OK) {
    if (apDoppelPauseCapture()) apDoppelReleaseStorage();
    Serial.printf("[doppel] Wi-Fi start failed: filter=%d callback=%d promiscuous=%d channel=%d\n",
                  static_cast<int>(filterErr), static_cast<int>(callbackErr),
                  static_cast<int>(promiscuousErr), static_cast<int>(channelErr));
    apDoppelNotify("$DOPPEL,ERROR,WIFI_START_FAILED");
    drawReconMenu();
    return;
  }
  apDoppelgangerActive = true;
  apDoppelCaptureEnabled.store(true, std::memory_order_release);
  char line[100];
  snprintf(line, sizeof(line), "$DOPPEL,START,%s,%u",
           macToString(apDoppelBssid).c_str(), apDoppelChannel);
  apDoppelNotify(line);
  recordFirmwareAudit("monitor", "ap_doppelganger_start", "success",
                      "bssid=" + macToString(apDoppelBssid) +
                          "; channel=" + String(apDoppelChannel));
  drawApDoppelganger();
}

void stopApDoppelganger() {
  if (!apDoppelgangerActive) return;
  apDoppelgangerActive = false;
  const bool callbackDrained = apDoppelPauseCapture();
  if (!callbackDrained) apDoppelNotify("$DOPPEL,ERROR,STOP_BUSY");
  WiFi.mode(WIFI_MODE_STA);
  WiFi.disconnect(true, false);
  char line[100];
  snprintf(line, sizeof(line), "$DOPPEL,STOP,%s,%lu,%lu",
           macToString(apDoppelBssid).c_str(),
           static_cast<unsigned long>(apDoppelBeacons),
           static_cast<unsigned long>(apDoppelAlerts));
  apDoppelNotify(line);
  recordFirmwareAudit("monitor", "ap_doppelganger_stop", "success",
                      "beacons=" + String(apDoppelBeacons) +
                          "; alerts=" + String(apDoppelAlerts));
  if (callbackDrained) apDoppelReleaseStorage();
}

void updateApDoppelganger() {
  if (!apDoppelgangerActive) {
    // A rare callback timeout leaves the allocation in place until that task
    // exits; release it here without racing the Wi-Fi callback.
    apDoppelReleaseStorage();
    return;
  }
  ApDoppelStorage* const storage = apDoppelStorage;
  if (!storage) {
    apDoppelgangerActive = false;
    apDoppelPauseCapture();
    apDoppelNotify("$DOPPEL,ERROR,NO_MEMORY");
    return;
  }
  for (int processed = 0; processed < kApDoppelMaxPerTick; ++processed) {
    const uint8_t tail = apDoppelTail.load(std::memory_order_relaxed);
    if (tail == apDoppelHead.load(std::memory_order_acquire)) break;
    const ApDoppelQueuedSample queued = storage->queue[tail];
    apDoppelTail.store(static_cast<uint8_t>((tail + 1) % kApDoppelQueueSlots),
                       std::memory_order_release);
    if (queued.timebaseEpoch != apDoppelProcessedEpoch) {
      storage->detector.reset();
      apDoppelRecentHead = 0;
      apDoppelRecentCount = 0;
      apDoppelProcessedEpoch = queued.timebaseEpoch;
    }
    ++apDoppelBeacons;
    storage->recent[apDoppelRecentHead] = queued.sample;
    apDoppelRecentHead = static_cast<uint8_t>(
        (apDoppelRecentHead + 1) % kApDoppelEvidenceSlots);
    if (apDoppelRecentCount < kApDoppelEvidenceSlots) ++apDoppelRecentCount;
    BeaconClock::Evidence evidence = {};
    if (!storage->detector.observe(queued.sample, evidence)) continue;
    apDoppelEvidence = evidence;
    apDoppelHasEvidence = true;
    ++apDoppelAlerts;
    apDoppelWriteAlert(evidence);
    char line[140];
    snprintf(line, sizeof(line), "$DOPPEL,ALERT,%s,%u,%llu,%u,%u,%u,%u",
             macToString(evidence.bssid).c_str(), evidence.channel,
             static_cast<unsigned long long>(evidence.clockSeparationUs),
             evidence.trackSamples[0], evidence.trackSamples[1],
             evidence.qualifiedRuns[0], evidence.qualifiedRuns[1]);
    apDoppelNotify(line);
    char detail[112];
    snprintf(detail, sizeof(detail), "bssid=%s; clock_separation_us=%llu",
             macToString(evidence.bssid).c_str(),
             static_cast<unsigned long long>(evidence.clockSeparationUs));
    recordFirmwareAudit("monitor", "ap_doppelganger_clock_conflict",
                        "suspected", String(detail));
  }
  if (millis() - apDoppelLastTelemetryMs >= 10000) {
    apDoppelLastTelemetryMs = millis();
    char line[110];
    snprintf(line, sizeof(line), "$DOPPEL,STATUS,%s,%lu,%lu,%lu",
             macToString(apDoppelBssid).c_str(),
             static_cast<unsigned long>(apDoppelBeacons),
             static_cast<unsigned long>(apDoppelDropped.load(std::memory_order_relaxed)),
             static_cast<unsigned long>(apDoppelAlerts));
    apDoppelNotify(line);
  }
  if (currentView == View::kApDoppelganger &&
      millis() - apDoppelLastDrawMs >= kApDoppelRedrawMs) {
    apDoppelLastDrawMs = millis();
    drawApDoppelganger();
  }
}
