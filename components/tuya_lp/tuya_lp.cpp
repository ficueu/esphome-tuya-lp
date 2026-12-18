#include "tuya_lp.h"

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#ifdef USE_MQTT
#include "esphome/components/mqtt/mqtt_client.h"
#endif
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome {
namespace tuya_lp {

static const char *const TAG = "tuya_lp";

static constexpr uint8_t CMD_PRODUCT_QUERY = 0x01;
static constexpr uint8_t CMD_NET_STATUS = 0x02;
static constexpr uint8_t CMD_RESET_WIFI = 0x03;
static constexpr uint8_t CMD_RESET_WIFI_MODE = 0x04;
static constexpr uint8_t CMD_DP_REPORT = 0x05;  // real-time report (spec; not seen on this unit yet)
static constexpr uint8_t CMD_DP_RECORD = 0x08;  // record report with 7-byte time header (seen)

static constexpr uint16_t MAX_PAYLOAD = 256;
static constexpr uint8_t PRODUCT_QUERY_RETRIES = 5;
static constexpr uint32_t PRODUCT_QUERY_INTERVAL_MS = 1000;
static constexpr size_t LOG_BYTES = 48;

void TuyaLP::loop() {
  this->read_rx_();

  const uint32_t now = millis();
  if (!this->product_received_ && this->product_query_tries_ < PRODUCT_QUERY_RETRIES &&
      (this->product_query_tries_ == 0 || now - this->last_product_query_ >= PRODUCT_QUERY_INTERVAL_MS)) {
    this->send_frame_(CMD_PRODUCT_QUERY, nullptr, 0);
    this->product_query_tries_++;
    this->last_product_query_ = now;
    return;
  }

  // Stock fw reports net status only after the product info exchange; mimic that,
  // but don't deadlock if the MCU never answers the query.
  if (!this->product_received_ && this->product_query_tries_ < PRODUCT_QUERY_RETRIES)
    return;

  const NetStatus s = this->maintenance_ ? NetStatus::PAIRING_AP : this->current_net_status_();
  if (static_cast<int16_t>(s) != this->reported_status_) {
    const uint8_t b = static_cast<uint8_t>(s);
    ESP_LOGD(TAG, "Reporting network status 0x%02X", b);
    this->send_frame_(CMD_NET_STATUS, &b, 1);
    this->reported_status_ = b;
  }
}

NetStatus TuyaLP::current_net_status_() {
#ifdef USE_WIFI
  if (!wifi::global_wifi_component->is_connected())
    return NetStatus::WIFI_NOT_CONNECTED;
#endif
  // "Cloud" == the thing that actually delivers the state to HA is up.
  // Only after this does the MCU start sending buffered events.
#if defined(USE_MQTT)
  return mqtt::global_mqtt_client->is_connected() ? NetStatus::CLOUD_CONNECTED : NetStatus::WIFI_CONNECTED;
#elif defined(USE_API)
  return api::global_api_server->is_connected() ? NetStatus::CLOUD_CONNECTED : NetStatus::WIFI_CONNECTED;
#else
  return NetStatus::CLOUD_CONNECTED;
#endif
}

void TuyaLP::read_rx_() {
  uint8_t b;
  while (this->available() && this->read_byte(&b)) {
    this->rx_.push_back(b);
    const size_t n = this->rx_.size();

    if (n == 1) {
      if (b != 0x55)
        this->rx_.clear();
      continue;
    }
    if (n == 2) {
      if (b != 0xAA) {
        this->rx_.clear();
        if (b == 0x55)
          this->rx_.push_back(b);
      }
      continue;
    }
    if (n < 6)
      continue;

    const uint16_t len = (static_cast<uint16_t>(this->rx_[4]) << 8) | this->rx_[5];
    if (len > MAX_PAYLOAD) {
      ESP_LOGW(TAG, "Bogus frame length %u, resyncing", len);
      this->rx_.clear();
      continue;
    }
    if (n < 7u + len)
      continue;

    uint8_t sum = 0;
    for (size_t i = 0; i < 6u + len; i++)
      sum += this->rx_[i];
    const uint8_t chk = this->rx_[6 + len];

    char hex[format_hex_pretty_size(LOG_BYTES)];
    if (sum != chk) {
      ESP_LOGW(TAG, "Bad checksum (got %02X, want %02X): %s", chk, sum, format_hex_pretty_to(hex, this->rx_));
    } else {
      ESP_LOGV(TAG, "RX %s", format_hex_pretty_to(hex, this->rx_));
      this->handle_frame_(this->rx_[3], this->rx_.data() + 6, len);
    }
    this->rx_.clear();
  }
}

void TuyaLP::handle_frame_(uint8_t cmd, const uint8_t *data, uint16_t len) {
  switch (cmd) {
    case CMD_PRODUCT_QUERY:
      this->product_received_ = true;
      ESP_LOGI(TAG, "MCU product info: %.*s", static_cast<int>(len), reinterpret_cast<const char *>(data));
      break;

    case CMD_NET_STATUS:
      ESP_LOGV(TAG, "MCU acked network status");
      break;

    case CMD_RESET_WIFI:
    case CMD_RESET_WIFI_MODE:
      // Module replies with an empty frame of the same command.
      ESP_LOGW(TAG, "MCU requested Wi-Fi reset (0x%02X) -> maintenance mode, reporting pairing", cmd);
      this->send_frame_(cmd, nullptr, 0);
      this->maintenance_ = true;
      break;

    case CMD_DP_REPORT:
    case CMD_DP_RECORD:
      this->handle_dp_report_(cmd, data, len);
      break;

    default: {
      char hex[format_hex_pretty_size(LOG_BYTES)];
      ESP_LOGW(TAG, "Unhandled cmd 0x%02X, payload %s", cmd, format_hex_pretty_to(hex, data, len));
      break;
    }
  }
}

void TuyaLP::handle_dp_report_(uint8_t cmd, const uint8_t *data, uint16_t len) {
  size_t off = 0;
  if (cmd == CMD_DP_RECORD) {
    // [valid flag][YY MM DD hh mm ss]. This MCU sends flag=00 and a junk/counter
    // "time" (01 01 01.., 02 02 02..), because the module never gave it a clock.
    if (len < 7) {
      ESP_LOGW(TAG, "Record frame too short (%u)", len);
      return;
    }
    ESP_LOGV(TAG, "Record header: flag=%02X time=%02X-%02X-%02X %02X:%02X:%02X", data[0], data[1], data[2], data[3],
             data[4], data[5], data[6]);
    off = 7;
  }

  bool ok = true;
  while (off < len) {
    if (off + 4 > len) {
      ok = false;
      break;
    }
    Datapoint dp;
    dp.id = data[off];
    dp.type = static_cast<DpType>(data[off + 1]);
    const uint16_t dlen = (static_cast<uint16_t>(data[off + 2]) << 8) | data[off + 3];
    off += 4;
    if (off + dlen > len) {
      ok = false;
      break;
    }
    const uint8_t *p = data + off;
    off += dlen;

    switch (dp.type) {
      case DpType::BOOL:
      case DpType::ENUM:
        dp.value = dlen ? p[0] : 0;
        break;
      case DpType::VALUE:
      case DpType::BITMAP: {
        uint32_t v = 0;
        for (uint16_t i = 0; i < dlen && i < 4; i++)
          v = (v << 8) | p[i];
        dp.value = static_cast<int32_t>(v);
        break;
      }
      default:
        dp.raw.assign(p, p + dlen);
        break;
    }

    bool handled = false;
    for (auto &l : this->listeners_) {
      if (l.dp_id == dp.id) {
        l.cb(dp);
        handled = true;
      }
    }
    ESP_LOGD(TAG, "DP %u type %u value %d%s", dp.id, static_cast<uint8_t>(dp.type), static_cast<int>(dp.value),
             handled ? "" : " (no listener)");
  }

  if (!ok) {
    char hex[format_hex_pretty_size(LOG_BYTES)];
    ESP_LOGW(TAG, "Malformed DP payload: %s", format_hex_pretty_to(hex, data, len));
  }

  // The MCU cuts our power shortly after the last ack. Delay it so the MQTT/API
  // packet triggered by publish_state() above actually leaves the radio.
  const uint8_t result = ok ? 0x00 : 0x01;
  this->set_timeout("ack", this->ack_delay_, [this, cmd, result]() { this->send_frame_(cmd, &result, 1); });
}

void TuyaLP::send_frame_(uint8_t cmd, const uint8_t *data, uint16_t len) {
  std::vector<uint8_t> f{0x55, 0xAA, 0x00, cmd, static_cast<uint8_t>(len >> 8), static_cast<uint8_t>(len & 0xFF)};
  if (len)
    f.insert(f.end(), data, data + len);
  uint8_t sum = 0;
  for (uint8_t b : f)
    sum += b;
  f.push_back(sum);
  this->write_array(f);

  char hex[format_hex_pretty_size(LOG_BYTES)];
  ESP_LOGV(TAG, "TX %s", format_hex_pretty_to(hex, f));
}

void TuyaLP::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Tuya low-power MCU:\n"
                "  Ack delay: %u ms\n"
                "  DP listeners: %u",
                static_cast<unsigned>(this->ack_delay_), static_cast<unsigned>(this->listeners_.size()));
}

}  // namespace tuya_lp
}  // namespace esphome
