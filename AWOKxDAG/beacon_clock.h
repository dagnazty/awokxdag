#pragma once

#include <limits.h>
#include <stdint.h>
#include <string.h>

// A beacon's TSF is the AP's microsecond clock at transmission. Comparing it
// with the local receive clock gives an offset that should stay nearly fixed
// for one transmitter. Two recurring, incompatible offsets on one BSSID and
// channel are evidence of a clock conflict, not proof of its cause.
namespace BeaconClock {

struct Sample {
  uint8_t bssid[6];
  uint8_t channel;
  uint64_t tsfUs;
  uint64_t rxUs;       // Monotonic capture timestamp, extended past 32-bit wraps.
  uint16_t sequence;   // Decoded 12-bit 802.11 sequence number (not control bits).
  int8_t rssi;
};

struct Evidence {
  uint8_t bssid[6];
  uint8_t channel;
  uint64_t clockSeparationUs;
  uint16_t trackSamples[2];
  uint8_t qualifiedRuns[2];
  uint64_t observedSpanUs;
};

class Detector {
 public:
  enum { kCapacity = 32 };

  Detector() { reset(); }

  void reset() { memset(slots_, 0, sizeof(slots_)); }

  // Returns true once per observation window when both clocks have produced
  // two separate runs of at least two advancing beacons (A2 B2 A2 B2).
  // `evidence` is only written on true. This is safe to call in a main loop;
  // it does not allocate, wait, or retain a pointer to `sample`.
  bool observe(const Sample& sample, Evidence& evidence) {
    if (sample.channel == 0 || sample.sequence > 0x0fff ||
        sample.tsfUs > static_cast<uint64_t>(INT64_MAX) ||
        sample.rxUs > static_cast<uint64_t>(INT64_MAX)) {
      return false;
    }

    Slot* slot = findSlot(sample);
    if (slot == nullptr) {
      slot = replacementSlot();
      startSlot(*slot, sample);
      return false;
    }

    if (sample.rxUs <= slot->lastRxUs) return false;
    if (sample.rxUs - slot->lastRxUs > kMaxGapUs ||
        sample.rxUs - slot->firstRxUs > kMaxWindowUs) {
      startSlot(*slot, sample);
      return false;
    }

    // Both timestamps are nonnegative and at most INT64_MAX, so subtraction
    // cannot overflow a signed 64-bit integer in either direction.
    const int64_t offset = static_cast<int64_t>(sample.tsfUs) -
                           static_cast<int64_t>(sample.rxUs);
    const uint64_t fromFirst = distance(offset, slot->tracks[0].offset);
    int trackIndex = -1;
    bool startedTrack = false;
    if (fromFirst <= kOffsetToleranceUs) {
      trackIndex = 0;
    } else if (slot->tracks[1].used &&
               distance(offset, slot->tracks[1].offset) <= kOffsetToleranceUs) {
      trackIndex = 1;
    } else if (fromFirst >= kMinSeparationUs &&
               (!slot->tracks[1].used || slot->tracks[1].samples == 1)) {
      // One isolated bad timestamp must not permanently occupy the second
      // track. A later incompatible candidate may replace it until it gains
      // a second coherent sample.
      if (slot->tracks[1].used && slot->activeTrack == 1) {
        slot->runSamples = 0;
      }
      startTrack(slot->tracks[1], sample, offset);
      trackIndex = 1;
      startedTrack = true;
    } else {
      return false;
    }

    Track& track = slot->tracks[trackIndex];
    if (!startedTrack) {
      if (sample.tsfUs <= track.lastTsfUs) return false;
      const uint16_t advance = static_cast<uint16_t>(
          (sample.sequence - track.lastSequence) & 0x0fff);
      if (advance == 0 || advance >= 2048) return false;
      if (track.samples < UINT16_MAX) ++track.samples;
      track.lastTsfUs = sample.tsfUs;
      track.lastSequence = sample.sequence;
      track.lastRxUs = sample.rxUs;
    }

    if (slot->activeTrack == trackIndex) {
      if (slot->runSamples < 2) ++slot->runSamples;
    } else {
      Track& previous = slot->tracks[slot->activeTrack];
      if (slot->runSamples >= 2 && previous.qualifiedRuns < UINT8_MAX) {
        ++previous.qualifiedRuns;
      }
      slot->activeTrack = static_cast<int8_t>(trackIndex);
      slot->runSamples = 1;
    }
    slot->lastRxUs = sample.rxUs;

    if (slot->emitted) return false;
    uint8_t runs[2] = {slot->tracks[0].qualifiedRuns,
                       slot->tracks[1].qualifiedRuns};
    if (slot->runSamples >= 2 && runs[slot->activeTrack] < UINT8_MAX) {
      ++runs[slot->activeTrack];
    }
    if (slot->tracks[0].samples < 4 || slot->tracks[1].samples < 4 ||
        runs[0] < 2 || runs[1] < 2) {
      return false;
    }

    slot->emitted = true;
    memcpy(evidence.bssid, sample.bssid, sizeof(evidence.bssid));
    evidence.channel = sample.channel;
    evidence.clockSeparationUs = distance(slot->tracks[0].offset,
                                          slot->tracks[1].offset);
    evidence.trackSamples[0] = slot->tracks[0].samples;
    evidence.trackSamples[1] = slot->tracks[1].samples;
    evidence.qualifiedRuns[0] = runs[0];
    evidence.qualifiedRuns[1] = runs[1];
    evidence.observedSpanUs = slot->lastRxUs - slot->firstRxUs;
    return true;
  }

 private:
  static constexpr uint64_t kOffsetToleranceUs = 20000;
  static constexpr uint64_t kMinSeparationUs = 250000;
  static constexpr uint64_t kMaxGapUs = 30000000;
  static constexpr uint64_t kMaxWindowUs = 60000000;

  struct Track {
    bool used;
    int64_t offset;
    uint64_t lastTsfUs;
    uint64_t lastRxUs;
    uint16_t lastSequence;
    uint16_t samples;
    uint8_t qualifiedRuns;
  };

  struct Slot {
    bool used;
    uint8_t bssid[6];
    uint8_t channel;
    uint64_t firstRxUs;
    uint64_t lastRxUs;
    Track tracks[2];
    int8_t activeTrack;
    uint8_t runSamples;
    bool emitted;
  };

  Slot slots_[kCapacity];

  static uint64_t distance(int64_t a, int64_t b) {
    // Unsigned subtraction avoids overflow even for opposite-sign offsets.
    return a >= b ? static_cast<uint64_t>(a) - static_cast<uint64_t>(b)
                  : static_cast<uint64_t>(b) - static_cast<uint64_t>(a);
  }

  static void startTrack(Track& track, const Sample& sample, int64_t offset) {
    memset(&track, 0, sizeof(track));
    track.used = true;
    track.offset = offset;
    track.lastTsfUs = sample.tsfUs;
    track.lastRxUs = sample.rxUs;
    track.lastSequence = sample.sequence;
    track.samples = 1;
  }

  static void startSlot(Slot& slot, const Sample& sample) {
    memset(&slot, 0, sizeof(slot));
    slot.used = true;
    memcpy(slot.bssid, sample.bssid, sizeof(slot.bssid));
    slot.channel = sample.channel;
    slot.firstRxUs = sample.rxUs;
    slot.lastRxUs = sample.rxUs;
    slot.activeTrack = 0;
    slot.runSamples = 1;
    startTrack(slot.tracks[0], sample,
               static_cast<int64_t>(sample.tsfUs) -
                   static_cast<int64_t>(sample.rxUs));
  }

  Slot* findSlot(const Sample& sample) {
    for (unsigned i = 0; i < kCapacity; ++i) {
      Slot& slot = slots_[i];
      if (slot.used && slot.channel == sample.channel &&
          memcmp(slot.bssid, sample.bssid, sizeof(slot.bssid)) == 0) {
        return &slot;
      }
    }
    return nullptr;
  }

  Slot* replacementSlot() {
    Slot* oldest = &slots_[0];
    for (unsigned i = 0; i < kCapacity; ++i) {
      Slot& slot = slots_[i];
      if (!slot.used) return &slot;
      if (slot.lastRxUs < oldest->lastRxUs) oldest = &slot;
    }
    return oldest;
  }
};

}  // namespace BeaconClock
