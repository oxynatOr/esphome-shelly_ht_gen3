#include "shelly_ht_display.h"
#include "esphome/core/log.h"
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif
#ifdef USE_MQTT
#include "esphome/components/mqtt/mqtt_client.h"
#endif
#include "esphome/components/uc8119/uc8119.h"
#include <cmath>
#include <sys/time.h>
#ifdef USE_ESP32
#include <esp_idf_version.h>
#include <esp_sleep.h>
#endif

// RTC memory for sensor cache across deep sleep cycles
// Note: The ESP32 system clock (gettimeofday) persists across deep sleep
// automatically — no manual time tracking needed.
#ifdef USE_ESP32
static RTC_DATA_ATTR uint32_t rtc_state_magic;
static RTC_DATA_ATTR uint32_t rtc_wake_count;
static RTC_DATA_ATTR int16_t  rtc_saved_temp;   // temp * 10 (e.g. 235 = 23.5C)
static RTC_DATA_ATTR int16_t  rtc_saved_humi;   // humidity (e.g. 67)
#else
static uint32_t rtc_state_magic;
static uint32_t rtc_wake_count;
static int16_t  rtc_saved_temp;
static int16_t  rtc_saved_humi;
#endif
static const uint32_t RTC_STATE_MAGIC = 0x53544154;  // "STAT"

// Last good battery percent + 1 (0 = no reading yet). The percent sensor state is lost
// on every deep-sleep wake, so a single failed ADC read would otherwise hide the icon.
#ifdef USE_ESP32
static RTC_DATA_ATTR uint8_t rtc_batt_pct_plus1;
#else
static uint8_t rtc_batt_pct_plus1;
#endif

// Consecutive wakes without a usable sensor reading (0 = last wake was fine)
#ifdef USE_ESP32
static RTC_DATA_ATTR uint8_t rtc_sensor_misses;
#else
static uint8_t rtc_sensor_misses;
#endif

namespace esphome {
namespace shelly_htg3 {

static const char *const TAG = "shelly_ht_gen3";

// ── Battery read cycle ─────────────────────────────────────────

void ShellyHTDisplay::read_battery_() {
  // Check presence via external binary_sensor (no state yet = unknown, publish nothing)
  if (!this->batt_presence_ || !this->batt_presence_->has_state()) return;
  bool present = this->batt_presence_->state;
  if (this->ext_power_sensor_) this->ext_power_sensor_->publish_state(!present);

  if (!present) {
    this->batt_pct_ = NAN;  // battery removed: drop the old reading so the icon goes away
    return;
  }
  if (!this->batt_adc_ || !this->batt_power_en_) return;

  // 1) Power enable ON via external output
  this->batt_power_en_->turn_on();
  delay(10);  // settle time

  // 2) Sample voltage via VoltageSampler
  float v_adc = this->batt_adc_->sample();
  if (std::isnan(v_adc)) {  // one retry before giving up on this wake
    delay(10);
    v_adc = this->batt_adc_->sample();
  }

  // 3) Power enable OFF
  this->batt_power_en_->turn_off();

  if (std::isnan(v_adc)) {
    ESP_LOGW(TAG, "Battery: ADC read failed");
    return;
  }

  // 4) Apply divider and calculate percentage
  float v_bat = v_adc * this->batt_divider_;
  float pct = (v_bat - this->batt_v_empty_) / (this->batt_v_full_ - this->batt_v_empty_) * 100.0f;
  if (pct > 100.0f) pct = 100.0f;
  if (pct < 0.0f) pct = 0.0f;

  ESP_LOGD(TAG, "Battery: %.2fV %.0f%% (adc=%.3fV)", v_bat, pct, v_adc);

  if (this->batt_voltage_sensor_) this->batt_voltage_sensor_->publish_state(v_bat);
  if (this->batt_percent_sensor_) this->batt_percent_sensor_->publish_state(pct);
  this->batt_pct_ = pct;
  rtc_batt_pct_plus1 = (uint8_t) (pct + 0.5f) + 1;
}

// ── Battery state queries ──────────────────────────────────────

bool ShellyHTDisplay::is_battery_present() const {
  if (this->batt_presence_ && this->batt_presence_->has_state())
    return this->batt_presence_->state;
  return false;
}

bool ShellyHTDisplay::is_usb_powered() const { return !this->is_battery_present(); }

static int segments_from_percent_(float p) {
  if (std::isnan(p)) return 0;
  if (p >= 75) return 4;
  if (p >= 50) return 3;
  if (p >= 25) return 2;
  if (p > 0)   return 1;
  return 0;
}

int ShellyHTDisplay::get_battery_segments() const {
  return segments_from_percent_(this->batt_pct_);  // 0 while there is no reading (NaN)
}

// ── RTC time tracking ──────────────────────────────────────────

void ShellyHTDisplay::save_state_to_rtc_() {
  rtc_saved_temp = this->disp_temp_;
  rtc_saved_humi = this->disp_humi_;
  rtc_state_magic = RTC_STATE_MAGIC;
  ESP_LOGD(TAG, "RTC save: %.1fC %d%%", rtc_saved_temp / 10.0f, rtc_saved_humi);
}

bool ShellyHTDisplay::has_cached_state_() {
  if (rtc_state_magic != RTC_STATE_MAGIC) return false;
  ESP_LOGD(TAG, "RTC load: %.1fC %d%% cycle %lu",
           rtc_saved_temp / 10.0f, rtc_saved_humi, (unsigned long) rtc_wake_count);
  return true;
}

bool ShellyHTDisplay::get_system_time_(int &hour, int &min) {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  // Before ~2024 = clock never synced (still at epoch)
  if (tv.tv_sec < 1704067200) return false;
  struct tm tm;
  localtime_r(&tv.tv_sec, &tm);
  hour = tm.tm_hour;
  min = tm.tm_min;
  return true;
}

// ── 7-segment helpers ──────────────────────────────────────────

void ShellyHTDisplay::write_digit_(const DigitMap &d, uint8_t c) {
  this->display_->set_segment(d.a, (c>>6)&1);
  this->display_->set_segment(d.b, (c>>5)&1);
  this->display_->set_segment(d.c, (c>>4)&1);
  this->display_->set_segment(d.d, (c>>3)&1);
  this->display_->set_segment(d.e, (c>>2)&1);
  this->display_->set_segment(d.f, (c>>1)&1);
  this->display_->set_segment(d.g, (c>>0)&1);
}

void ShellyHTDisplay::write_number_(const DigitMap &d, int8_t n) {
  this->write_digit_(d, (n >= 0 && n <= 9) ? S7_NUM[n] : S7_BLANK);
}

uint8_t ShellyHTDisplay::char_to_seg7_(char c) {
  
  if (this->font_ == FONT_SIEKOO)
    return siekoo_encode(c);

  if (this->font_ == FONT_SEG7)
    return seg7_encode(c);

  if (c >= '0' && c <= '9') return S7_NUM[c - '0'];
  switch (c) {
    case 'A': case 'a': return 0x77; case 'B': case 'b': return 0x1F;
    case 'C': return 0x4E; case 'c': return 0x0D;
    case 'D': case 'd': return 0x3D; case 'E': case 'e': return 0x4F;
    case 'F': case 'f': return 0x47; case 'G': case 'g': return 0x5E;
    case 'H': return 0x37; case 'h': return 0x17;
    case 'I': case 'i': return 0x06; case 'J': case 'j': return 0x38;
    case 'L': case 'l': return 0x0E; case 'N': case 'n': return 0x15;
    case 'O': return S7_0; case 'o': return 0x1D;
    case 'P': case 'p': return 0x67; case 'Q': case 'q': return 0x73;
    case 'R': case 'r': return 0x05; case 'S': case 's': return S7_5;
    case 'T': case 't': return 0x0F; case 'U': return 0x3E;
    case 'u': return 0x1C; case 'Y': case 'y': return 0x3B;
    case '-': return S7_MINUS; case '_': return 0x08;
    default: return S7_BLANK;
  }
}

// ── Icon state helper ──────────────────────────────────────────

bool ShellyHTDisplay::get_icon_state_(binary_sensor::BinarySensor *ext, bool default_val) {
  if (ext != nullptr && ext->has_state())
    return ext->state;
  return default_val;
}

// ── High-level display API ─────────────────────────────────────

void ShellyHTDisplay::show_temperature(float t, bool f) {
  if (!std::isfinite(t)) {
    // No valid reading: "---"
    this->write_digit_(DIG_D1, S7_MINUS);
    this->write_digit_(DIG_D2, S7_MINUS);
    this->write_digit_(DIG_D3, S7_MINUS);
    this->show_dp(false);
  } else {
    float v = f ? t * 9.0f / 5.0f + 32.0f : t;
    bool neg = v < 0; float a = std::abs(v);
    // The sign occupies the first digit, so only two digits are left for negative values
    float max_abs = neg ? 99.0f : 999.0f;
    if (a > max_abs) a = max_abs;
    int val = (int)roundf(a * 10.0f);
    if (val == 0) neg = false;  // -0.04 rounds to 0.0: no minus sign
    // Too wide for one decimal place (-10 and below, 100 and above): whole degrees, no point
    bool whole = val > (neg ? 99 : 999);
    if (whole) val = (int)roundf(a);
    int d1 = val / 100, d2 = (val / 10) % 10, d3 = val % 10;

    if (neg) this->write_digit_(DIG_D1, S7_MINUS);
    else if (d1 > 0) this->write_number_(DIG_D1, d1);
    else this->write_digit_(DIG_D1, S7_BLANK);
    this->write_number_(DIG_D2, d2);
    this->write_number_(DIG_D3, d3);
    this->show_dp(!whole);
  }
  this->show_degree(true);
  char unit_c = (this->font_ == FONT_SIEKOO) ? '(' : 'C';
  this->show_unit(f ? 'F' : unit_c);
}

void ShellyHTDisplay::show_humidity(int h) {
  if (h < 0) {
    // No valid reading: "--"
    this->write_digit_(DIG_H1, S7_MINUS);
    this->write_digit_(DIG_H2, S7_MINUS);
  } else {
    if (h > 99) h = 99;
    this->write_digit_(DIG_H1, h / 10 > 0 ? S7_NUM[h / 10] : S7_BLANK);
    this->write_number_(DIG_H2, h % 10);
  }
  this->show_percent(true);
}

void ShellyHTDisplay::show_time(int h, int m) {
  bool is_pm = false;
  int display_h = h;

  if (this->time_format_ == TIME_12H) {
    is_pm = (h >= 12);
    display_h = h % 12;
    if (display_h == 0) display_h = 12;

    // AM/PM indicator
    switch (this->am_pm_indicator_) {
      case AMPM_ARROW:
        this->show_arrow(is_pm);
        break;
      case AMPM_LEADING_ZERO:
        // Leading zero for AM, blank for PM (handled below)
        break;
      case AMPM_NONE:
      default:
        break;
    }

    // First digit
    if (display_h >= 10) {
      this->write_number_(DIG_T1, display_h / 10);
    } else if (this->am_pm_indicator_ == AMPM_LEADING_ZERO && !is_pm) {
      this->write_number_(DIG_T1, 0);  // AM: show leading zero
    } else {
      this->write_digit_(DIG_T1, S7_BLANK);  // PM or none: blank
    }
  } else {
    // 24h format
    this->write_number_(DIG_T1, display_h / 10);
  }

  this->write_number_(DIG_T2, display_h % 10);
  this->write_number_(DIG_T3, m / 10);
  this->write_number_(DIG_T4, m % 10);
  this->show_colon(true);
}


void ShellyHTDisplay::show_text_big(const char *t) {
  const DigitMap *d[] = {&DIG_D1, &DIG_D2, &DIG_D3};
  bool end = (t == nullptr);  // never read past the NUL terminator
  for (int i = 0; i < 3; i++) {
    if (!end && t[i] == '\0') end = true;
    this->write_digit_(*d[i], this->char_to_seg7_(end ? ' ' : t[i]));
  }
}

void ShellyHTDisplay::show_text_clock(const char *t) {
  const DigitMap *d[] = {&DIG_T1, &DIG_T2, &DIG_T3, &DIG_T4};
  bool end = (t == nullptr);
  for (int i = 0; i < 4; i++) {
    if (!end && t[i] == '\0') end = true;
    this->write_digit_(*d[i], this->char_to_seg7_(end ? ' ' : t[i]));
  }
}

// ── Icons ──────────────────────────────────────────────────────

void ShellyHTDisplay::show_battery(uint8_t l) {
  if (l > 5) l = 5;
  this->display_->set_segment(SEG_BATT[4], true);  // frame always on
  for (int i = 0; i < 4; i++) this->display_->set_segment(SEG_BATT[i], l >= (i + 1));
}

void ShellyHTDisplay::show_signal(uint8_t b) {
  if (b > 4) b = 4;
  for (int i = 0; i < 4; i++) this->display_->set_segment(SEG_SIG[i], b >= (i + 1));
}

void ShellyHTDisplay::show_bluetooth(bool on) { this->display_->set_segment(SEG_BT, on); }
void ShellyHTDisplay::show_globe(bool on)     { this->display_->set_segment(SEG_GLOBE, on); }
void ShellyHTDisplay::show_frost(bool on)     { this->display_->set_segment(SEG_FROST, on); }
void ShellyHTDisplay::show_heating(bool on)   { this->display_->set_segment(SEG_HEATING, on); }
void ShellyHTDisplay::show_ventilator(bool on){ this->display_->set_segment(SEG_VENT, on); }
void ShellyHTDisplay::show_calendar(bool on)  { this->display_->set_segment(SEG_CALENDAR, on); }
void ShellyHTDisplay::show_arrow(bool on)     { this->display_->set_segment(SEG_ARROW, on); }
void ShellyHTDisplay::show_dp(bool on)        { this->display_->set_segment(SEG_DP, on); }
void ShellyHTDisplay::show_degree(bool on)    { this->display_->set_segment(SEG_DEGREE, on); }
void ShellyHTDisplay::show_percent(bool on)   { this->display_->set_segment(SEG_PERCENT, on); }
void ShellyHTDisplay::show_unit(char u)       { this->write_digit_(DIG_UNIT, this->char_to_seg7_(u)); }

void ShellyHTDisplay::show_colon(bool on) {
  this->display_->set_segment(SEG_COL_TOP, on);
}

// ── OTA progress display ───────────────────────────────────────

void ShellyHTDisplay::show_ota_begin() {
  this->ota_active_ = true;
  this->ota_last_commit_ = 0;
  this->display_->clear();
  this->show_text_clock(this->font_ == FONT_SIEKOO ? " E5P" : " ESP");
  this->show_text_big("otA");
  this->write_digit_(DIG_H1, S7_BLANK);
  this->write_digit_(DIG_H2, SEG7_DOT);
  if (this->display_->commit()) this->ota_last_commit_ = millis();
  ESP_LOGI(TAG, "OTA begin");
}

void ShellyHTDisplay::show_ota_progress(float progress) {
  if (!this->ota_active_) return;
  uint8_t h1 = S7_BLANK, h2 = S7_BLANK;
  if (progress >= 100.0f)     { h2 = SEG7_ASTERISK; }
  else if (progress >= 80.0f) { h2 = SEG7_COLON; }
  else if (progress >= 60.0f) { h2 = SEG7_EQUAL; }
  else if (progress >= 40.0f) { h2 = SEG7_MINUS; }
  else if (progress >= 20.0f) { h2 = SEG7_DOT; }
  else                        { h2 = S7_BLANK; }
  this->write_digit_(DIG_H1, h1);
  this->write_digit_(DIG_H2, h2);
  // A refresh blocks the main loop for ~1 s and stalls the OTA transfer while it runs:
  // redraw at most every 5 s. The last glyph is shown by show_ota_end().
  uint32_t now = millis();
  if (this->ota_last_commit_ != 0 && now - this->ota_last_commit_ < 5000) return;
  if (this->display_->commit()) this->ota_last_commit_ = now;
}

void ShellyHTDisplay::show_ota_end() {
  this->display_->clear();
  this->show_text_big("Cya");  
  this->show_text_clock("donE");
  this->write_digit_(DIG_H1, S7_BLANK);
  this->write_digit_(DIG_H2, S7_BLANK);
  this->display_->commit();
  ESP_LOGI(TAG, "OTA complete");
}

void ShellyHTDisplay::show_ota_error() {
  this->display_->clear();
  this->show_text_clock("Err ");
  this->show_text_big("otA");
  this->display_->commit();
  ESP_LOGW(TAG, "OTA error");
  this->ota_active_ = false;
  this->force_refresh();
}

// ── Internal state machine ─────────────────────────────────────

#ifdef USE_WIFI
// Signal bars from RSSI (dBm). prev = bars currently shown (-1 = none): the RSSI must pass a
// threshold by RSSI_HYSTERESIS before the bars change, otherwise a value that hovers around
// a threshold would redraw the e-paper every second.
static const int RSSI_HYSTERESIS = 4;
static int rssi_to_bars_(int rssi, int prev) {
  static const int THRESHOLDS[] = {-85, -75, -65, -50};
  int bars = 0;
  for (int i = 0; i < 4; i++) {
    int limit = THRESHOLDS[i];
    if (prev >= 0) limit += (i < prev) ? -RSSI_HYSTERESIS : RSSI_HYSTERESIS;
    if (rssi > limit) bars = i + 1;
  }
  return bars;
}
#endif

bool ShellyHTDisplay::wifi_connected_() const {
#ifdef USE_WIFI
  return wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected();
#else
  return false;
#endif
}

// Is somebody there to receive the values? True if neither API nor MQTT is configured.
bool ShellyHTDisplay::client_connected_() const {
#if defined(USE_API) || defined(USE_MQTT)
#ifdef USE_API
  // Only clients that subscribed to states (Home Assistant), not a log viewer
  if (api::global_api_server != nullptr && api::global_api_server->is_connected(true)) return true;
#endif
#ifdef USE_MQTT
  if (mqtt::global_mqtt_client != nullptr && mqtt::global_mqtt_client->is_connected()) return true;
#endif
  return false;
#else
  return true;
#endif
}

// WiFi wake: fire on_ready as soon as the frame is drawn, the clock is synced and the values are
// delivered. If that never happens (router or Home Assistant down), run_duration ends the wake.
void ShellyHTDisplay::check_wifi_wake_done_() {
  if (!this->early_sleep_ || this->ota_active_) return;
  bool done = this->disp_temp_ != -999 && this->wifi_connected_() &&
              (this->time_ == nullptr || this->time_synced_) && this->client_connected_() &&
              (this->batt_presence_ == nullptr || this->is_battery_present());
  if (!done) {
    this->wifi_done_since_ = 0;
    return;
  }
  uint32_t now = millis();
  if (this->wifi_done_since_ == 0) this->wifi_done_since_ = now;
  if (now - this->wifi_done_since_ < WIFI_SETTLE_MS) return;
  this->early_sleep_ = false;  // once per wake
  ESP_LOGI(TAG, "WiFi wake done after %lu ms", (unsigned long) now);
  this->on_ready_trigger_.trigger();
}

void ShellyHTDisplay::check_and_update_() {
  if (this->ota_active_) return;
  if (!this->display_ || !this->display_->is_ready()) return;

  // WiFi cycle: hold the frame until the connection is up (max 15 s after boot).
  // Otherwise globe and bars are drawn with the pre-connect defaults, and the
  // deep-sleep run_duration can end before any later redraw happens.
  bool wifi_up = this->wifi_connected_();
  if (!this->wifi_skipped_ && !wifi_up && millis() < WIFI_WAIT_MS) return;

  bool has_t = this->temp_sensor_ && this->temp_sensor_->has_state();
  bool has_h = this->humi_sensor_ && this->humi_sensor_->has_state();

  int new_temp, new_humi;
  float raw_temp;

  // (int)NaN / (int)inf is undefined behaviour, so only finite readings are used
  bool sensors_ok = has_t && has_h &&
                    std::isfinite(this->temp_sensor_->state) && std::isfinite(this->humi_sensor_->state);

  if (sensors_ok) {
    new_temp = (int)roundf(this->temp_sensor_->state * 10.0f);
    new_humi = (int)roundf(this->humi_sensor_->state);
    raw_temp = this->temp_sensor_->state;
    rtc_sensor_misses = 0;
    this->sensor_miss_counted_ = false;
  } else if (this->deep_sleep_mode_) {
    // A polling sensor's first update comes up to ~5 s after boot. Give it that long before
    // showing the cached value, otherwise this wake would always display the previous cycle.
    if (millis() < (this->wifi_skipped_ ? SENSOR_WAIT_MS : WIFI_WAIT_MS)) return;
    if (!this->sensor_miss_counted_) {  // count once per wake
      this->sensor_miss_counted_ = true;
      if (rtc_sensor_misses < UINT8_MAX) rtc_sensor_misses++;
      ESP_LOGW(TAG, "No sensor reading in this wake (%u in a row)", (unsigned) rtc_sensor_misses);
    }
    if (rtc_state_magic == RTC_STATE_MAGIC && rtc_sensor_misses < SENSOR_MAX_MISSES) {
      new_temp = rtc_saved_temp;
      new_humi = rtc_saved_humi;
      raw_temp = rtc_saved_temp / 10.0f;
    } else {
      new_temp = TEMP_INVALID;  // sensor looks dead: show dashes instead of an old value
      new_humi = -1;
      raw_temp = NAN;
    }
  } else if (has_t && has_h) {
    new_temp = TEMP_INVALID;  // the sensor itself reports "no value" (NaN)
    new_humi = -1;
    raw_temp = NAN;
  } else {
    return;  // always-on: still waiting for the first reading
  }

  // Time: always read from ESP32 system clock (persists across deep sleep)
  int new_hour = -1, new_min = -1;
  this->get_system_time_(new_hour, new_min);

  // Signal bars and globe: 0 / off if WiFi skipped, otherwise live from the WiFi component.
  // (The wifi_signal sensor polls every 120 s, which a 20 s WiFi cycle never reaches.)
  int new_bars = 0;
  bool new_wifi = false;
  if (!this->wifi_skipped_ && wifi_up) {
    new_wifi = true;
#ifdef USE_WIFI
    new_bars = rssi_to_bars_(wifi::global_wifi_component->wifi_rssi(), this->disp_wifi_ ? this->disp_bars_ : -1);
#endif
  }

  // Icon states
  bool def_frost = raw_temp < 3.0f;

  bool new_frost    = this->get_icon_state_(this->frost_sensor_, def_frost);
  bool new_heating  = this->get_icon_state_(this->heating_sensor_, false);
  bool new_vent     = this->get_icon_state_(this->ventilator_sensor_, false);
  bool new_bt       = this->get_icon_state_(this->bluetooth_sensor_, false);
  bool new_globe    = this->get_icon_state_(this->globe_sensor_, new_wifi);
  bool new_calendar = this->get_icon_state_(this->calendar_sensor_, false);
  // 12h + arrow mode: the arrow is the PM marker (an arrow_sensor still overrides it)
  bool def_arrow = this->time_format_ == TIME_12H && this->am_pm_indicator_ == AMPM_ARROW && new_hour >= 12;
  bool new_arrow    = this->get_icon_state_(this->arrow_sensor_, def_arrow);

  // Battery: -1 = no reading (icon hidden, e.g. USB), otherwise 0..4 bars
  int new_batt = -1;
  if (this->is_battery_present()) {
    if (!std::isnan(this->batt_pct_)) {
      new_batt = this->get_battery_segments();
    } else if (rtc_batt_pct_plus1 > 0) {
      // This wake's ADC read failed: keep the icon from the last good reading
      new_batt = segments_from_percent_(rtc_batt_pct_plus1 - 1.0f);
    }
  }

  // Changed?
  bool changed = (new_temp     != this->disp_temp_)     ||
                 (new_humi     != this->disp_humi_)     ||
                 (new_hour     != this->disp_hour_)     ||
                 (new_min      != this->disp_min_)      ||
                 (new_bars     != this->disp_bars_)     ||
                 (new_wifi     != this->disp_wifi_)     ||
                 (new_frost    != this->disp_frost_)    ||
                 (new_heating  != this->disp_heating_)  ||
                 (new_vent     != this->disp_vent_)     ||
                 (new_bt       != this->disp_bt_)       ||
                 (new_globe    != this->disp_globe_)    ||
                 (new_calendar != this->disp_calendar_) ||
                 (new_arrow    != this->disp_arrow_)    ||
                 (new_batt     != this->disp_batt_);

  if (!changed) {
    // The framebuffer still holds the frame; the driver limits how often it really tries
    if (this->commit_failed_) this->commit_frame_();
    return;
  }

  ESP_LOGD(TAG, "Update: %.1fC %d%% %02d:%02d batt:%d sig:%d wifi:%d frost:%d%s",
           raw_temp, new_humi, new_hour, new_min, new_batt, new_bars,
           new_wifi, new_frost, this->wifi_skipped_ ? " [no-wifi]" : "");

  this->disp_temp_ = new_temp;       this->disp_humi_ = new_humi;
  this->disp_hour_ = new_hour;       this->disp_min_  = new_min;
  this->disp_bars_ = new_bars;       this->disp_wifi_ = new_wifi;
  this->disp_frost_ = new_frost;     this->disp_heating_ = new_heating;
  this->disp_vent_ = new_vent;       this->disp_bt_ = new_bt;
  this->disp_globe_ = new_globe;
  this->disp_calendar_ = new_calendar; this->disp_arrow_ = new_arrow;
  this->disp_batt_ = new_batt;

  // Cache sensor data to RTC for fast non-WiFi wakes (real readings only)
  if (sensors_ok) this->save_state_to_rtc_();

  // Build framebuffer
  this->display_->clear();
  this->show_temperature(raw_temp, this->temp_unit_ == TEMP_FAHRENHEIT);
  this->show_humidity(new_humi);
  if (new_hour >= 0) this->show_time(new_hour, new_min);
  this->show_signal(new_bars);

  // Icons
  this->show_globe(new_globe);
  this->show_frost(new_frost);
  this->show_heating(new_heating);
  this->show_ventilator(new_vent);
  this->show_bluetooth(new_bt);
  this->show_calendar(new_calendar);
  this->show_arrow(new_arrow);

  // Battery: shown whenever a percent reading exists (hidden on USB / without reading)
  if (new_batt >= 0) this->show_battery(new_batt);

  // Fire on_update trigger (icon overrides, etc.)
  this->on_update_trigger_.trigger();

  // Commit
  this->commit_frame_();

  // Non-WiFi cycle: display is done, fire on_ready for power_off + sleep
  if (this->wifi_skipped_) {
    this->on_ready_trigger_.trigger();
  }
}

void ShellyHTDisplay::commit_frame_() {
  // commit() also returns false if there was nothing to do: only a dirty display has failed
  bool failed = !this->display_->commit() && this->display_->is_dirty();
  if (failed && !this->commit_failed_) ESP_LOGW(TAG, "Display not updated, trying again");
  if (!failed && this->commit_failed_) ESP_LOGI(TAG, "Display updated after a failed refresh");
  this->commit_failed_ = failed;
}

// ── Lifecycle ──────────────────────────────────────────────────

void ShellyHTDisplay::setup() {
  // ── Wake source detection ───────────────────────────────────────
  // Priority: USB > GPIO > Timer
  //   USB:   always-on mode (no sleep, no WiFi skip)
  //   GPIO:  force WiFi cycle (user pressed button → wants OTA/HA)
  //   Timer: normal WiFi skip scheme

  // 1. USB detection: no battery → always-on
  if (this->deep_sleep_mode_ && this->batt_presence_ &&
      this->batt_presence_->has_state() && !this->batt_presence_->state) {
    this->deep_sleep_mode_ = false;
    ESP_LOGI(TAG, "USB powered (no battery), switching to always-on mode");
  }

  // 2. GPIO wake detection (button press)
  bool gpio_wake = false;
  bool timer_wake = false;
#ifdef USE_ESP32
  if (this->deep_sleep_mode_) {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    // IDF 6 returns a bitmap of all wakeup sources
    uint32_t causes = esp_sleep_get_wakeup_causes();
    timer_wake = (causes & BIT(ESP_SLEEP_WAKEUP_TIMER)) != 0;
    gpio_wake = (causes &
                 (BIT(ESP_SLEEP_WAKEUP_GPIO) | BIT(ESP_SLEEP_WAKEUP_EXT0) | BIT(ESP_SLEEP_WAKEUP_EXT1))) != 0;
#else
    auto cause = esp_sleep_get_wakeup_cause();
    timer_wake = cause == ESP_SLEEP_WAKEUP_TIMER;
    gpio_wake = (cause == ESP_SLEEP_WAKEUP_GPIO ||
                 cause == ESP_SLEEP_WAKEUP_EXT0 ||
                 cause == ESP_SLEEP_WAKEUP_EXT1);
#endif
    if (gpio_wake) {
      ESP_LOGI(TAG, "GPIO wake (button), forcing WiFi cycle");
    }
  }
#endif

  // 3. Deep sleep WiFi optimization
  // The ESP32 system clock persists across deep sleep — after one SNTP sync,
  // gettimeofday() returns the correct time on every subsequent wake.
  if (this->deep_sleep_mode_ && this->wifi_update_every_ > 0) {
    int h, m;
    bool clock_valid = this->get_system_time_(h, m);
    bool has_state = this->has_cached_state_();

    if (clock_valid && has_state) {
      // Warm boot: system clock running, sensor data cached
      rtc_wake_count++;
      bool wifi_cycle = gpio_wake || (rtc_wake_count % this->wifi_update_every_) == 0;

#ifdef USE_WIFI
      if (!wifi_cycle && wifi::global_wifi_component != nullptr) {
        // We run before WiFiComponent::setup() (priority PROCESSOR > WIFI). Calling disable() here
        // would be undone by its setup() (it start()s again), so tell it not to start at all.
        wifi::global_wifi_component->set_enable_on_boot(false);
        this->wifi_skipped_ = true;
        ESP_LOGI(TAG, "No-WiFi wake %lu/%lu, clock %02d:%02d",
                 (unsigned long) rtc_wake_count, (unsigned long) this->wifi_update_every_, h, m);
      } else {
        ESP_LOGI(TAG, "WiFi wake %lu/%lu%s",
                 (unsigned long) rtc_wake_count, (unsigned long) this->wifi_update_every_,
                 gpio_wake ? " (button)" : " (clock re-sync)");
      }
#else
      (void) wifi_cycle;
#endif
    } else {
      rtc_wake_count = 0;
      ESP_LOGI(TAG, "First boot (clock=%s state=%s), WiFi needed",
               clock_valid ? "ok" : "unset", has_state ? "ok" : "empty");
    }
  }

  // First boot and button wakes keep the full run_duration (time for OTA / Home Assistant)
  this->early_sleep_ = this->deep_sleep_mode_ && timer_wake && !gpio_wake && !this->wifi_skipped_;

  ESP_LOGI(TAG, "Ready (%s, power=%s)",
           this->deep_sleep_mode_ ? "deep-sleep" : "always-on",
           this->is_battery_present() ? "battery" : "USB");

  // Register time sync callback — on first boot, SNTP syncs after WiFi
  // connects (settimeofday). This triggers an immediate display update
  // so the clock shows before deep_sleep timeout kicks in.
  if (this->time_) {
    this->time_->add_on_time_sync_callback([this]() {
      int h, m;
      if (this->get_system_time_(h, m)) {
        this->time_synced_ = true;
        ESP_LOGI(TAG, "Time synced: %02d:%02d, forcing display update", h, m);
        this->force_refresh();
        this->check_and_update_();
      }
    });
  }
}

void ShellyHTDisplay::update() {
  // Throttle battery reads to battery_update_interval (first read is immediate)
  uint32_t now = millis();
  if (this->batt_last_read_ == 0 || (now - this->batt_last_read_ >= this->batt_update_interval_)) {
    this->batt_last_read_ = now;
    this->read_battery_();
  }
  this->check_and_update_();
  this->check_wifi_wake_done_();
}

void ShellyHTDisplay::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Shelly H&T Gen3:\n"
                "  Mode: %s\n"
                "  Font: %s\n"
                "  Unit: %s, time: %s, AM/PM: %s\n"
                "  Update interval: %lums\n"
                "  Sensors: temp=%s humi=%s time=%s",
                this->deep_sleep_mode_ ? "deep-sleep" : "always-on",
                this->font_ == FONT_SIEKOO ? "siekoo" : (this->font_ == FONT_SEG7 ? "seg7alpha" : "classic"),
                this->temp_unit_ == TEMP_FAHRENHEIT ? "F" : "C",
                this->time_format_ == TIME_12H ? "12h" : "24h",
                this->am_pm_indicator_ == AMPM_ARROW ? "arrow"
                    : (this->am_pm_indicator_ == AMPM_LEADING_ZERO ? "leading_zero" : "none"),
                (unsigned long) this->get_update_interval(),
                this->temp_sensor_ ? "yes" : "no",
                this->humi_sensor_ ? "yes" : "no",
                this->time_ ? "yes" : "no");
  if (this->deep_sleep_mode_) {
    ESP_LOGCONFIG(TAG,
                  "  WiFi every: %lu cycles",
                  (unsigned long) this->wifi_update_every_);
  }
  ESP_LOGCONFIG(TAG,
                "  Battery: adc=%s presence=%s power_en=%s\n"
                "           divider=%.3f range=%.1f-%.1fV interval=%lums",
                this->batt_adc_ ? "yes" : "no",
                this->batt_presence_ ? "yes" : "no",
                this->batt_power_en_ ? "yes" : "no",
                this->batt_divider_, this->batt_v_empty_, this->batt_v_full_,
                (unsigned long) this->batt_update_interval_);
  ESP_LOGCONFIG(TAG,
                "  Battery outputs: voltage=%s percent=%s ext_power=%s",
                this->batt_voltage_sensor_ ? "yes" : "no",
                this->batt_percent_sensor_ ? "yes" : "no",
                this->ext_power_sensor_ ? "yes" : "no");
  ESP_LOGCONFIG(TAG,
                "  Icons: frost=%s heat=%s vent=%s bt=%s globe=%s cal=%s arrow=%s",
                this->frost_sensor_ ? "ext" : "def",
                this->heating_sensor_ ? "ext" : "def",
                this->ventilator_sensor_ ? "ext" : "def",
                this->bluetooth_sensor_ ? "ext" : "def",
                this->globe_sensor_ ? "ext" : "def",
                this->calendar_sensor_ ? "ext" : "def",
                this->arrow_sensor_ ? "ext" : "def");
}

}  // namespace shelly_htg3
}  // namespace esphome
