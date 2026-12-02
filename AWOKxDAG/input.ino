// AWOKxDAG — touch + serial input dispatch (compiled as part of the sketch; see awok_common.h)

#ifdef AWOK_MINI_DISPLAY
#ifdef AWOK_CARDPUTER
bool cardputerSuppressCenter = false;
#endif
bool miniButtonDown(int pin) {
#ifdef AWOK_CARDPUTER
  auto& keyboard = M5Cardputer.Keyboard;
  if (!keyboard.keysState().enter) cardputerSuppressCenter = false;
  if (currentView == View::kNetworkEdit && !keyboard.keysState().fn) return false;
  if (pin == AwokPins::kButtonLeft)
    return keyboard.isKeyPressed(',') || keyboard.isKeyPressed('<');
  if (pin == AwokPins::kButtonRight)
    return keyboard.isKeyPressed('/') || keyboard.isKeyPressed('?');
  if (pin == AwokPins::kButtonUp)
    return keyboard.isKeyPressed(';') || keyboard.isKeyPressed(':');
  if (pin == AwokPins::kButtonDown)
    return keyboard.isKeyPressed('.') || keyboard.isKeyPressed('>');
  if (pin == AwokPins::kButtonCenter)
    return currentView != View::kNetworkEdit && keyboard.keysState().enter &&
           !cardputerSuppressCenter;
  return false;
#else
  return digitalRead(pin) == LOW;
#endif
}
#endif

bool readTouch(int& screenX, int& screenY) {
#ifdef AWOK_MINI_DISPLAY
  return miniButtonDown(AwokPins::kButtonCenter) &&
         display.selection(screenX, screenY);
#elif defined(PANCAKE_CAP_TOUCH)
  // Drawing scales design coordinates up to the 320x480 panel; touch does the
  // inverse, mapping FT6336 panel coordinates back into the 240x320 design grid
  // so every touch-zone comparison stays authored in design units.
  uint16_t panelX = 0, panelY = 0;
  if (!touch.read(panelX, panelY)) return false;
  screenX = constrain(int(panelX) * kDesignWidth / AwokST7796::kPanelW, 0,
                      kDesignWidth - 1);
  screenY = constrain(int(panelY) * kDesignHeight / AwokST7796::kPanelH, 0,
                      kDesignHeight - 1);
  return true;
#else
  if (!touch.touched()) return false;
  TS_Point point = touch.getPoint();
  if (point.z < AwokTouchCalibration::kPressureMin) return false;
#ifdef AWOK_CYD_NATIVE_320X240
  // Match the 2.8-inch boards' portrait menu turn on the 320x240 panel.
  screenX = constrain(map(point.y, AwokTouchCalibration::kYMin,
                          AwokTouchCalibration::kYMax, 0, kScreenWidth - 1),
                      0, kScreenWidth - 1);
  screenY = constrain(map(point.x, AwokTouchCalibration::kXMin,
                          AwokTouchCalibration::kXMax, kScreenHeight - 1, 0),
                      0, kScreenHeight - 1);
#else
  screenX = constrain(map(point.x, AwokTouchCalibration::kXMin,
                          AwokTouchCalibration::kXMax, 0, kScreenWidth - 1),
                      0, kScreenWidth - 1);
  screenY = constrain(map(point.y, AwokTouchCalibration::kYMin,
                          AwokTouchCalibration::kYMax, 0, kScreenHeight - 1),
                      0, kScreenHeight - 1);
#endif
  return true;
#endif
}

#ifdef AWOK_MINI_DISPLAY
bool miniAnyButtonDown() {
  return miniButtonDown(AwokPins::kButtonLeft) ||
         miniButtonDown(AwokPins::kButtonCenter) ||
         miniButtonDown(AwokPins::kButtonUp) ||
         miniButtonDown(AwokPins::kButtonRight) ||
         miniButtonDown(AwokPins::kButtonDown);
}

void updateMiniJoystick() {
  static uint32_t nextMove = 0;
  static int lastDirection = 0;
  const uint32_t now = millis();
  if (backlightDimmed) {
    if (miniAnyButtonDown()) noteActivity();
    return;
  }
  if (currentView == View::kScreenTest) {
    if (miniButtonDown(AwokPins::kButtonLeft) &&
        static_cast<int32_t>(now - nextMove) >= 0) {
      nextMove = now + 300;
      noteActivity();
      stopScreenTest();
    } else if ((miniButtonDown(AwokPins::kButtonRight) ||
                miniButtonDown(AwokPins::kButtonDown)) &&
               static_cast<int32_t>(now - nextMove) >= 0) {
      nextMove = now + 300;
      noteActivity();
      screenTestAdvance();
    }
    return;
  }
  if (currentView == View::kSpectrogram) {
    if (static_cast<int32_t>(now - nextMove) < 0) return;
    if (miniButtonDown(AwokPins::kButtonLeft)) {
      nextMove = now + 300;
      noteActivity();
      stopSpectrogram();
      drawReconMenu();
    } else if (miniButtonDown(AwokPins::kButtonUp)) {
      nextMove = now + 200;
      noteActivity();
      spectrogramLockStep(-1);
    } else if (miniButtonDown(AwokPins::kButtonDown)) {
      nextMove = now + 200;
      noteActivity();
      spectrogramLockStep(1);
    } else if (miniButtonDown(AwokPins::kButtonRight)) {
      nextMove = now + 300;
      noteActivity();
      spectrogramCycleBand();
    }
    return;
  }
  // Holding center never moves selection into another control.
  if (miniButtonDown(AwokPins::kButtonCenter)) return;
  const int direction = miniButtonDown(AwokPins::kButtonLeft) ? -2 :
      miniButtonDown(AwokPins::kButtonRight) ? 2 :
      miniButtonDown(AwokPins::kButtonUp) ? -1 :
      miniButtonDown(AwokPins::kButtonDown) ? 1 : 0;
  if (!direction) { lastDirection = 0; return; }
  const bool first = direction != lastDirection;
  if (first || static_cast<int32_t>(now - nextMove) >= 0) {
    display.navigate(direction == 2 ? 1 : direction == -2 ? -1 : direction,
                     abs(direction) == 2);
    nextMove = now + (first ? 350 : 150);
    lastDirection = direction;
  }
}
#endif

// A held contact is one press, even if it spans multiple redraws. In
// particular, Delete -> OK must require releasing and pressing again.
bool consumeTouchPress(bool pressed, uint32_t now) {
  constexpr uint32_t kTouchDebounceMs = 120;
  static bool wasPressed = false;
  const bool newPress = pressed && !wasPressed;
  wasPressed = pressed;
  if (!newPress || now - lastTouchMs < kTouchDebounceMs) return false;
  lastTouchMs = now;
  return true;
}

void dispatchTouch(int x, int y);

void handleTouch() {
  if (scanInProgress) return;
  int x = 0;
  int y = 0;
#ifdef AWOK_MINI_DISPLAY
  const bool pressed = currentView == View::kScreenTest
                           ? miniButtonDown(AwokPins::kButtonCenter)
                           : readTouch(x, y);
  if (currentView == View::kScreenTest) {
    x = 120;
    y = 8;
  }
#else
  const bool pressed = readTouch(x, y);
#endif
  if (backlightDimmed) {
    if (consumeTouchPress(pressed, millis())) noteActivity();
    return;
  }
  if (!consumeTouchPress(pressed, millis())) return;
  noteActivity();
  dispatchTouch(x, y);
}

void dispatchTouch(int x, int y) {
  // Keyboard coordinates can reveal password characters even when masked.
  if (currentView != View::kNetworkEdit) Serial.printf("[touch] x=%d y=%d\n", x, y);
  if (currentView == View::kScreenTest) {
    handleScreenTestTouch(x, y);
    return;
  }
  if (networkToolsOpen()) {
    handleNetworkTouch(x, y);
    return;
  }
  if (currentView == View::kHome) {
    if (homeOverlay) {
      // About page and the error overlays: any tap returns to the tiles.
      homeOverlay = false;
      homePage = 0;
      drawHome();
      return;
    }
    if (y < kFooterTopDesign) {
      const int start = homePage * kHomeTilesPerPage;
      const int rows = min(kHomeTilesPerPage, kHomeTileCount - start);
      for (int row = 0; row < rows; ++row) {
        const int by = kHomeFirstY + row * kHomeRowPitch;
        if (y >= by && y < by + kHomeTileHeight) {
          launchHomeTile(start + row);
          return;
        }
      }
      return;
    }
    // Footer paging mirrors drawHome: Prev on the left of later pages, Next on
    // the right while more pages remain. The version-label slots do nothing.
    const int pages = homePageCount();
    if (homePage > 0 && x < kDesignWidth / 2) {
      homePage -= 1;
      drawHome();
    } else if (homePage + 1 < pages && x >= kDesignWidth / 2) {
      homePage += 1;
      drawHome();
    }
    return;
  }
  if (currentView == View::kStatus) {
    handleStatusTouch(x, y);
    return;
  }
  if (currentView == View::kSettings) {
    handleSettingsTouch(x, y);
    return;
  }
  if (currentView == View::kGps) { handleGpsTouch(x, y); return; }
  if (currentView == View::kLinkWardrive) { handleLinkWardriveTouch(x, y); return; }
  if (currentView == View::kFiles) {
    handleFilesTouch(x, y);
    return;
  }
  if (currentView == View::kRecon) {
    if (y < kFooterTopDesign) {
      const int start = reconPage * kMenuPerPage;
      for (int row = 0; row < kMenuPerPage; ++row) {
        const int position = start + row;
        if (position >= reconVisibleItemCount()) break;
        const int by = kMenuFirstY + row * kMenuRowPitch;
        if (y >= by && y < by + kMenuRowHeight) {
          if (reconCategory < 0) {
            if (position == kReconCategoryCount - 1) {
              openNetworkTools();
            } else {
              reconCategory = position;
              reconPage = 0;
              drawReconMenu();
            }
          } else {
            launchReconItem(reconItemIndex(position));
          }
          return;
        }
      }
      return;
    }
    // Footer: Back (x<80), Prev (x<160), Next (x>=160), matching drawReconMenu.
    const int pages = reconPageCount();
    if (x < 80) {
      if (reconCategory < 0) {
        drawHome();
      } else {
        reconCategory = -1;
        reconPage = 0;
        drawReconMenu();
      }
    } else if (x < 160) {
      if (reconPage > 0) {
        --reconPage;
        drawReconMenu();
      }
    } else if (reconPage + 1 < pages) {
      ++reconPage;
      drawReconMenu();
    }
    return;
  }
  if (currentView == View::kMonitor) { handleMonitorTouch(x, y); return; }
  if (currentView == View::kWifi && y >= kMenuFirstY && y < kFooterTopDesign) {
    const int row = (y - kMenuFirstY) / kMenuRowPitch;
    const int within = (y - kMenuFirstY) - row * kMenuRowPitch;
    const int index = wifiPage * kMenuPerPage + row;
    if (row < kMenuPerPage && within < kMenuCardHeight && index < wifiCount) {
      openWifiAudit(wifiEntries[index], View::kWifi);
    }
    return;
  }
  if (currentView == View::kSaved && y >= 44 && y < 264) {
    const int index = (y - 44) / 22;
    if (index < savedCount) openWifiAudit(savedEntries[index], View::kSaved);
    return;
  }
  if (currentView == View::kBle && y >= kMenuFirstY && y < kFooterTopDesign) {
    const int row = (y - kMenuFirstY) / kMenuRowPitch;
    const int within = (y - kMenuFirstY) - row * kMenuRowPitch;
    const int index = within < kMenuCardHeight ? bleResultIndex(row) : -1;
    if (index >= 0) {
      openBleDetail(bleEntries[index]);
    }
    return;
  }
  if (currentView == View::kDeauthSelect && y >= 44 && y < 264) {
    const int index = (y - 44) / 22;
    if (index < min(wifiCount, kVisibleRows)) {
      toggleDeauthTarget(wifiEntries[index]);
      drawDeauthSelect();
    }
    return;
  }
  if (currentView == View::kAttacks && y < kFooterTopDesign) {
    for (int row = 0; row < kAttackCount; ++row) {
      const int by = kMenuFirstY + row * kMenuRowPitch;
      if (y >= by && y < by + kMenuCardHeight) {
        if (row == 0) startBeaconFlood();
        else if (row == 1) startEvilPortalPlain();
        else if (row == 2) startEvilTwin();
        else startProbeLure();
        return;
      }
    }
    return;
  }
  if (currentView == View::kTopologyMap) {
    extern bool topoGraphMode;
    extern bool topoGraphTap(int, int);
    if (y < kFooterTopDesign) {
      if (topoGraphMode && y >= kHeaderHeightDesign) {
        // The graph lays out in physical panel space (kScreenWidth/kHeaderHeight
        // /kFooterTopDesign), so hit-test with physical coordinates, not design ones.
        topoGraphTap(scaleX(x), scaleY(y));
        drawTopologyMap();
      }
      return;
    }
    if (x < kDesignWidth / 3) {
      stopTopologyMap();
      drawReconMenu();
    } else if (x < (kDesignWidth * 2) / 3) {
      topoGraphMode = !topoGraphMode;
      drawTopologyMap();
    } else {
      lastTopologyCsvOk = exportTopologyToSd();
      drawTopologyMap();
    }
    return;
  }
  if (y < kFooterTopDesign) return;
  if (currentView == View::kPacketMon) {
    stopPacketMon();
    if (x < kDesignWidth / 2) drawReconMenu();  // Back -> Recon
    else drawHome();                            // Home
    return;
  }
  if (currentView == View::kCameraScan) {
    const int a = reconResultFooterHit(x, cameraCount, true);
    if (a == 0) { stopCameraScan(); drawReconMenu(); }
    else if (a == 3) { cameraCount = 0; drawCameraScan(); }
    else drawCameraScan();
    return;
  }
  if (currentView == View::kLocator) {
    if (x < 80) {
      stopLocator();
      drawWifiAudit();
    } else if (x < 160) {
      startLocator();  // reset the hunt
    } else {
      stopLocator();
      startFleetHunt();
    }
    return;
  }
  if (currentView == View::kFleetHunt) {
    if (x < 80) {
      stopFleetHunt();
      drawWifiAudit();
    } else if (x < 160) {
      startFleetHunt();  // reset the hunt
    } else {
      stopFleetHunt();
      startLocator();
    }
    return;
  }
  if (currentView == View::kWpsScan) {
    const int a = reconResultFooterHit(x, wpsCount, false);
    if (a == 0) { stopWpsScan(); drawReconMenu(); }
    else if (a == 4) { stopWpsScan(); drawHome(); }
    else drawWpsScan();
    return;
  }
  if (currentView == View::kRogueWatch) {
    returnToMonitor(1);
    if (x >= kDesignWidth / 2) drawHome();
    return;
  }
  if (currentView == View::kHiddenReveal) {
    const int a = reconResultFooterHit(x, hiddenCount, false);
    if (a == 0) { stopHiddenReveal(); drawReconMenu(); }
    else if (a == 4) { stopHiddenReveal(); drawHome(); }
    else drawHiddenReveal();
    return;
  }
  if (currentView == View::kSecurityAudit) {
    const int a = reconResultFooterHit(x, auditCount, true);
    if (a == 0) { stopSecurityAudit(); drawReconMenu(); }
    else if (a == 3) { lastAuditCsvOk = exportSecurityAuditToSd(); drawSecurityAudit(); }
    else drawSecurityAudit();
    return;
  }
  if (currentView == View::kTrackerScan) {
    const int a = reconResultFooterHit(x, trackerCount, true);
    if (a == 0) { stopTrackerScan(); drawReconMenu(); }
    else if (a == 3) { lastTrackerCsvOk = exportTrackersToSd(); drawTrackerScan(); }
    else drawTrackerScan();
    return;
  }
  if (currentView == View::kBleIntel) {
    const int a = reconResultFooterHit(x, bleIntelCount, true);
    if (a == 0) { stopBleIntel(); drawReconMenu(); }
    else if (a == 3) { lastBleIntelCsvOk = exportBleIntelToSd(); drawBleIntel(); }
    else drawBleIntel();
    return;
  }
  if (currentView == View::kSpectrogram) {
    if (y >= kFooterTopDesign) {
      const int zone = x / (kDesignWidth / 4);
      if (zone <= 0) {
        stopSpectrogram();
        drawReconMenu();
      } else if (zone == 1) {
        spectrogramLockStep(-1);
      } else if (zone == 2) {
        spectrogramLockStep(1);
      } else {
        spectrogramCycleBand();
      }
    } else if (y < 56 && x >= 168) {
      spectrogramCycleBand();
    } else if (y >= 58 && y <= 120) {
      const int total = specTotalChannels();
      const float span = (total > 1) ? (float)(total - 1) : 1.0f;
      int idx = (int)((float)(x - 8) * span / 223.0f + 0.5f);
      spectrogramLockToIndex(specBandBase() + idx);
    }
    return;
  }
  if (currentView == View::kHarvester) {
    if (x < kDesignWidth / 2) {
      stopHarvester();
      drawReconMenu();
    } else {
      resetHarvester();
      drawHarvester();
    }
    return;
  }
  if (currentView == View::kProbeIntel) {
    const int a = reconResultFooterHit(x, probeSsidCount, true);
    if (a == 0) { stopProbeIntel(); drawReconMenu(); }
    else if (a == 3) { lastProbeIntelCsvOk = exportProbeIntelToSd(); drawProbeIntel(); }
    else drawProbeIntel();
    return;
  }
  if (currentView == View::kKarmaWatch) {
    if (x < kDesignWidth / 2) {
      returnToMonitor(3);
    } else {
      resetKarmaWatch();
      drawKarmaWatch();
    }
    return;
  }
  if (currentView == View::kBeaconWatch) {
    if (x < kDesignWidth / 2) {
      returnToMonitor(4);
    } else {
      resetBeaconWatch();
      drawBeaconWatch();
    }
    return;
  }
  if (currentView == View::kAuthFlood) {
    if (x < kDesignWidth / 2) {
      returnToMonitor(5);
    } else {
      resetAuthFlood();
      drawAuthFlood();
    }
    return;
  }
  if (currentView == View::kAdvancedWatch) {
    if (x < kDesignWidth / 2) {
      returnToMonitor(6);
    } else {
      resetAdvancedWatch();
      drawAdvancedWatch();
    }
    return;
  }
  if (currentView == View::kWifi6Intel) {
    const int pages = wifi6PageCount();
    if (pages > 1) {
      if (x < 60) {
        stopWifi6Intel();
        drawReconMenu();
      } else if (x < 120) {
        wifi6Page = (wifi6Page - 1 + pages) % pages;
        drawWifi6Intel();
      } else if (x < 180) {
        wifi6Page = (wifi6Page + 1) % pages;
        drawWifi6Intel();
      } else {
        lastWifi6IntelCsvOk = exportWifi6IntelToSd();
        drawWifi6Intel();
      }
    } else {
      if (x < 80) {
        stopWifi6Intel();
        drawReconMenu();
      } else if (x < 160) {
        clearWifi6Intel();
        drawWifi6Intel();
      } else {
        lastWifi6IntelCsvOk = exportWifi6IntelToSd();
        drawWifi6Intel();
      }
    }
    return;
  }
  if (currentView == View::kApDoppelganger) {
    if (x < kDesignWidth / 2) {
      stopApDoppelganger();
      drawReconMenu();
    } else {
      resetApDoppelganger();
      drawApDoppelganger();
    }
    return;
  }
  if (currentView == View::kDeauthForensics) {
    const int pages = deauthForensicsPageCount();
    if (pages > 1) {
      if (x < 60) {
        returnToMonitor(7);
      } else if (x < 120) {
        deauthForensicsPage = (deauthForensicsPage - 1 + pages) % pages;
        drawDeauthForensics();
      } else if (x < 180) {
        deauthForensicsPage = (deauthForensicsPage + 1) % pages;
        drawDeauthForensics();
      } else {
        lastDeauthForensicsCsvOk = exportDeauthForensicsToSd();
        drawDeauthForensics();
      }
    } else {
      if (x < 80) {
        returnToMonitor(7);
      } else if (x < 160) {
        clearDeauthForensics();
        drawDeauthForensics();
      } else {
        lastDeauthForensicsCsvOk = exportDeauthForensicsToSd();
        drawDeauthForensics();
      }
    }
    return;
  }
  if (currentView == View::kDeauthMonitor) {
    if (x < kDesignWidth / 2) {
      returnToMonitor(0);
    } else {
      deauthFrameCount = 0;
      disassocFrameCount = 0;
      deauthEventsSinceDraw = 0;
      haveDeauthHit = false;
      drawDeauthMonitor();
    }
    return;
  }
  if (currentView == View::kDeauthAttack) {
    if (x < kDesignWidth / 2) {
      stopDeauthAttack();
      if (deauthAttackReturnView == View::kDeauthSelect) {
        drawDeauthSelect();
      } else {
        drawWifiAudit();
      }
    } else {
      if (deauthAttackActive) {
        stopDeauthAttack();
        drawDeauthAttack();
      } else if (deauthTargetCount > 0) {
        startDeauthAttack();
      }
    }
    return;
  }
  if (currentView == View::kHandshake) {
    if (x < kDesignWidth / 2) {
      stopHandshakeCapture();
      drawWifiAudit();
    } else {
      handshakePulseEnabled = !handshakePulseEnabled;
      recordFirmwareAudit(
          "active_test", "handshake_deauth_pulse", "success",
          handshakePulseEnabled ? "enabled" : "disabled");
      drawHandshake();
    }
    return;
  }
  if (currentView == View::kClientSniffer) {
    const int a = reconResultFooterHit(x, clientCount, true);
    if (a == 0) { stopClientSniffer(); drawHome(); }
    else if (a == 3) { lastClientCsvOk = exportClientsToSd(); drawClientSniffer(); }
    else drawClientSniffer();
    return;
  }
  if (currentView == View::kAttacks) {
    drawHome();
    return;
  }
  if (currentView == View::kWardrive) {
    if (x < kDesignWidth / 2) {
      if (wardriveActive) {
        stopWardrive();
        drawWardrive();
      } else {
        startWardrive();
      }
    } else {
      if (wardriveActive) stopWardrive();
      drawHome();
    }
    return;
  }
  if (currentView == View::kBeaconFlood) {
    if (x < kDesignWidth / 2) {
      stopBeaconFlood();
      drawAttacksMenu();
    } else if (beaconFloodActive) {
      stopBeaconFlood();
      drawBeaconFlood();
    } else {
      startBeaconFlood();
    }
    return;
  }
  if (currentView == View::kBleSpamWatch) {
    if (x < kDesignWidth / 2) {
      returnToMonitor(2);
    } else {
      bleDetectTotal = 0;
      bleDetectSpam = 0;
      bleDetectPeakRate = 0;
      bleDetectRate = 0;
      bleDetectAlert = false;
      bleDetectLastVendor = 0;
      drawBleDetect();
    }
    return;
  }
  if (currentView == View::kProbeLure) {
    if (lureSsid.length() == 0) {  // no-target screen: Back -> Attacks, Home
      stopProbeLure();
      if (x < kDesignWidth / 2) drawAttacksMenu();
      else drawHome();
      return;
    }
    if (x < kDesignWidth / 2) {
      stopProbeLure();
      drawAttacksMenu();
    } else if (probeLureActive) {
      stopProbeLure();
      drawProbeLure();
    } else {
      startProbeLure();
    }
    return;
  }
  if (currentView == View::kEvilPortal) {
    if (x < kDesignWidth / 2) {
      stopEvilPortal();
      drawAttacksMenu();
    } else {
      portalCredsCount = 0;
      lastPortalCred = "";
      const bool removed = !SD.exists(kPortalCredsPath) ||
                           SD.remove(kPortalCredsPath);
      recordFirmwareAudit("storage", "portal_submission_log_clear",
                          removed ? "success" : "failed",
                          String("path=") + kPortalCredsPath);
      portalLogReady = openPortalLog();
      drawEvilPortal();
    }
    return;
  }
  if (currentView == View::kDeauthSelect) {
    if (x < 80) {
      drawWifiResults();
    } else if (x < 160) {
      deauthTargetCount = 0;
      drawDeauthSelect();
    } else if (deauthTargetCount > 0) {
      deauthAttackReturnView = View::kDeauthSelect;
      openDeauthAttackView();
    }
    return;
  }
  if (currentView == View::kWifi) {
    const int pages = max(1, (wifiCount + kMenuPerPage - 1) / kMenuPerPage);
    if (pages > 1) {
      if (x < 48) {
        drawHome();
      } else if (x < 96) {
        wifiPage = (wifiPage - 1 + pages) % pages;
        drawWifiResults();
      } else if (x < 144) {
        wifiPage = (wifiPage + 1) % pages;
        drawWifiResults();
      } else if (x < 192) {
        drawDeauthSelect();
      } else {
        startWifiScanContinuous();
      }
    } else {
      if (x < 80) {
        drawHome();
      } else if (x < 160) {
        drawDeauthSelect();
      } else {
        startWifiScanContinuous();
      }
    }
    return;
  }
  if (currentView == View::kWifiMonitor) {
    if (x < 80) {
      signalMonitorActive = false;
      drawWifiAudit();
    } else if (x < 160) {
      beginWifiSignalMonitor();
    } else {
      signalMonitorActive = false;
      startLocator();
    }
    return;
  }
  if (currentView == View::kBle) {
    const int pages = blePageCount();
    if (pages > 1) {
      if (x < 60) {
        drawHome();
      } else if (x < 120) {
        blePage = (blePage - 1 + pages) % pages;
        drawBleResults();
      } else if (x < 180) {
        blePage = (blePage + 1) % pages;
        drawBleResults();
      } else {
        scanBle();
      }
    } else if (x < kDesignWidth / 2) {
      drawHome();
    } else {
      scanBle();
    }
    return;
  }
  if (currentView == View::kBleDetail) {
    if (x < kDesignWidth / 2) {
      drawBleResults();
    } else {
#ifdef AWOK_GATT_AUDIT
      if (selectedBle.connectable) startGattAudit();
      else scanBle();
#else
      scanBle();
#endif
    }
    return;
  }
#ifdef AWOK_GATT_AUDIT
  if (currentView == View::kBleGattAudit) {
    handleGattTouch(x, y);
    return;
  }
#endif
  if (currentView == View::kWifiAudit) {
    if (x < 48) {
      if (auditReturnView == View::kSaved) {
        drawSavedNetworks();
      } else {
        drawWifiResults();
      }
    } else if (x < 96) {
      beginWifiSignalMonitor();
    } else if (x >= 192) {
      grabHandshake();
    } else if (x >= 144) {
      openDeauthAttackSingle();
    } else {
      const bool wasSaved = isSaved(selectedWifi);
      if (toggleSavedNetwork(selectedWifi)) {
        if (lastSavedSdWriteOk) {
          auditStatus = wasSaved ? "Removed; SD mirror updated."
                                 : "Saved to device + SD card.";
        } else if (sdReady) {
          auditStatus = wasSaved ? "Removed; SD export failed."
                                 : "Saved; SD export failed.";
        } else {
          auditStatus = wasSaved ? "Removed; SD card unavailable."
                                 : "Saved; insert SD to export.";
        }
      } else {
        auditStatus = savedCount >= kMaxSaved ? "Saved list is full."
                                              : "Storage write failed.";
      }
      drawWifiAudit();
    }
    return;
  }
  if (x < kDesignWidth / 2) {
    drawHome();
  } else if (currentView == View::kChannels) {
    scanWifiForChannelMap();
  } else if (currentView == View::kSaved) {
    scanWifi();
  }
}

#ifdef AWOK_CARDPUTER
// The v1.1 keyboard reports the top-left ~ key as backtick or tilde.
// Dispatch the screen's own Back/Cancel/Stop control so nested menus and
// running tools keep their existing cleanup and return behavior.
void handleCardputerEscape() {
  static bool wasDown = false;
  const auto& keys = M5Cardputer.Keyboard.keysState();
  const bool down = M5Cardputer.Keyboard.isKeyPressed('`') ||
                    M5Cardputer.Keyboard.isKeyPressed('~');
  const bool pressed = down && !wasDown;
  wasDown = down;
  if (!pressed) return;
  if (backlightDimmed) { noteActivity(); return; }
  noteActivity();
  if (scanInProgress) return;
  if (currentView == View::kNetworkEdit) {
    // In text entry the plain key keeps typing punctuation; Fn invokes Esc.
    if (keys.fn) cancelNetworkEditor();
    return;
  }
  if (currentView == View::kScreenTest) {
    stopScreenTest();
    return;
  }
  if (currentView == View::kHome && !homeOverlay) {
    if (homePage > 0) {
      --homePage;
      drawHome();
    }
    return;
  }
  // Network Tools shows a Back button while a job runs, but disables it
  // until the job is cancelled. Use the visible Cancel/Stop action first.
  static const char* const actions[] = {
      "Back", "Cancel", "Leave", "Groups", "Stop", "Home"};
  static const char* const runningActions[] = {
      "Cancel", "Stop", "Back", "Leave", "Groups", "Home"};
  const char* const* preferred = networkToolsOpen() &&
                                 cardputerNetworkJobActive()
                                     ? runningActions : actions;
  for (int actionIndex = 0; actionIndex < 6; ++actionIndex) {
    const char* action = preferred[actionIndex];
    const size_t length = strlen(action);
    for (int i = 0; i < display.layout.count; ++i) {
      const MiniLayout::Item& item = display.layout.items[i];
      if (!item.action() || strncmp(item.label, action, length) != 0) continue;
      const char next = item.label[length];
      if (next != '\0' && next != ' ' && next != '/') continue;
      dispatchTouch(item.targetX, item.targetY);
      return;
    }
  }
  if (currentView == View::kHome && homeOverlay) {
    homeOverlay = false;
    homePage = 0;
    drawHome();
  }
}
#endif

bool toolBlocksSerialShortcuts() {
#ifdef AWOK_GATT_AUDIT
  if (gattAuditActive()) return true;
#endif
  return deauthAttackActive || deauthMonitorActive || handshakeCaptureActive ||
         clientSnifferActive || beaconFloodActive || evilPortalActive ||
         wardriveActive || pktmonActive || wpsScanActive || rogueWatchActive ||
         hiddenRevealActive || cameraActive || bleDetectActive ||
         probeLureActive || securityAuditActive || trackerScanActive ||
         bleIntelActive || spectrogramActive || harvesterActive || probeIntelActive || karmaWatchActive ||
         beaconWatchActive || authFloodActive || advancedWatchActive ||
         wifi6IntelActive || deauthForensicsActive || apDoppelgangerActive ||
         locatorActive || fleetHuntActive || topologyActive || linkWardriveActive ||
         linkState == kLinkDiscovering || linkState == kLinkAwaitConfirm;
}

bool stopActiveTools() {
#ifdef AWOK_GATT_AUDIT
  if (gattAuditActive() && !closeGattAudit()) return false;
#endif
  stopWifiScanContinuous();
  if (deauthAttackActive) stopDeauthAttack();
  if (deauthMonitorActive) stopDeauthMonitor();
  if (handshakeCaptureActive) stopHandshakeCapture();
  if (clientSnifferActive) stopClientSniffer();
  if (beaconFloodActive) stopBeaconFlood();
  if (evilPortalActive) stopEvilPortal();
  if (wardriveActive) stopWardrive();
  if (pktmonActive) stopPacketMon();
  if (wpsScanActive) stopWpsScan();
  if (rogueWatchActive) stopRogueWatch();
  if (hiddenRevealActive) stopHiddenReveal();
  if (cameraActive) stopCameraScan();
  if (bleDetectActive) stopBleDetect();
  if (probeLureActive) stopProbeLure();
  if (securityAuditActive) stopSecurityAudit();
  if (trackerScanActive) stopTrackerScan();
  if (bleIntelActive) stopBleIntel();
  if (spectrogramActive) stopSpectrogram();
  if (harvesterActive) stopHarvester();
  if (probeIntelActive) stopProbeIntel();
  if (karmaWatchActive) stopKarmaWatch();
  if (beaconWatchActive) stopBeaconWatch();
  if (authFloodActive) stopAuthFlood();
  if (advancedWatchActive) stopAdvancedWatch();
  if (wifi6IntelActive) stopWifi6Intel();
  if (deauthForensicsActive) stopDeauthForensics();
  if (apDoppelgangerActive) stopApDoppelganger();
  if (locatorActive) stopLocator();
  if (fleetHuntActive) stopFleetHunt();
  if (topologyActive) stopTopologyMap();
  if (linkWardriveActive) {
    if (fleetActive) fleetLeave();
    else stopLinkWardrive();
  }
  if (linkState == kLinkDiscovering || linkState == kLinkAwaitConfirm) {
    linkCancelPairing();
  }
  return true;
}

void handleSerial() {
  if (handleDeviceHealthSerial()) return;
  if (networkToolsOpen()) {
    handleNetworkSerial();
    return;
  }
  if (!Serial.available() || scanInProgress) return;
  noteActivity();
  if (Serial.peek() == '$') {
    String line = Serial.readStringUntil('\n');
    line.trim();
    if (line.startsWith("$CMD,")) {
      const int firstSep = line.indexOf(',');
      const int secondSep = line.indexOf(',', firstSep + 1);
      const uint8_t op = line.substring(firstSep + 1, secondSep > 0 ? secondSep : line.length()).toInt();
      const uint8_t arg = secondSep > 0 ? line.substring(secondSep + 1).toInt() : 0;
      linkDispatchCommand(op, arg);
      return;
    }
  }
  const char command = static_cast<char>(tolower(Serial.read()));
  if (toolBlocksSerialShortcuts()) {
    if (command == 'h') {
      if (stopActiveTools()) drawHome();
#ifdef AWOK_GATT_AUDIT
      else drawGattAudit();
#endif
    }
    return;
  }
  if (command == 'm') startDeauthMonitor();
  if (command == 'p') startClientSniffer();
  if (command == 'k') startPacketMon();
  if (command == 'g') drawGps();
  if (command == 'n') openLinkWardrive();
  if (command == 'u') {
    cycleGpsBaud();
    if (currentView == View::kGps) redrawGpsPage();
    if (currentView == View::kSettings) drawSettings();
  }
  if (command == 't') openSettings();
  if (command == 'r') {
    gpsRawEcho = !gpsRawEcho;
    setSettingFlag(kSettingNmeaEcho, gpsRawEcho);
    saveDeviceSettings();
    Serial.printf("\n[gps] raw echo %s\n", gpsRawEcho ? "ON" : "OFF");
    if (currentView == View::kSettings) drawSettings();
  }
  if (command == 'f') fleetStartWardrive();
  if (command == 'j') fleetArm();
  if (command == 'w') startWifiScanContinuous();
  if (command == 'c') {
    if (wifiCount) {
      drawChannelMap();
    } else {
      scanWifiForChannelMap();
    }
  }
  if (command == 'b') scanBle();
  if (command == 's') drawSavedNetworks();
  if (command == 'd') {
    initializeSdCard();
    if (sdReady) {
      initializeFirmwareAudit();
      recordFirmwareAudit("system", "sd_retry", "success", "card mounted");
      lastSavedSdWriteOk = exportSavedNetworksToSd();
      if (wifiCount) lastScanSdWriteOk = exportWifiScanToSd();
      if (bleCount) lastBleScanSdWriteOk = exportBleScanToSd();
    }
    drawHome();
  }
  if (command == 'h') drawHome();
}
