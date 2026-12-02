#include "beacon_clock.h"

#include <cassert>
#include <cstring>

using BeaconClock::Detector;
using BeaconClock::Evidence;
using BeaconClock::Sample;

static_assert(sizeof(Detector) <= 8192, "Beacon detector must stay bounded");

namespace {

Sample beacon(uint8_t identity, uint8_t channel, uint64_t rxUs,
              int64_t offsetUs, uint16_t sequence) {
  Sample sample = {};
  sample.bssid[0] = 0x02;
  sample.bssid[5] = identity;
  sample.channel = channel;
  sample.rxUs = rxUs;
  sample.tsfUs = static_cast<uint64_t>(static_cast<int64_t>(rxUs) + offsetUs);
  sample.sequence = sequence;
  sample.rssi = -55;
  return sample;
}

bool feed(Detector& detector, uint8_t identity, uint8_t channel,
          uint64_t rxUs, int64_t offsetUs, uint16_t sequence,
          Evidence& evidence) {
  return detector.observe(beacon(identity, channel, rxUs, offsetUs, sequence),
                          evidence);
}

void detectsInterleavedClocks() {
  Detector detector;
  Evidence evidence = {};
  const int64_t a = 10000000;
  const int64_t b = 15000000;

  assert(!feed(detector, 1, 6, 1000000, a, 100, evidence));
  assert(!feed(detector, 1, 6, 1100000, a, 101, evidence));
  assert(!feed(detector, 1, 6, 1200000, b, 500, evidence));
  assert(!feed(detector, 1, 6, 1300000, b, 501, evidence));
  assert(!feed(detector, 1, 6, 1400000, a, 102, evidence));
  assert(!feed(detector, 1, 6, 1500000, a, 103, evidence));
  assert(!feed(detector, 1, 6, 1600000, b, 502, evidence));
  assert(feed(detector, 1, 6, 1700000, b, 503, evidence));

  assert(evidence.bssid[0] == 0x02 && evidence.bssid[5] == 1);
  assert(evidence.channel == 6);
  assert(evidence.clockSeparationUs == 5000000);
  assert(evidence.trackSamples[0] == 4 && evidence.trackSamples[1] == 4);
  assert(evidence.qualifiedRuns[0] == 2 && evidence.qualifiedRuns[1] == 2);
  assert(evidence.observedSpanUs == 700000);
  assert(!feed(detector, 1, 6, 1800000, a, 104, evidence));
  assert(!feed(detector, 1, 6, 1900000, b, 504, evidence));
}

void ignoresOneRebootOrReset() {
  Detector detector;
  Evidence evidence = {};
  for (uint16_t i = 0; i < 8; ++i) {
    const int64_t offset = i < 4 ? 15000000 : 1000000;
    const uint16_t sequence = i < 4 ? static_cast<uint16_t>(100 + i)
                                     : static_cast<uint16_t>(i - 4);
    assert(!feed(detector, 2, 1, 1000000 + i * 100000, offset,
                 sequence, evidence));
  }
}

void ignoresOneOutlierAndDuplicateSequences() {
  Detector detector;
  Evidence evidence = {};
  assert(!feed(detector, 3, 11, 1000000, 10000000, 100, evidence));
  assert(!feed(detector, 3, 11, 1100000, 10000000, 101, evidence));
  assert(!feed(detector, 3, 11, 1200000, 15000000, 500, evidence));
  assert(!feed(detector, 3, 11, 1300000, 10000000, 102, evidence));
  assert(!feed(detector, 3, 11, 1400000, 10000000, 103, evidence));
  assert(!feed(detector, 3, 11, 1500000, 15000000, 500, evidence));
  assert(!feed(detector, 3, 11, 1600000, 10000000, 104, evidence));
  assert(!feed(detector, 3, 11, 1700000, 10000000, 105, evidence));
}

void replacementCandidateDoesNotInheritOutlierRun() {
  Detector detector;
  Evidence evidence = {};
  assert(!feed(detector, 9, 6, 1000000, 10000000, 100, evidence));
  assert(!feed(detector, 9, 6, 1100000, 10000000, 101, evidence));
  assert(!feed(detector, 9, 6, 1200000, 15000000, 500, evidence));
  assert(!feed(detector, 9, 6, 1300000, 20000000, 700, evidence));
  assert(!feed(detector, 9, 6, 1400000, 10000000, 102, evidence));
  assert(!feed(detector, 9, 6, 1500000, 10000000, 103, evidence));
  assert(!feed(detector, 9, 6, 1600000, 20000000, 701, evidence));
  assert(!feed(detector, 9, 6, 1700000, 20000000, 702, evidence));
  assert(!feed(detector, 9, 6, 1800000, 20000000, 703, evidence));
}

void isolatesChannelsAndBssids() {
  Detector detector;
  Evidence evidence = {};
  const uint8_t channels[8] = {1, 1, 6, 6, 1, 1, 6, 6};
  for (uint16_t i = 0; i < 8; ++i) {
    const int64_t offset = channels[i] == 1 ? 10000000 : 15000000;
    const uint16_t sequence = channels[i] == 1 ? static_cast<uint16_t>(100 + i)
                                                  : static_cast<uint16_t>(500 + i);
    assert(!feed(detector, 4, channels[i], 1000000 + i * 100000,
                 offset, sequence, evidence));
  }

  detector.reset();
  for (uint16_t i = 0; i < 8; ++i) {
    const uint8_t identity = i % 4 < 2 ? 4 : 5;
    const int64_t offset = identity == 4 ? 10000000 : 15000000;
    assert(!feed(detector, identity, 6, 2000000 + i * 100000,
                 offset, static_cast<uint16_t>(100 + i), evidence));
  }
}

void forgetsLongGaps() {
  Detector detector;
  Evidence evidence = {};
  assert(!feed(detector, 6, 6, 1000000, 10000000, 100, evidence));
  assert(!feed(detector, 6, 6, 1100000, 10000000, 101, evidence));
  assert(!feed(detector, 6, 6, 1200000, 15000000, 500, evidence));
  assert(!feed(detector, 6, 6, 1300000, 15000000, 501, evidence));
  assert(!feed(detector, 6, 6, 32000000, 10000000, 102, evidence));
  assert(!feed(detector, 6, 6, 32100000, 10000000, 103, evidence));
  assert(!feed(detector, 6, 6, 32200000, 15000000, 502, evidence));
  assert(!feed(detector, 6, 6, 32300000, 15000000, 503, evidence));
}

void rejectsOutOfOrderAndReplayedFrames() {
  Detector detector;
  Evidence evidence = {};
  assert(!feed(detector, 7, 6, 1000000, 10000000, 100, evidence));
  assert(!feed(detector, 7, 6, 1100000, 10000000, 101, evidence));
  assert(!feed(detector, 7, 6, 1200000, 15000000, 500, evidence));
  assert(!feed(detector, 7, 6, 1300000, 15000000, 501, evidence));
  assert(!feed(detector, 7, 6, 1400000, 10000000, 102, evidence));
  assert(!feed(detector, 7, 6, 1500000, 10000000, 103, evidence));

  // This would complete the second clock's second run if accepted.
  assert(!feed(detector, 7, 6, 1600000, 15000000, 502, evidence));
  assert(!feed(detector, 7, 6, 1550000, 15000000, 503, evidence));
  assert(!feed(detector, 7, 6, 1700000, 15000000, 501, evidence));
  assert(!feed(detector, 7, 6, 1800000, 15000000, 502, evidence));
}

void handlesNegativeOffsetsAndSequenceWrap() {
  Detector detector;
  Evidence evidence = {};
  const int64_t a = -1000000;
  const int64_t b = 5000000;
  assert(!feed(detector, 8, 6, 2000000, a, 4094, evidence));
  assert(!feed(detector, 8, 6, 2100000, a, 4095, evidence));
  assert(!feed(detector, 8, 6, 2200000, b, 100, evidence));
  assert(!feed(detector, 8, 6, 2300000, b, 101, evidence));
  assert(!feed(detector, 8, 6, 2400000, a, 0, evidence));
  assert(!feed(detector, 8, 6, 2500000, a, 1, evidence));
  assert(!feed(detector, 8, 6, 2600000, b, 102, evidence));
  assert(feed(detector, 8, 6, 2700000, b, 103, evidence));
  assert(evidence.clockSeparationUs == 6000000);
}

}  // namespace

int main() {
  detectsInterleavedClocks();
  ignoresOneRebootOrReset();
  ignoresOneOutlierAndDuplicateSequences();
  replacementCandidateDoesNotInheritOutlierRun();
  isolatesChannelsAndBssids();
  forgetsLongGaps();
  rejectsOutOfOrderAndReplayedFrames();
  handlesNegativeOffsetsAndSequenceWrap();
}
