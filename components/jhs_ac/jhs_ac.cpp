#include "jhs_ac.h"
#include "esphome/core/log.h"

namespace esphome {
namespace jhs_ac {

static const char *const TAG = "jhs_ac";

struct MirrorState {
  bool power;
  uint8_t mode_idx;
  bool fan_high;
  uint8_t setpoint_c;
} __attribute__((packed));

void JhsAcClimate::setup() {
  this->pref_ = global_preferences->make_preference<MirrorState>(this->get_object_id_hash());
  MirrorState recovered{};
  if (this->pref_.load(&recovered)) {
    this->power_ = recovered.power;
    this->mode_idx_ = recovered.mode_idx % 3;
    this->fan_high_ = recovered.fan_high;
    this->setpoint_c_ = clamp<uint8_t>(recovered.setpoint_c, 16, 31);
    ESP_LOGI(TAG, "Restored mirror: power=%d mode=%u fan_high=%d setpoint=%u", this->power_, this->mode_idx_,
             this->fan_high_, this->setpoint_c_);
  }
  this->publish_mirror_();
}

void JhsAcClimate::dump_config() {
  ESP_LOGCONFIG(TAG, "JHS AC state mirror (passive, listening on wire 1)");
  ESP_LOGCONFIG(TAG, "  power=%d mode_idx=%u fan_high=%d setpoint=%u°C", this->power_, this->mode_idx_,
                this->fan_high_, this->setpoint_c_);
}

bool JhsAcClimate::on_receive(remote_base::RemoteReceiveData data) {
  if (!data.expect_item(LEADER_MARK_US, LEADER_SPACE_US))
    return false;
  uint32_t bits = 0;
  for (int i = 0; i < 24; i++) {
    if (data.expect_item(BIT_MARK_US, ONE_SPACE_US)) {
      bits = (bits << 1) | 1;
    } else if (data.expect_item(BIT_MARK_US, ZERO_SPACE_US)) {
      bits = bits << 1;
    } else {
      return false;
    }
  }
  uint8_t addr = (bits >> 16) & 0xFF;
  uint8_t key = (bits >> 8) & 0xFF;
  uint8_t checksum = bits & 0xFF;
  if (addr != FRAME_ADDR) {
    ESP_LOGW(TAG, "Frame with unexpected address 0x%02X (key=0x%02X)", addr, key);
    return false;
  }
  if (checksum != uint8_t(CHECKSUM_BASE + key)) {
    ESP_LOGW(TAG, "Checksum mismatch: key=0x%02X sum=0x%02X (expected 0x%02X)", key, checksum,
             uint8_t(CHECKSUM_BASE + key));
    return false;
  }
  if (key != KEY_HEARTBEAT) {
    ESP_LOGD(TAG, "Key event: 0x%02X", key);
    this->apply_key_(key);
  }
  return true;
}

void JhsAcClimate::apply_key_(uint8_t key) {
  switch (key) {
    case KEY_POWER:
      this->power_ = !this->power_;
      break;
    case KEY_MODE:
      // Assumption: mode/fan/temp keys are ignored by the power board while
      // off (panel is dark in standby). Verify against real behavior.
      if (this->power_)
        this->mode_idx_ = (this->mode_idx_ + 1) % 3;
      break;
    case KEY_FAN:
      if (this->power_)
        this->fan_high_ = !this->fan_high_;
      break;
    case KEY_TEMP_UP:
      if (this->power_ && this->setpoint_c_ < 31)
        this->setpoint_c_++;
      break;
    case KEY_TEMP_DOWN:
      if (this->power_ && this->setpoint_c_ > 16)
        this->setpoint_c_--;
      break;
    case KEY_TIMER:
    case KEY_SLEEP:
      // Not part of the mirrored climate state (yet).
      break;
    default:
      ESP_LOGW(TAG, "Unknown key code 0x%02X", key);
      return;
  }
  this->save_state_();
  this->publish_mirror_();
}

void JhsAcClimate::save_state_() {
  MirrorState s{this->power_, this->mode_idx_, this->fan_high_, this->setpoint_c_};
  this->pref_.save(&s);
}

void JhsAcClimate::publish_mirror_() {
  if (!this->power_) {
    this->mode = climate::CLIMATE_MODE_OFF;
    this->action = climate::CLIMATE_ACTION_OFF;
  } else {
    switch (this->mode_idx_) {
      case 0:
        this->mode = climate::CLIMATE_MODE_COOL;
        this->action = climate::CLIMATE_ACTION_COOLING;
        break;
      case 1:
        this->mode = climate::CLIMATE_MODE_DRY;
        this->action = climate::CLIMATE_ACTION_DRYING;
        break;
      default:
        this->mode = climate::CLIMATE_MODE_FAN_ONLY;
        this->action = climate::CLIMATE_ACTION_FAN;
        break;
    }
  }
  this->target_temperature = this->setpoint_c_;
  this->fan_mode = this->fan_high_ ? climate::CLIMATE_FAN_HIGH : climate::CLIMATE_FAN_LOW;
  this->publish_state();
}

climate::ClimateTraits JhsAcClimate::traits() {
  auto traits = climate::ClimateTraits();
  traits.set_supported_modes({
      climate::CLIMATE_MODE_OFF,
      climate::CLIMATE_MODE_COOL,
      climate::CLIMATE_MODE_DRY,
      climate::CLIMATE_MODE_FAN_ONLY,
  });
  traits.set_supported_fan_modes({climate::CLIMATE_FAN_LOW, climate::CLIMATE_FAN_HIGH});
  traits.set_visual_min_temperature(16);
  traits.set_visual_max_temperature(31);
  traits.set_visual_target_temperature_step(1);
  traits.set_supports_current_temperature(false);
  traits.set_supports_action(true);
  return traits;
}

void JhsAcClimate::sync_state(bool power, int mode_idx, bool fan_high, int setpoint_c) {
  this->power_ = power;
  this->mode_idx_ = static_cast<uint8_t>(mode_idx) % 3;
  this->fan_high_ = fan_high;
  this->setpoint_c_ = clamp<uint8_t>(setpoint_c, 16, 31);
  ESP_LOGI(TAG, "Mirror synced: power=%d mode=%u fan_high=%d setpoint=%u", this->power_, this->mode_idx_,
           this->fan_high_, this->setpoint_c_);
  this->save_state_();
  this->publish_mirror_();
}

void JhsAcClimate::control(const climate::ClimateCall &call) {
  if (this->transmitter_ == nullptr) {
    ESP_LOGW(TAG, "Control requested, but injection hardware is not installed yet — ignoring");
    return;
  }

  // Desired state starts from the current mirror; the call overrides parts.
  bool want_power = this->power_;
  uint8_t want_mode = this->mode_idx_;
  bool want_fan_high = this->fan_high_;
  uint8_t want_setpoint = this->setpoint_c_;

  if (call.get_mode().has_value()) {
    switch (*call.get_mode()) {
      case climate::CLIMATE_MODE_OFF:
        want_power = false;
        break;
      case climate::CLIMATE_MODE_COOL:
        want_power = true;
        want_mode = 0;
        break;
      case climate::CLIMATE_MODE_DRY:
        want_power = true;
        want_mode = 1;
        break;
      case climate::CLIMATE_MODE_FAN_ONLY:
        want_power = true;
        want_mode = 2;
        break;
      default:
        ESP_LOGW(TAG, "Unsupported mode requested");
        break;
    }
  }
  if (call.get_target_temperature().has_value())
    want_setpoint = clamp<uint8_t>(lroundf(*call.get_target_temperature()), 16, 31);
  if (call.get_fan_mode().has_value())
    want_fan_high = (*call.get_fan_mode() == climate::CLIMATE_FAN_HIGH);

  // Translate the delta into panel key presses. State updates arrive via the
  // sniff-back path, not here.
  if (want_power != this->power_)
    this->key_queue_.push_back(KEY_POWER);
  if (want_power) {
    // Mode/fan/temp keys are only accepted while on. Compute against the
    // post-power-toggle state (power restores previous mode/fan/setpoint).
    int mode_presses = (want_mode - this->mode_idx_ + 3) % 3;
    for (int i = 0; i < mode_presses; i++)
      this->key_queue_.push_back(KEY_MODE);
    if (want_fan_high != this->fan_high_)
      this->key_queue_.push_back(KEY_FAN);
    int temp_delta = int(want_setpoint) - int(this->setpoint_c_);
    for (int i = 0; i < abs(temp_delta); i++)
      this->key_queue_.push_back(temp_delta > 0 ? KEY_TEMP_UP : KEY_TEMP_DOWN);
  }
  ESP_LOGI(TAG, "Control: queued %u key(s)", this->key_queue_.size());
}

void JhsAcClimate::loop() {
  if (this->key_queue_.empty())
    return;
  uint32_t now = millis();
  if (now - this->last_tx_ms_ < KEY_SPACING_MS)
    return;
  this->last_tx_ms_ = now;
  uint8_t key = this->key_queue_.front();
  this->key_queue_.erase(this->key_queue_.begin());
  this->transmit_key_(key);
}

void JhsAcClimate::transmit_key_(uint8_t key) {
  // Replicates the panel's frame verbatim: leader, 24 bits MSB-first
  // (pulse-distance coded), then the short+long trailer marks.
  uint32_t bits = (uint32_t(FRAME_ADDR) << 16) | (uint32_t(key) << 8) | uint8_t(CHECKSUM_BASE + key);
  auto call = this->transmitter_->transmit();
  auto *dst = call.get_data();
  dst->set_carrier_frequency(0);
  dst->reserve(2 + 24 * 2 + 3);
  dst->item(LEADER_MARK_US, LEADER_SPACE_US);
  for (int i = 23; i >= 0; i--) {
    if ((bits >> i) & 1) {
      dst->item(BIT_MARK_US, ONE_SPACE_US);
    } else {
      dst->item(BIT_MARK_US, ZERO_SPACE_US);
    }
  }
  dst->item(BIT_MARK_US, TRAILER_SPACE_US);
  dst->mark(TRAILER_MARK_US);
  call.perform();
  ESP_LOGD(TAG, "Injected key 0x%02X", key);
}

}  // namespace jhs_ac
}  // namespace esphome
