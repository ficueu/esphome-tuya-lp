#pragma once

// Tuya "low power" MCU serial protocol (battery Wi-Fi sensors: door/PIR/TH).
// The MCU gates the ESP's power. Flow observed on the wire:
//   ESP -> 01 product query          MCU -> 01 {"p":"...","v":"..."}
//   ESP -> 02 [net status 02/03/04]  MCU -> 02 (empty ack)
//   once status 04 (cloud) is reported, MCU dumps buffered events:
//   MCU -> 08 [7B time hdr][DPs...]  ESP -> 08 [00=ok]
//   ...then MCU cuts power.

#include <functional>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/components/uart/uart.h"

#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

namespace esphome {
namespace tuya_lp {

enum class DpType : uint8_t {
  RAW = 0x00,
  BOOL = 0x01,
  VALUE = 0x02,
  STRING = 0x03,
  ENUM = 0x04,
  BITMAP = 0x05,
};

struct Datapoint {
  uint8_t id;
  DpType type;
  int32_t value{0};          // bool / enum / value / bitmap
  std::vector<uint8_t> raw;  // raw / string payload
};

enum class NetStatus : uint8_t {
  PAIRING_EZ = 0x00,
  PAIRING_AP = 0x01,
  WIFI_NOT_CONNECTED = 0x02,
  WIFI_CONNECTED = 0x03,
  CLOUD_CONNECTED = 0x04,
};

class TuyaLP : public Component, public uart::UARTDevice {
 public:
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void set_ack_delay(uint32_t ms) { this->ack_delay_ = ms; }

  using DpCallback = std::function<void(const Datapoint &)>;
  void register_listener(uint8_t dp_id, DpCallback &&cb) { this->listeners_.push_back({dp_id, std::move(cb)}); }

#ifdef USE_BINARY_SENSOR
  void add_binary_sensor(uint8_t dp_id, binary_sensor::BinarySensor *s) {
    // Every wake is a fresh boot, so the first event IS the initial state. With the
    // default (false) the state callbacks - which the MQTT entity listens on - skip it.
    s->set_trigger_on_initial_state(true);
    this->register_listener(dp_id, [s](const Datapoint &dp) { s->publish_state(dp.value != 0); });
  }
#endif
#ifdef USE_SENSOR
  void add_sensor(uint8_t dp_id, sensor::Sensor *s) {
    this->register_listener(dp_id, [s](const Datapoint &dp) { s->publish_state(static_cast<float>(dp.value)); });
  }
#endif

  // True after the MCU asked for a Wi-Fi reset (long press). We then report
  // "pairing" and never "cloud", so the MCU keeps us powered -> OTA window.
  bool is_maintenance() const { return this->maintenance_; }

 protected:
  struct Listener {
    uint8_t dp_id;
    DpCallback cb;
  };

  void read_rx_();
  void handle_frame_(uint8_t cmd, const uint8_t *data, uint16_t len);
  void handle_dp_report_(uint8_t cmd, const uint8_t *data, uint16_t len);
  void send_frame_(uint8_t cmd, const uint8_t *data, uint16_t len);
  NetStatus current_net_status_();

  std::vector<uint8_t> rx_;
  std::vector<Listener> listeners_;

  uint32_t ack_delay_{250};
  uint32_t last_product_query_{0};
  uint8_t product_query_tries_{0};
  bool product_received_{false};
  int16_t reported_status_{-1};
  bool maintenance_{false};
};

}  // namespace tuya_lp
}  // namespace esphome
