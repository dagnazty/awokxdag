// AWOKxDAG — system / status screen (compiled as part of the sketch; see
// awok_common.h)

uint32_t lastStatusDrawMs = 0;

const char* resetReasonLabel(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external reset";
    case ESP_RST_SW: return "software reset";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "SDIO reset";
    case ESP_RST_USB: return "USB reset";
    case ESP_RST_JTAG: return "JTAG reset";
    case ESP_RST_EFUSE: return "eFuse error";
    case ESP_RST_PWR_GLITCH: return "power glitch";
    case ESP_RST_CPU_LOCKUP: return "CPU lockup";
    default: return "unknown";
  }
}

void printDeviceHealth() {
  const esp_reset_reason_t reset = esp_reset_reason();
  const uint32_t internalCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  constexpr bool gpsSupported = AwokPins::kGpsRx >= 0 && AwokPins::kGpsTx >= 0;
  Serial.printf("[health] board=%s chip=%s firmware=%s build=%s uptime_ms=%lu reset=%s (%d)\n",
                AwokPins::kBoardLabel, AwokPins::kChipLabel, kVersion, kBuildId,
                static_cast<unsigned long>(millis()), resetReasonLabel(reset),
                static_cast<int>(reset));
  Serial.printf("[health] internal_min_free=%u sd=%s gps=%s\n",
                static_cast<unsigned>(heap_caps_get_minimum_free_size(internalCaps)),
                sdReady ? "mounted" : "not mounted",
                gpsSupported ? gpsReceptionLabel() : "UNSUPPORTED");
  logMemory("USB health");
}

bool handleDeviceHealthSerial() {
  int next = Serial.peek();
  while (next == '\r' || next == '\n') {
    Serial.read();
    next = Serial.peek();
  }
  if (next != 'i' && next != 'I') return false;
  Serial.read();
  printDeviceHealth();
  return true;
}

String uptimeString() {
  const uint32_t s = millis() / 1000;
  char buf[12];
  snprintf(buf, sizeof(buf), "%02u:%02u:%02u", static_cast<unsigned>(s / 3600),
           static_cast<unsigned>((s % 3600) / 60),
           static_cast<unsigned>(s % 60));
  return String(buf);
}

void drawStatus() {
  currentView = View::kStatus;
  display.fillScreen(kBackground);
  drawHeader("STATUS", "device health");
  display.setTextSize(1);

  int y = 50;             // design-space cursor row (scaled at each setCursor)
  const int step = 16;

  display.setTextColor(kMuted, kBackground);
  display.setCursor(scaleX(6), scaleY(y));
  display.print("Uptime: ");
  display.setTextColor(ILI9341_WHITE, kBackground);
  display.print(uptimeString());
  y += step;

  display.setTextColor(kMuted, kBackground);
  display.setCursor(scaleX(6), scaleY(y));
  display.print("Power: ");
  display.setTextColor(ILI9341_WHITE, kBackground);
  if (AwokPins::kBatteryAdc >= 0) {
    const int mv = analogReadMilliVolts(AwokPins::kBatteryAdc);
    display.printf("%.2f V", mv * AwokPins::kBatteryDivider / 1000.0f);
  } else {
    // Battery (when present) feeds the 5 V rail via 5V/GND -- a regulated rail
    // that reads ~5 V regardless of charge, so there is no cell voltage to gauge
    // and no percentage to show. Just report that the board is powered.
    display.print("ON");
  }
  y += step;

  display.setTextColor(kMuted, kBackground);
  display.setCursor(scaleX(6), scaleY(y));
  display.print("Free heap: ");
  display.setTextColor(ILI9341_WHITE, kBackground);
  display.printf("%u KB", static_cast<unsigned>(ESP.getFreeHeap() / 1024));
  y += step;

  display.setTextColor(kMuted, kBackground);
  display.setCursor(scaleX(6), scaleY(y));
  display.print("Chip temp: ");
  display.setTextColor(ILI9341_WHITE, kBackground);
  display.printf("%.1f C", temperatureRead());
  y += step;

  display.setTextColor(kMuted, kBackground);
  display.setCursor(scaleX(6), scaleY(y));
  display.print("SD card: ");
  display.setTextColor(sdReady ? ILI9341_WHITE : kWarn, kBackground);
  if (sdReady) {
    const uint32_t totalMb = static_cast<uint32_t>(SD.totalBytes() / 1048576ULL);
    const uint32_t usedMb = static_cast<uint32_t>(SD.usedBytes() / 1048576ULL);
    display.printf("%lu / %lu MB used", static_cast<unsigned long>(usedMb),
                   static_cast<unsigned long>(totalMb));
  } else {
    display.print("not mounted");
  }
  y += step;

  display.setTextColor(kMuted, kBackground);
  display.setCursor(scaleX(6), scaleY(y));
  display.print("GPS: ");
  display.setTextColor(gpsHasFix() ? kGood : kMuted, kBackground);
  if (gpsHasFix()) {
    display.printf("fix, %d sat", gpsSats());
  } else {
    display.printf("no fix (%d sat)", gpsSats());
  }
  y += step;

  if (gpsHasFix()) {
    display.setTextColor(kMuted, kBackground);
    display.setCursor(scaleX(6), scaleY(y));
    display.printf("  %.5f, %.5f", gps.location.lat(), gps.location.lng());
    y += step;
  }

  display.setTextColor(kMuted, kBackground);
  display.setCursor(scaleX(6), scaleY(y));
  display.print("Wi-Fi MAC: ");
  display.setTextColor(ILI9341_WHITE, kBackground);
  display.print(WiFi.macAddress());
  y += step;

  display.setTextColor(kMuted, kBackground);
  display.setCursor(scaleX(6), scaleY(y));
  display.print(String("Firmware: AxD (") + AwokPins::kChipLabel + ")");

  drawThreeButtonFooter("Home", "Settings", "Files");
}

void updateStatus() {
  if (currentView != View::kStatus) return;
  if (millis() - lastStatusDrawMs < 1000) return;
  lastStatusDrawMs = millis();
  drawStatus();
}

void handleStatusTouch(int x, int y) {
  if (y < kFooterTopDesign) return;
  if (x < 80) {
    drawHome();
  } else if (x < 160) {
    openSettings();
  } else {
    openFilesManager();
  }
}
