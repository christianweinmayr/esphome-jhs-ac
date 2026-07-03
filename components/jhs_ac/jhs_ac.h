#pragma once

#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/remote_base/remote_base.h"

namespace esphome {
namespace jhs_ac {

// Pulse timings (microseconds) of the JHS panel->power-board protocol on
// wire 1. Line idles high; receiver is configured inverted, so "mark" here is
// the active-low pulse.
static const uint32_t LEADER_MARK_US = 4500;
static const uint32_t LEADER_SPACE_US = 2290;
static const uint32_t BIT_MARK_US = 237;
static const uint32_t ZERO_SPACE_US = 263;
static const uint32_t ONE_SPACE_US = 763;
static const uint32_t TRAILER_SPACE_US = 158;
static const uint32_t TRAILER_MARK_US = 842;

// Frame: [0x30 addr] [key] [checksum = 0x8A + key], MSB first, 24 bits.
static const uint8_t FRAME_ADDR = 0x30;
static const uint8_t CHECKSUM_BASE = 0x8A;

// Key codes sent by the panel (and by the IR remote path).
enum JhsKey : uint8_t {
  KEY_HEARTBEAT = 0x00,
  KEY_MODE = 0x01,
  KEY_TEMP_DOWN = 0x02,
  KEY_POWER = 0x03,
  KEY_TIMER = 0x04,
  KEY_FAN = 0x05,
  KEY_SLEEP = 0x07,
  KEY_TEMP_UP = 0x08,
};

// Mirrors the power board's state machine by observing key events on wire 1.
// The panel sends key presses only; the power board owns the real state. As
// long as we see every key (manual presses and our injected ones) and start
// in sync, our mirror matches the device.
//
// Control works by injecting key frames onto wire 1 through an open-drain
// transistor stage (remote_transmitter). Injected frames are sniffed back by
// our own receiver, so the mirror updates through the same path as manual
// presses — self-verifying that each frame actually hit the wire.
class JhsAcClimate : public climate::Climate, public Component, public remote_base::RemoteReceiverListener {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  bool on_receive(remote_base::RemoteReceiveData data) override;

  void set_transmitter(remote_base::RemoteTransmitterBase *transmitter) { this->transmitter_ = transmitter; }

  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;

  // One-shot resync when the mirror drifted or after a fresh install: called
  // from a HA service with the state read off the physical panel.
  void sync_state(bool power, int mode_idx, bool fan_high, int setpoint_c);

 protected:
  void apply_key_(uint8_t key);
  void publish_mirror_();
  void save_state_();
  void transmit_key_(uint8_t key);

  bool power_{false};
  uint8_t mode_idx_{0};  // cycle order on the unit: 0=cool 1=dehumidify 2=fan
  bool fan_high_{false};
  uint8_t setpoint_c_{24};  // 16..31

  remote_base::RemoteTransmitterBase *transmitter_{nullptr};
  // Keys queued by control(); loop() sends one every KEY_SPACING_MS so the
  // power board (and our sniff-back) can keep up.
  std::vector<uint8_t> key_queue_;
  uint32_t last_tx_ms_{0};
  static const uint32_t KEY_SPACING_MS = 300;

  ESPPreferenceObject pref_;
};

}  // namespace jhs_ac
}  // namespace esphome
