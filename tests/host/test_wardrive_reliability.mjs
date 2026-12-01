// Fault-inject the firmware's write and fleet ACK paths without an SD card or radio.
import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import vm from 'node:vm';

const gps = readFileSync(new URL('../../AWOKxDAG/gps.ino', import.meta.url), 'utf8');
const link = readFileSync(new URL('../../AWOKxDAG/link.ino', import.meta.url), 'utf8');

function extract(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  let end = source.indexOf('{', start) + 1, depth = 1;
  while (depth) {
    if (source[end] === '{') ++depth;
    if (source[end] === '}') --depth;
    ++end;
  }
  return source.slice(start, end);
}

function writer({ready = true, short = false, flushError = false} = {}) {
  let fileSize = 100, flushes = 0, closes = 0;
  const file = {
    println: line => {
      const written = line.length + (short ? 1 : 2);
      fileSize += written;
      return written;
    },
    flush: () => { ++flushes; },
    getWriteError: () => flushError && flushes > 0,
    size: () => fileSize,
  };
  const c = vm.createContext({
    wardriveCsvReady: ready, g_wardriveFile: file, sdReady: true,
    wardriveStats: {rows: 0, bytes: 100, flushedRows: 0, lastFlushMs: 0,
      didFlush: false, writeError: false},
    millis: () => 1234, Serial: {println: () => {}},
    closeWardriveCsv: () => { ++closes; },
  });
  const code = extract(gps, 'static bool wardriveEmitRow(const char* line')
    .replace(/static bool wardriveEmitRow\([^)]*\)/,
      'function wardriveEmitRow(line, len, durable = false)')
    .replace(/#ifdef AWOK_HEADLESS[\s\S]*?#endif/g, '')
    .replace(/\bbool (saved|failed|streamed)\b/g, 'let $1')
    .replace('const size_t written', 'const written');
  vm.runInContext(code, c);
  return {c, flushes: () => flushes, closes: () => closes};
}

test('a missing SD file or short write cannot count a sighting', () => {
  const missing = writer({ready: false});
  assert.equal(missing.c.wardriveEmitRow('row', 3), false);
  assert.equal(missing.c.wardriveStats.rows, 0);

  const short = writer({short: true});
  assert.equal(short.c.wardriveEmitRow('row', 3), false);
  assert.equal(short.c.wardriveStats.rows, 0);
  assert.equal(short.c.wardriveStats.writeError, true);
  assert.equal(short.c.wardriveCsvReady, false);
  assert.equal(short.c.sdReady, false);
  assert.equal(short.closes(), 1);
});

test('fleet rows become acceptable only after a successful flush', () => {
  const failed = writer({flushError: true});
  assert.equal(failed.c.wardriveEmitRow('peer', 4, true), false);
  assert.equal(failed.flushes(), 1);
  assert.equal(failed.c.wardriveStats.rows, 0);

  const saved = writer();
  assert.equal(saved.c.wardriveEmitRow('peer', 4, true), true);
  assert.equal(saved.flushes(), 1);
  assert.equal(saved.c.wardriveStats.rows, 1);
  assert.equal(saved.c.wardriveStats.flushedRows, 1);
  assert.equal(saved.c.wardriveStats.didFlush, true);
});

function coordinator() {
  const incoming = [];
  let canStore = true;
  const c = vm.createContext({
    fleetCoordinator: true, fleetSessionId: 7, fleetDriveEpoch: 1,
    fleetMembers: [{ackSeq: 0, rows: 0, lastSeenMs: 0, senderRunId: 11}],
    fleetRowRing: {pop: row => {
      if (!incoming.length) return false;
      Object.assign(row, incoming.shift());
      return true;
    }},
    fleetIndexOfMac: () => 0, millis: () => 1234,
    wardriveStats: {rows: 0},
    wardriveEmitPeerRow: () => {
      if (!canStore) return false;
      ++c.wardriveStats.rows;
      return true;
    },
  });
  const code = extract(link, 'void fleetCoordDrainRows()')
    .replace('void fleetCoordDrainRows()', 'function fleetCoordDrainRows()')
    .replace('int drained = 0;', 'let drained = 0;')
    .replace('FleetWardriveRow r;', 'const r = {};')
    .replace('const int m', 'const m')
    .replace('const uint32_t before', 'const before');
  vm.runInContext(code, c);
  return {
    c,
    send: (seq, driveEpoch = 1, senderRunId = 11) => {
      incoming.push({seq, sessionId: 7, driveEpoch, senderRunId, src: [1]});
      c.fleetCoordDrainRows();
    },
    fail: value => { canStore = value; },
  };
}

test('fleet ACK waits for missing sequence and failed storage', () => {
  const f = coordinator();
  f.send(1, 0);  // a late row from the previous drive
  f.send(1, 1, 12);  // a late row from the worker's previous incarnation
  assert.equal(f.c.fleetMembers[0].ackSeq, 0);
  f.send(2);
  assert.equal(f.c.fleetMembers[0].ackSeq, 0);
  f.fail(false);
  f.send(1);
  assert.equal(f.c.fleetMembers[0].ackSeq, 0);
  f.fail(true);
  f.send(1);
  assert.equal(f.c.fleetMembers[0].ackSeq, 1);
  f.send(2);
  assert.equal(f.c.fleetMembers[0].ackSeq, 2);
  assert.equal(f.c.fleetMembers[0].rows, 2);
});

test('a full worker ring keeps older unacknowledged rows and sequence numbers', () => {
  const c = vm.createContext({
    fleetOutRing: new Array(3), fleetOutHead: 0, fleetOutTail: 0,
    kFleetRowRingSlots: 3, fleetRowQueueDrops: 0, fleetRowSeq: 0,
    fleetSessionId: 7, fleetDriveEpoch: 1, fleetSenderRunId: 11,
    linkSelfMac: new Uint8Array(6),
    fleetLocalLocation: () => ({valid: false}),
    wardriveClockReady: () => true,
    gpsTimestampEpoch: () => 1795791600,
    Serial: {printf: () => {}},
    memcpy: (target, source) => { target.set(source); },
    strncpy: (target, source) => source,
  });
  const code = extract(link, 'bool fleetQueueOutRow(')
    .replace(/bool fleetQueueOutRow\([\s\S]*?\) \{/,
      'function fleetQueueOutRow(id, name, auth, channel, rssi, isBle) {')
    .replace('const int next', 'const next')
    .replace('FleetWardriveRow r;',
      'const r = {src:new Uint8Array(6), id:new Uint8Array(6), name:""};')
    .replace('static_cast<int8_t>(rssi)', 'rssi')
    .replace('uint32_t(gpsTimestampEpoch())', 'Number(gpsTimestampEpoch())')
    .replace('const FleetLocation fix', 'const fix')
    .replaceAll('NAN', 'NaN')
    .replace('(unsigned long)fleetRowQueueDrops', 'fleetRowQueueDrops')
    .replace('sizeof(r.name) - 1', '32');
  vm.runInContext(code, c);
  const enqueue = () => c.fleetQueueOutRow(new Uint8Array(6), {c_str: () => 'AP'}, 0, 1, -50, false);
  assert.equal(enqueue(), true);
  assert.equal(c.fleetOutRing[0].observedUtc, 1795791600);
  assert.equal(enqueue(), true);
  const oldest = c.fleetOutRing[0];
  assert.equal(enqueue(), false);
  assert.equal(c.fleetOutRing[0], oldest);
  assert.equal(c.fleetRowSeq, 2);
  assert.equal(c.fleetRowQueueDrops, 1);
  c.fleetOutTail = 1;  // coordinator ACKed the oldest row
  assert.equal(enqueue(), true);
  assert.equal(c.fleetRowSeq, 3);
});

test('worker ignores ACKs from an old drive or prior reboot', () => {
  const self = new Uint8Array([1, 2, 3, 4, 5, 6]);
  const coordinatorMac = new Uint8Array([6, 5, 4, 3, 2, 1]);
  const c = vm.createContext({
    fleetSessionId: 7, fleetDriveEpoch: 3, fleetSenderRunId: 22,
    fleetRowSeq: 2, fleetAckedSeq: 0, linkSelfMac: self,
    fleetCoordinatorMac: coordinatorMac, kFleetProtoVersion: 3,
    memcmp: (a, b, n) => a.slice(0, n).every((value, i) => value === b[i]) ? 0 : 1,
  });
  const code = extract(link, 'void fleetOnAckFrame(')
    .replace(/void fleetOnAckFrame\([^)]*\)/,
      'function fleetOnAckFrame(data, sender)')
    .replace('FleetAck a;', 'const a = {};')
    .replace('memcpy(&a, data, sizeof(a));', 'Object.assign(a, data);');
  vm.runInContext(code, c);
  const ack = (changes = {}, sender = coordinatorMac) => c.fleetOnAckFrame({
    version: 3, sessionId: 7, driveEpoch: 3, senderRunId: 22,
    targetMac: self, seq: 1, ...changes,
  }, sender);
  ack({driveEpoch: 1});
  ack({senderRunId: 11});
  ack({version: 2});
  ack({seq: 3});
  ack({}, self);
  assert.equal(c.fleetAckedSeq, 0);
  ack();
  assert.equal(c.fleetAckedSeq, 1);
});

test('new drive epoch stops a missed drive and stale rosters cannot restart it', () => {
  let stopped = 0;
  const c = vm.createContext({
    fleetDriveEpoch: 1, fleetRowSeq: 10, fleetAckedSeq: 9,
    linkWardriveActive: true,
    fleetStopLocal: () => { ++stopped; c.linkWardriveActive = false; },
  });
  const code = extract(link, 'bool fleetAdoptDriveEpoch(')
    .replace('bool fleetAdoptDriveEpoch(uint32_t nextEpoch)',
      'function fleetAdoptDriveEpoch(nextEpoch)')
    .replace('int32_t(nextEpoch - fleetDriveEpoch)',
      '(nextEpoch - fleetDriveEpoch)');
  vm.runInContext(code, c);
  assert.equal(c.fleetAdoptDriveEpoch(2), true);  // missed Stop roster
  assert.equal(stopped, 1);
  assert.equal(c.fleetDriveEpoch, 2);
  assert.equal(c.fleetRowSeq, 0);
  assert.equal(c.fleetAckedSeq, 0);
  assert.equal(c.fleetAdoptDriveEpoch(1), false); // delayed old Go roster
  assert.equal(c.fleetDriveEpoch, 2);
  assert.equal(c.fleetAdoptDriveEpoch(3), true);  // next Go
  assert.equal(c.fleetDriveEpoch, 3);
});

test('coordinator drains old drive rows before publishing Stop epoch', () => {
  const events = [];
  const c = vm.createContext({
    fleetCoordinator: true, fleetWardriveOn: true, fleetDriveEpoch: 1,
    fleetStopLocal: () => events.push(`drain:${c.fleetDriveEpoch}`),
    fleetBroadcastRoster: () => events.push(`roster:${c.fleetDriveEpoch}`),
  });
  vm.runInContext(extract(link, 'void fleetStopWardrive()')
    .replace('void fleetStopWardrive()', 'function fleetStopWardrive()'), c);
  c.fleetStopWardrive();
  assert.deepEqual(events, ['drain:1', 'roster:2']);
  assert.equal(c.fleetWardriveOn, false);
});

test('a worker reboot resets only that member ACK once', () => {
  const mac = new Uint8Array([1, 2, 3, 4, 5, 6]);
  const member = {mac, caps: 5, senderRunId: 11, ackSeq: 10,
    rows: 10, lastSeenMs: 0};
  const c = vm.createContext({
    fleetCoordinator: true, fleetSessionId: 7, fleetMemberCount: 1,
    kFleetMaxNodes: 6, fleetMembers: [member], linkWardriveActive: true,
    linkInWindow: false, currentView: 0, View: {kLinkWardrive: 1},
    fleetIndexOfMac: () => 0, millis: () => 1234,
    Serial: {printf: () => {}},
  });
  const code = extract(link, 'void fleetCoordHandleJoin(')
    .replace('void fleetCoordHandleJoin(const LinkPacket& p)',
      'function fleetCoordHandleJoin(p)')
    .replace('int idx', 'let idx')
    .replace('bool rosterChanged', 'let rosterChanged')
    .replace('View::kLinkWardrive', 'View.kLinkWardrive');
  vm.runInContext(code, c);
  c.fleetCoordHandleJoin({sessionId: 7, masterMillis: 22, networks: 0,
    srcMac: mac, flags: 5});
  assert.equal(member.senderRunId, 22);
  assert.equal(member.ackSeq, 0);
  member.ackSeq = 3;
  c.fleetCoordHandleJoin({sessionId: 7, masterMillis: 22, networks: 0,
    srcMac: mac, flags: 5});
  assert.equal(member.ackSeq, 3);  // heartbeat with same run ID
});

test('timed-out worker rejoins at its confirmed ACK baseline', () => {
  const mac = new Uint8Array([1, 2, 3, 4, 5, 6]);
  const c = vm.createContext({
    fleetCoordinator: true, fleetSessionId: 7, fleetMemberCount: 0,
    kFleetMaxNodes: 6, fleetMembers: [{mac: new Uint8Array(6)}],
    linkWardriveActive: true, linkInWindow: false,
    currentView: 0, View: {kLinkWardrive: 1},
    fleetIndexOfMac: () => -1, millis: () => 1234,
    memcpy: (target, source) => { target.set(source); },
    fleetDealRoster: () => {}, Serial: {printf: () => {}},
  });
  const code = extract(link, 'void fleetCoordHandleJoin(')
    .replace('void fleetCoordHandleJoin(const LinkPacket& p)',
      'function fleetCoordHandleJoin(p)')
    .replace('int idx', 'let idx')
    .replace('bool rosterChanged', 'let rosterChanged')
    .replace('View::kLinkWardrive', 'View.kLinkWardrive');
  vm.runInContext(code, c);
  c.fleetCoordHandleJoin({sessionId: 7, masterMillis: 11, networks: 18,
    srcMac: mac, flags: 5});
  assert.equal(c.fleetMembers[0].ackSeq, 18);
  assert.equal(c.fleetMembers[0].senderRunId, 11);
  const f = coordinator();
  f.c.fleetMembers[0].ackSeq = c.fleetMembers[0].ackSeq;
  f.send(19);
  assert.equal(f.c.fleetMembers[0].ackSeq, 19);
});

test('fleet row pairs worker time with worker position, or coordinator time with coordinator position', () => {
  const start = gps.indexOf('const FleetLocation observed = fleetLocation(',
    gps.indexOf('bool wardriveEmitPeerRow('));
  const end = gps.indexOf('char lat[20]', start);
  assert.ok(start >= 0 && end > start);
  const code = gps.slice(start, end)
    .replaceAll('const FleetLocation ', 'const ')
    .replaceAll('const String ', 'const ')
    .replaceAll('const bool ', 'const ')
    .replaceAll('.length()', '.length');
  const coordinatorFix = {valid: true, lat: 2, lon: 2, alt: 0};
  const choose = new Function('r', 'fleetLocation', 'wigleTimestampUtcAt',
    'fleetLocalLocation', 'wigleTimestampUtc', `${code}\nreturn {fix, ts};`);
  const run = r => choose(r,
    (lat, lon, alt) => ({valid: Number.isFinite(lat) && Number.isFinite(lon), lat, lon, alt}),
    epoch => epoch ? 'worker-time' : '',
    () => coordinatorFix,
    () => 'coordinator-time');
  assert.deepEqual(run({lat: 1, lon: 1, alt: 0, observedUtc: 1}),
    {fix: {valid: true, lat: 1, lon: 1, alt: 0}, ts: 'worker-time'});
  assert.deepEqual(run({lat: NaN, lon: NaN, alt: 0, observedUtc: 1}),
    {fix: coordinatorFix, ts: 'coordinator-time'});
  assert.deepEqual(run({lat: 1, lon: 1, alt: 0, observedUtc: 0}),
    {fix: coordinatorFix, ts: 'coordinator-time'});
});
