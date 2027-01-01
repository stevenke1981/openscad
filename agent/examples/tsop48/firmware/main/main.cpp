// ESP32-S3 side of the TSOP48 board: pins, USB serial port and the serial port of the router.
#include "server.hpp"

#include <driver/gpio.h>
#include <driver/uart.h>
#include <driver/usb_serial_jtag.h>
#include <esp_cpu.h>
#include <esp_rom_gpio.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <soc/gpio_sig_map.h>
#include <soc/gpio_struct.h>

#include <algorithm>

namespace {
using tsop::Mask;

// The flash bus, without the serial port, LED and boot button.
constexpr Mask busPins = [] {
  using namespace tsop::pin;
  Mask mask = 0;
  for (const int io : {P7, P8, P9, P11, P15, P16, P17, P18, P19, P26, P28, P29, P30, P31, P32, P33, P35, P38, P40, P41,
                       P42, P43, P44, SER, SCK, RCK, SROE, SCS0, FEN})
    mask |= tsop::bit(io);
  return mask;
}();

class Pins final : public tsop::Io
{
public:
  Pins()
  {
    gpio_config_t config{};
    config.pin_bit_mask = busPins;
    config.mode = GPIO_MODE_INPUT;
    ESP_ERROR_CHECK(gpio_config(&config));
    for (int io = 0; io < 49; ++io)
      if (busPins >> io & 1) esp_rom_gpio_connect_out_signal(io, SIG_GPIO_OUT_IDX, false, false);
  }
  void outputs(Mask mask) override
  {
    mask &= busPins;
    GPIO.enable_w1tc = static_cast<std::uint32_t>(busPins & ~mask);
    GPIO.enable1_w1tc.val = static_cast<std::uint32_t>((busPins & ~mask) >> 32);
    GPIO.enable_w1ts = static_cast<std::uint32_t>(mask);
    GPIO.enable1_w1ts.val = static_cast<std::uint32_t>(mask >> 32);
  }
  // Clears after the levels are set, so that a falling strobe never comes before its data.
  void write(Mask set, Mask clear) override
  {
    GPIO.out_w1ts = static_cast<std::uint32_t>(set);
    GPIO.out1_w1ts.val = static_cast<std::uint32_t>(set >> 32);
    GPIO.out_w1tc = static_cast<std::uint32_t>(clear);
    GPIO.out1_w1tc.val = static_cast<std::uint32_t>(clear >> 32);
  }
  Mask read() override
  {
    const std::uint32_t low = GPIO.in;
    return static_cast<Mask>(GPIO.in1.val) << 32 | low;
  }
  void wait(std::uint32_t ns) override
  {
    if (ns >= 2'000'000) return vTaskDelay(pdMS_TO_TICKS(ns / 1'000'000) + 1);
    const auto cycles = (ns * CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ + 999) / 1000;
    const auto start = esp_cpu_get_cycle_count();
    while (esp_cpu_get_cycle_count() - start < cycles) {
    }
  }
  std::uint64_t micros() override { return static_cast<std::uint64_t>(esp_timer_get_time()); }
  void rest() override { vTaskDelay(1); }
};

class Usb final : public tsop::Link
{
public:
  Usb()
  {
    usb_serial_jtag_driver_config_t config{};
    config.tx_buffer_size = 32768;
    config.rx_buffer_size = 32768;
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&config));
  }
  bool read(std::uint8_t *data, std::size_t size) override
  {
    while (size) {
      const int got = usb_serial_jtag_read_bytes(data, size, pdMS_TO_TICKS(500));
      if (got <= 0) return false;
      data += got, size -= got;
    }
    return true;
  }
  int some(std::uint8_t *data, std::size_t size, TickType_t ticks) { return usb_serial_jtag_read_bytes(data, size, ticks); }
  void write(const std::uint8_t *data, std::size_t size) override
  {
    for (int idle = 0; size && idle < 20;) {
      const int sent = usb_serial_jtag_write_bytes(data, std::min<std::size_t>(size, 4096), pdMS_TO_TICKS(100));
      idle = sent > 0 ? 0 : idle + 1;
      if (sent > 0) data += sent, size -= sent;
    }
  }
};

class Router final : public tsop::Target
{
public:
  explicit Router(Usb& usb) : usb_(usb)
  {
    gpio_config_t config{};
    config.pin_bit_mask = tsop::bit(tsop::pin::RSTG) | tsop::bit(tsop::pin::LEDG);
    config.mode = GPIO_MODE_OUTPUT;
    ESP_ERROR_CHECK(gpio_config(&config));
    gpio_set_level(static_cast<gpio_num_t>(tsop::pin::RSTG), 0);
    busy(false);
    ESP_ERROR_CHECK(uart_driver_install(port, 16384, 4096, 0, nullptr, 0));
    speed(115200);
    ESP_ERROR_CHECK(uart_set_pin(port, tsop::pin::UTX, tsop::pin::URX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
  }
  void busy(bool on) override { gpio_set_level(static_cast<gpio_num_t>(tsop::pin::LEDG), on); }
  void reset(std::uint32_t ms) override
  {
    gpio_set_level(static_cast<gpio_num_t>(tsop::pin::RSTG), 1);
    vTaskDelay(pdMS_TO_TICKS(ms) + 1);
    gpio_set_level(static_cast<gpio_num_t>(tsop::pin::RSTG), 0);
  }
  void bridge(std::uint32_t baud) override
  {
    speed(baud);
    uart_flush_input(port);
    std::array<std::uint8_t, 512> data;
    tsop::Exit exit;
    for (;;) {
      const int up = uart_read_bytes(port, data.data(), data.size(), pdMS_TO_TICKS(2));
      if (up > 0) usb_.write(data.data(), up);
      const int down = usb_.some(data.data(), data.size(), pdMS_TO_TICKS(1));
      if (down <= 0) continue;
      const auto keep = exit.pass(data.data(), down);
      if (!keep.empty()) uart_write_bytes(port, keep.data(), keep.size());
      if (exit.found()) return;
    }
  }

private:
  static constexpr uart_port_t port = UART_NUM_1;
  static void speed(std::uint32_t baud)
  {
    uart_config_t config{};
    config.baud_rate = static_cast<int>(baud);
    config.data_bits = UART_DATA_8_BITS;
    config.parity = UART_PARITY_DISABLE;
    config.stop_bits = UART_STOP_BITS_1;
    config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    config.source_clk = UART_SCLK_DEFAULT;
    ESP_ERROR_CHECK(uart_param_config(port, &config));
  }
  Usb& usb_;
};

void serve(void *)
{
  static Pins pins;
  static tsop::Board board(pins);
  static Usb usb;
  static Router router(usb);
  static tsop::Server server(board, usb, router);
  for (;;)
    if (!server.step()) vTaskDelay(1);
}
}  // namespace

extern "C" void app_main()
{
  xTaskCreatePinnedToCore(serve, "serve", 16384, nullptr, 5, nullptr, 1);
}
