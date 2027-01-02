// ESP32-S3 side of the motor monitor: sensors, button, lamps, relay, USB serial port and flash storage.
#include "monitor.hpp"
#include "pins.hpp"
#include "power.hpp"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <driver/pulse_cnt.h>
#include <driver/usb_serial_jtag.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_continuous.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {
using namespace motor;

constexpr gpio_num_t io(int pin)
{
  return static_cast<gpio_num_t>(pin);
}

// LIS2DW12 at 400 Hz and +-4 g. Register values are from data sheet DS11811.
class Accelerometer
{
public:
  Accelerometer()
  {
    i2c_master_bus_config_t bus{};
    bus.i2c_port = I2C_NUM_0;
    bus.sda_io_num = io(pin::SDA);
    bus.scl_io_num = io(pin::SCL);
    bus.clk_source = I2C_CLK_SRC_DEFAULT;
    bus.glitch_ignore_cnt = 7;
    i2c_master_bus_handle_t handle;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus, &handle));
    i2c_device_config_t device{};
    device.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    device.device_address = 0x18;
    device.scl_speed_hz = 400'000;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(handle, &device, &device_));
    start();
  }
  // Empty the FIFO, which holds 80 ms.
  void poll()
  {
    std::uint8_t level = 0;
    if (!get(0x2F, &level, 1)) return;
    const int count = std::min(level & 0x3F, 32);
    std::array<std::uint8_t, 32 * 6> data;
    if (!count || !get(0x28, data.data(), count * 6)) return;
    for (int i = 0; i < count; ++i)
      for (int axis = 0; axis < 3; ++axis) {
        const auto raw =
          static_cast<std::int16_t>(data[6 * i + 2 * axis] | data[6 * i + 2 * axis + 1] << 8);
        rms_[axis].add(static_cast<float>(raw) * 0.122F);  // 0.488 mg for each of the upper 14 bits
      }
    samples_ += count;
  }
  // mg of all axes together. A window without enough samples is a fault, and the sensor is set up again.
  float take(bool& good)
  {
    float sum = 0;
    for (auto& axis : rms_) sum += axis.take();
    good = samples_ >= 400 * windowMs / 1000 / 2;
    samples_ = 0;
    if (!good) start();
    return std::sqrt(sum);
  }

private:
  bool get(std::uint8_t address, std::uint8_t *data, std::size_t size)
  {
    return i2c_master_transmit_receive(device_, &address, 1, data, size, 20) == ESP_OK;
  }
  bool set(std::uint8_t address, std::uint8_t value)
  {
    const std::uint8_t data[]{address, value};
    return i2c_master_transmit(device_, data, sizeof data, 20) == ESP_OK;
  }
  void start()
  {
    std::uint8_t id = 0;
    if (!get(0x0F, &id, 1) || id != 0x44) return;
    // FIFO off and on again, block update with address increment, +-4 g low noise, 400 Hz high
    // performance.
    set(0x2E, 0x00) && set(0x21, 0x0C) && set(0x25, 0x14) && set(0x2E, 0xC0) && set(0x20, 0x74);
  }

  i2c_master_dev_handle_t device_ = nullptr;
  std::array<Rms, 3> rms_;
  std::uint32_t samples_ = 0;
};

// ACS758LCB-050B at 3.3 V: 40 mV for each ampere at 5 V, in proportion to the supply. The mean is no
// current.
class Current
{
public:
  Current()
  {
    adc_unit_t unit;
    adc_channel_t channel;
    ESP_ERROR_CHECK(adc_continuous_io_to_channel(pin::CT, &unit, &channel));
    adc_continuous_handle_cfg_t memory{};
    memory.max_store_buf_size = 8192;
    memory.conv_frame_size = 400;
    ESP_ERROR_CHECK(adc_continuous_new_handle(&memory, &adc_));
    adc_digi_pattern_config_t pattern{};
    pattern.atten = ADC_ATTEN_DB_12;
    pattern.channel = channel;
    pattern.unit = unit;
    pattern.bit_width = ADC_BITWIDTH_12;
    adc_continuous_config_t config{};
    config.pattern_num = 1;
    config.adc_pattern = &pattern;
    config.sample_freq_hz = 10'000;
    config.conv_mode = ADC_CONV_SINGLE_UNIT_1;
    config.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2;
    ESP_ERROR_CHECK(adc_continuous_config(adc_, &config));
    adc_cali_curve_fitting_config_t curve{};
    curve.unit_id = unit;
    curve.chan = channel;
    curve.atten = ADC_ATTEN_DB_12;
    curve.bitwidth = ADC_BITWIDTH_12;
    if (adc_cali_create_scheme_curve_fitting(&curve, &scale_) != ESP_OK) scale_ = nullptr;
    ESP_ERROR_CHECK(adc_continuous_start(adc_));
  }
  void poll()
  {
    alignas(4) std::array<std::uint8_t, 400> data;
    std::uint32_t size = 0;
    while (adc_continuous_read(adc_, data.data(), data.size(), &size, 0) == ESP_OK)
      for (std::uint32_t i = 0; i + SOC_ADC_DIGI_RESULT_BYTES <= size; i += SOC_ADC_DIGI_RESULT_BYTES) {
        const int raw = reinterpret_cast<const adc_digi_output_data_t *>(&data[i])->type2.data;
        int mv = raw * 3100 / 4095;
        if (scale_) adc_cali_raw_to_voltage(scale_, raw, &mv);
        rms_.add(static_cast<float>(mv));
      }
  }
  float take() { return std::sqrt(rms_.take()) * (1000 / (40 * 3.3F / 5)); }

private:
  adc_continuous_handle_t adc_ = nullptr;
  adc_cali_handle_t scale_ = nullptr;
  Rms rms_;
};

class Pulses
{
public:
  Pulses()
  {
    pcnt_unit_config_t config{};
    config.low_limit = -1;
    config.high_limit = 32767;
    ESP_ERROR_CHECK(pcnt_new_unit(&config, &unit_));
    pcnt_glitch_filter_config_t filter{};
    filter.max_glitch_ns = 10'000;
    ESP_ERROR_CHECK(pcnt_unit_set_glitch_filter(unit_, &filter));
    pcnt_chan_config_t pins{};
    pins.edge_gpio_num = pin::PULSE;
    pins.level_gpio_num = -1;
    pcnt_channel_handle_t channel;
    ESP_ERROR_CHECK(pcnt_new_channel(unit_, &pins, &channel));
    ESP_ERROR_CHECK(pcnt_channel_set_edge_action(channel, PCNT_CHANNEL_EDGE_ACTION_HOLD,
                                                 PCNT_CHANNEL_EDGE_ACTION_INCREASE));
    ESP_ERROR_CHECK(pcnt_unit_enable(unit_));
    ESP_ERROR_CHECK(pcnt_unit_clear_count(unit_));
    ESP_ERROR_CHECK(pcnt_unit_start(unit_));
  }
  std::uint32_t take()
  {
    int count = 0;
    pcnt_unit_get_count(unit_, &count);
    pcnt_unit_clear_count(unit_);
    return static_cast<std::uint32_t>(std::max(count, 0));
  }

private:
  pcnt_unit_handle_t unit_ = nullptr;
};

// Settings and history in flash.
class Store
{
public:
  Store()
  {
    if (const auto error = nvs_flash_init();
        error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND) {
      ESP_ERROR_CHECK(nvs_flash_erase());
      ESP_ERROR_CHECK(nvs_flash_init());
    }
    ESP_ERROR_CHECK(nvs_open("motor", NVS_READWRITE, &nvs_));
  }
  template <typename T>
  T load(const char *key)
  {
    T value{};
    std::size_t size = sizeof value;
    if (nvs_get_blob(nvs_, key, &value, &size) != ESP_OK || size != sizeof value) return {};
    return value;
  }
  template <typename T>
  void save(const char *key, const T& value)
  {
    nvs_set_blob(nvs_, key, &value, sizeof value);
    nvs_commit(nvs_);
  }

private:
  nvs_handle_t nvs_ = 0;
};

// Text lines on the USB serial port. Without a host they are dropped.
class Console
{
public:
  Console()
  {
    usb_serial_jtag_driver_config_t config{};
    config.tx_buffer_size = 4096;
    config.rx_buffer_size = 256;
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&config));
  }
  [[gnu::format(printf, 2, 3)]] void print(const char *format, ...)
  {
    std::array<char, 256> text;
    va_list list;
    va_start(list, format);
    const int size = std::vsnprintf(text.data(), text.size(), format, list);
    va_end(list);
    if (size > 0)
      usb_serial_jtag_write_bytes(text.data(), std::min<std::size_t>(size, text.size() - 1), 0);
  }
  // True when a whole line is in `line`.
  bool read(std::string& line)
  {
    for (char c; usb_serial_jtag_read_bytes(&c, 1, 0) == 1;) {
      if (c == '\r' || c == '\n') {
        line.swap(text_);
        text_.clear();
        if (!line.empty()) return true;
      } else if (text_.size() < 64) {
        text_ += c;
      }
    }
    return false;
  }

private:
  std::string text_;
};

class App
{
public:
  void run()
  {
    gpio_config_t out{};
    out.pin_bit_mask = 1ULL << pin::RELAY | 1ULL << pin::BUZZ | 1ULL << pin::LEDR | 1ULL << pin::LEDS |
                       1ULL << pin::POWERA | 1ULL << pin::POWERB | 1ULL << pin::LEDP;
    out.mode = GPIO_MODE_OUTPUT;
    ESP_ERROR_CHECK(gpio_config(&out));
    gpio_config_t key{};
    key.pin_bit_mask = 1ULL << pin::BOOT | 1ULL << pin::START;
    key.mode = GPIO_MODE_INPUT;
    key.pull_up_en = GPIO_PULLUP_ENABLE;
    ESP_ERROR_CHECK(gpio_config(&key));
    gpio_config_t loop{};
    loop.pin_bit_mask = 1ULL << pin::LOOP;
    loop.mode = GPIO_MODE_INPUT;
    ESP_ERROR_CHECK(gpio_config(&loop));
    ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));

    std::int64_t next = esp_timer_get_time() + windowMs * 1000;
    for (std::uint32_t windows = 0;;) {
      vTaskDelay(pdMS_TO_TICKS(10));
      esp_task_wdt_reset();
      accelerometer_.poll();
      current_.poll();
      report(power_.loop(gpio_get_level(io(pin::LOOP)) != 0));
      button();
      startKey();
      if (std::string line; console_.read(line)) command(line);
      if (esp_timer_get_time() >= next) {
        next += windowMs * 1000;
        ++windows;
        Sample sample;
        sample.vibration = accelerometer_.take(sample.sensor);
        sample.current = current_.take();
        sample.pulses = pulses_.take();
        Event event;
        const PowerEvent power = power_.step(monitor_, sample, event);
        report(event);
        report(power);
        if (log_ && windows % 4 == 0) status();
        if (power_.on() && windows % (60'000 / windowMs) == 0) saveUsed();
        if (windows % (600'000 / windowMs) == 0) store_.save("history", monitor_.history());
      }
      show();
    }
  }

private:
  static std::uint32_t ms() { return static_cast<std::uint32_t>(esp_timer_get_time() / 1000); }

  void report(Event event)
  {
    if (event == Event::none) return;
    static constexpr const char *text[]{
      "",
      "motor runs",
      "MOTOR STOPPED",
      "motor runs again",
      "VIBRATION SENSOR FAULT",
      "standing motor learned. Start the motor, then press SET or send: next",
      "learned",
      "NOT LEARNED: no sensor tells a running motor from a standing one"};
    console_.print("%lu s: %s\r\n", static_cast<unsigned long>(ms() / 1000),
                   text[static_cast<int>(event)]);
    if (event == Event::learned) store_.save("settings", monitor_.settings());
    if (event == Event::stopped || event == Event::resumed || event == Event::fault)
      store_.save("history", monitor_.history());
    if (event == Event::learned || event == Event::learnFailed) status();
  }

  void report(PowerEvent event)
  {
    if (event == PowerEvent::none) return;
    static constexpr const char *text[]{
      "",
      "motor power on",
      "motor power off",
      "time is up, motor power off",
      "motor stands, motor power off",
      "MOTOR STILL HAS POWER. Switch the breaker off: both relays have welded",
      "TOO MUCH CURRENT, motor power off",
      "the motor has to rest first",
      "the motor has rested",
      "MOTOR TOO HOT, motor power off",
      "A RELAY HAS WELDED. Switch the breaker off and change K2 and K3, "
      "then send: repaired",
      "STOP, motor power off",
      "no start: STOP is pressed, its loop is open, or mains is missing"};
    console_.print("%lu s: %s\r\n", static_cast<unsigned long>(ms() / 1000),
                   text[static_cast<int>(event)]);
    // Learning needs a motor that runs to the end.
    if (event == PowerEvent::off || event == PowerEvent::timeUp || event == PowerEvent::stopped ||
        event == PowerEvent::overload || event == PowerEvent::hot || event == PowerEvent::welded ||
        event == PowerEvent::stopKey)
      monitor_.cancel();
    if (event == PowerEvent::welded) beepUntil_ = ms() + 300;
    if (event == PowerEvent::resting || event == PowerEvent::noLoop) {
      beepUntil_ = ms() + 300;
      if (event == PowerEvent::resting) console_.print("%.1f min left\r\n", power_.restLeftMs() / 6e4);
    } else {
      saveUsed();
    }
  }

  // Learning starts with a standing motor.
  void learn()
  {
    if (power_.on()) return console_.print("switch the motor off first\r\n");
    monitor_.learn();
    console_.print("learning. The motor has to stand still now\r\n");
  }

  void status()
  {
    const auto& p = power_.settings();
    if (!p.control) console_.print("relays not used | ");
    else
      console_.print("power %s, limit %.1f min, left %.1f min, cut when stopped %s | ",
                     power_.on() ? "ON" : "off", p.limitMs / 6e4, power_.leftMs() / 6e4,
                     p.cutStopped ? "yes" : "no");
    if (p.control)
      console_.print("motor %.1f A, heat %.0f %%, STOP loop %s%s | ", p.motorMa / 1e3,
                     power_.used().heat / Power::hotLimit * 100, power_.loopClosed() ? "closed" : "OPEN",
                     power_.used().welded ? ", RELAY WELDED" : "");
    if (p.control)
      console_.print("rest %.1f min, left %.1f min, trips above %.1f A | ", p.restMs / 6e4,
                     power_.restLeftMs() / 6e4, power_.tripMa(monitor_.settings().usual) / 1e3);
    const auto& h = monitor_.history();
    const auto& s = monitor_.settings();
    console_.print("%s | stops %lu%s, last %.1f s, longest %.1f s, standing %.0f s, running %.0f s",
                   stateNames[static_cast<int>(monitor_.state())], static_cast<unsigned long>(h.stops),
                   h.seen ? "" : " (NEW)", h.lastStopMs / 1e3, h.longestStopMs / 1e3, h.stoppedMs / 1e3,
                   h.runningMs / 1e3);
    static constexpr const char *units[]{"mg", "mA", "/s"};
    for (int c = 0; c < channels; ++c) {
      console_.print(" | %s %.1f %s", names[c], monitor_.value(c), units[c]);
      if (s.limit[c] > 0) console_.print(" (limit %.1f)", s.limit[c]);
      else console_.print(" (not used)");
    }
    console_.print("\r\n");
  }

  void command(std::string_view line)
  {
    if (line == "status") return status();
    if (line == "learn" && !monitor_.learning()) {
      return learn();
    }
    if (line == "next" && monitor_.state() == State::learnWait) {
      monitor_.learn();
      return console_.print("learning the running motor\r\n");
    }
    if (line == "cancel") monitor_.cancel();
    else if (line == "ack") acknowledge();
    else if (line == "clear") monitor_.clear(), store_.save("history", monitor_.history());
    else if (line == "log") log_ = !log_;
    else if (line == "off") {
      if (power_.on()) report(power_.toggle(monitor_));
    } else if (line == "cut on" || line == "cut off") power_.cutStopped(line == "cut on"), savePower();
    else if (line == "relays on" || line == "relays off")
      power_.control(line == "relays on"), savePower();
    else if (line == "repaired") power_.repaired(), saveUsed();
    else if (line.starts_with("motor ")) {
      if (!power_.motor(static_cast<float>(number(line.substr(6)) * 1000)))
        return console_.print("0.5 to 10 A, the current on the name plate\r\n");
      savePower();
    } else if (line.starts_with("rest ")) {
      const double minutes = number(line.substr(5));
      if (!(minutes >= 0 && minutes <= 1440)) return console_.print("0 to 1440 minutes\r\n");
      power_.rest(static_cast<std::uint32_t>(minutes * 60'000)), savePower();
    } else if (line.starts_with("trip ")) {
      const double amperes = number(line.substr(5));
      if (!(amperes == 0 || (amperes >= 0.5 && amperes <= 35)))
        return console_.print("0.5 to 35 A, or 0 for 1.5 times the learned current\r\n");
      power_.trip(static_cast<float>(amperes * 1000)), savePower();
    } else if (line.starts_with("limit ")) {
      const double minutes = number(line.substr(6));
      if (!(minutes >= 0 && minutes <= 1440) ||
          !power_.limit(static_cast<std::uint32_t>(minutes * 60'000)))
        return console_.print("0.1 to 1440 minutes, or 0 for no limit\r\n");
      savePower();
    } else if (line.starts_with("time ")) {
      const double seconds = number(line.substr(5));
      if (!(seconds > 0 && seconds < 1000) ||
          !monitor_.stopTime(static_cast<std::uint32_t>(seconds * 1000)))
        return console_.print("0.5 to 600 seconds\r\n");
      store_.save("settings", monitor_.settings());
    } else {
      return console_.print(
        "status, log, learn, next, cancel, ack, clear, time <seconds>,\r\n"
        "off, motor <amperes>, limit <minutes>, rest <minutes>, trip <amperes>, cut on|off,\r\n"
        "relays on|off, repaired\r\n");
    }
    console_.print("ok\r\n");
  }

  // The whole text has to be a number. NaN otherwise. A line ends with a zero.
  static double number(std::string_view text)
  {
    char *end = nullptr;
    const double value = std::strtod(text.data(), &end);
    return text.empty() || end != text.data() + text.size() ? std::nan("") : value;
  }

  void saveUsed() { store_.save("used", power_.used()); }
  void savePower() { store_.save("power", power_.settings()); }

  void acknowledge()
  {
    power_.acknowledge();
    monitor_.acknowledge();
    store_.save("history", monitor_.history());
  }

  // Short: next step of learning, otherwise acknowledge. 3 s: start or cancel learning.
  void button()
  {
    const bool down = gpio_get_level(io(pin::BOOT)) == 0;
    if (down) {
      if (held_ < 1000) ++held_;
      if (held_ == 300) monitor_.learning() ? monitor_.cancel() : learn();
      return;
    }
    if (held_ >= 3 && held_ < 300) {
      if (monitor_.state() == State::learnWait) monitor_.learn();
      else if (!monitor_.learning()) acknowledge();
    }
    held_ = 0;
  }

  // Acts once for each press that lasts 50 ms.
  void startKey()
  {
    pressed_ = gpio_get_level(io(pin::START)) == 0 ? std::min(pressed_ + 1, 1000) : 0;
    if (pressed_ == 5) report(power_.toggle(monitor_));
  }

  void show()
  {
    const auto now = ms();
    const bool slow = now % 1000 < 500, fast = now % 200 < 100;
    bool green = false, red = false;
    switch (monitor_.state()) {
    case State::unlearned:     green = slow, red = !slow; break;
    case State::learnStanding: red = fast; break;
    case State::learnWait:     green = slow; break;
    case State::learnRunning:  green = fast; break;
    case State::starting:      break;
    case State::off:
      red = power_.reason() != PowerEvent::none || (!monitor_.history().seen && slow);
      break;
    case State::running: green = true, red = !monitor_.history().seen && slow; break;
    case State::stopped: red = true; break;
    case State::fault:   red = fast; break;
    }
    if (power_.stillRuns()) red = fast;
    gpio_set_level(io(pin::POWERA), power_.relayA());
    gpio_set_level(io(pin::POWERB), power_.relayB());
    gpio_set_level(io(pin::LEDP), power_.on() || (power_.restLeftMs() && slow));
    gpio_set_level(io(pin::LEDR), green);
    gpio_set_level(io(pin::LEDS), red);
    gpio_set_level(io(pin::RELAY), monitor_.relay());
    gpio_set_level(io(pin::BUZZ), ((monitor_.sound() || power_.sound()) && slow) ||
                                    static_cast<std::int32_t>(beepUntil_ - now) > 0);
  }

  Console console_;
  Store store_;
  Accelerometer accelerometer_;
  Current current_;
  Pulses pulses_;
  Monitor monitor_{store_.load<Settings>("settings"), store_.load<History>("history")};
  Power power_{store_.load<PowerSettings>("power"), store_.load<Used>("used")};
  std::uint32_t beepUntil_ = 0;
  int held_ = 0;
  int pressed_ = 1000;  // START has to be released once after power on
  bool log_ = false;
};
}  // namespace

extern "C" void app_main()
{
  // For ever, and not on the small stack of the main task.
  static App app;
  app.run();
}
