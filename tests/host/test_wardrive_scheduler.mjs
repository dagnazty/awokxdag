// Exercise the firmware's radio handoff with mocked Wi-Fi and NimBLE drivers.
import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import vm from 'node:vm';

const main = readFileSync(new URL('../../AWOKxDAG/AWOKxDAG.ino', import.meta.url), 'utf8');
const gps = readFileSync(new URL('../../AWOKxDAG/gps.ino', import.meta.url), 'utf8');

function extract(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  let end = source.indexOf('{', start) + 1;
  for (let depth = 1; depth; ++end) {
    if (source[end] === '{') ++depth;
    if (source[end] === '}') --depth;
  }
  return source.slice(start, end);
}

function scheduler(startResults = [true]) {
  let now = 0;
  const calls = [];
  let scanning = false;
  const scan = {
    start: () => {
      const result = startResults.shift() ?? true;
      calls.push(`ble-start:${result}`);
      scanning = result;
      return result;
    },
    stop: () => { calls.push('ble-stop'); scanning = false; },
    clearResults: () => { calls.push('ble-clear'); },
    isScanning: () => scanning,
  };
  const context = vm.createContext({
    millis: () => now,
    NimBLEDevice: {getScan: () => scan},
    RadioPhase: {kWifi: 'wifi', kBle: 'ble'},
    UINT16_MAX: 65535,
    Serial: {println: () => {}, printf: () => {}},
    radioEnterWifiPhase: s => {
      s.phase = 'wifi'; s.phaseStartMs = now; s.wifiScanDone = false;
      s.enterWifi?.();
    },
  });
  const helper = extract(main, 'static void radioTryStartBleScan(')
    .replace(/static void radioTryStartBleScan\(RadioScheduler& s, NimBLEScan\* scan,\s*uint32_t now\)/,
             'function radioTryStartBleScan(s, scan, now)');
  const tick = extract(main, 'void radioSchedulerTick(RadioScheduler& s)')
    .replace('void radioSchedulerTick(RadioScheduler& s)', 'function radioSchedulerTick(s)');
  const javascript = (helper + '\n' + tick)
    .replaceAll('RadioPhase::', 'RadioPhase.')
    .replaceAll('NimBLEDevice::getScan()', 'NimBLEDevice.getScan()')
    .replaceAll('scan->', 'scan.')
    .replaceAll('static_cast<unsigned>(s.bleStartFailures)', 's.bleStartFailures')
    .replaceAll('const uint32_t ', 'const ')
    .replaceAll('NimBLEScan* scan = ', 'const scan = ');
  vm.runInContext(javascript, context);
  const state = {
    active: true, bleAvailable: true, phase: 'wifi', phaseStartMs: 0,
    wifiWindowMs: 30000, bleWindowMs: 8000, wifiScanDone: true,
    bleScanning: false, bleStartFailures: 0, lastBleStartAttemptMs: 0,
    exitWifi: () => calls.push('wifi-stop'),
    enterWifi: () => calls.push('wifi-start'),
  };
  return {context, calls, state, setNow: value => { now = value; }};
}

test('one completed Wi-Fi sweep hands off to BLE before the 30-second cap', () => {
  const run = scheduler();
  run.setNow(5000);
  run.context.radioSchedulerTick(run.state);
  assert.equal(run.state.phase, 'ble');
  assert.equal(run.state.bleScanning, true);
  assert.deepEqual(run.calls.slice(0, 3), ['wifi-stop', 'ble-clear', 'ble-start:true']);
  assert.match(gps, /if \(wardriveSched\.bleAvailable\) wardriveSched\.wifiScanDone = true;/);
  assert.match(gps, /else WiFi\.scanNetworks\(true, true, false, 120\);/);
});

test('a failed BLE scan is reported as stopped and retried within its window', () => {
  const run = scheduler([false, true]);
  run.setNow(5000);
  run.context.radioSchedulerTick(run.state);
  assert.equal(run.state.phase, 'ble');
  assert.equal(run.state.bleScanning, false);
  assert.equal(run.state.bleStartFailures, 1);
  run.setNow(5500);
  run.context.radioSchedulerTick(run.state);
  assert.equal(run.calls.filter(x => x.startsWith('ble-start')).length, 1);
  run.setNow(6000);
  run.context.radioSchedulerTick(run.state);
  assert.equal(run.state.bleScanning, true);
  assert.equal(run.calls.filter(x => x.startsWith('ble-start')).length, 2);
  run.setNow(13000);
  run.context.radioSchedulerTick(run.state);
  assert.equal(run.state.phase, 'wifi');
  assert.equal(run.state.wifiScanDone, false);
  assert.ok(run.calls.includes('ble-stop'));
  assert.ok(run.calls.includes('wifi-start'));
});

test('the solo Wi-Fi exit stops the hardware scan before clearing Arduino results', () => {
  const calls = [];
  const context = vm.createContext({
    esp_wifi_scan_stop: () => calls.push('hardware-stop'),
    WiFi: {scanDelete: () => calls.push('delete-results')},
  });
  vm.runInContext(extract(gps, 'static void wardriveExitWifi()')
    .replace('static void wardriveExitWifi()', 'function wardriveExitWifi()'), context);
  context.wardriveExitWifi();
  assert.deepEqual(calls, ['hardware-stop', 'delete-results']);
});
