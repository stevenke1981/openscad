#pragma once
#include "driver/i2c_master.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali_scheme.h"
#include "policy.hpp"
#include <cstdio>
#include <atomic>
namespace panel {
constexpr auto power = GPIO_NUM_47, oe = GPIO_NUM_48, permit = GPIO_NUM_42, save = GPIO_NUM_41;
adc_oneshot_unit_handle_t unit = nullptr;
adc_cali_handle_t cal[2]{};
i2c_master_dev_handle_t lcd = nullptr;
std::atomic<int> voltage{0};
std::atomic<bool> active{false};
int reference = 0;
void off()
{
  active = false;
  gpio_set_level(oe, 0);
  gpio_set_level(power, 0);
}
int measure(int ch)
{
  if (!unit || !cal[ch]) return -1;
  int sum = 0;
  for (int i = 0; i < 12; i++) {
    int raw = 0, mv = 0;
    if (adc_oneshot_read(unit, adc_channel_t(ch), &raw) != ESP_OK ||
        adc_cali_raw_to_voltage(cal[ch], raw, &mv) != ESP_OK)
      return -1;
    sum += mv;
  }
  return (sum + 3) / 6;
}
void show(const char *label, int number)
{
  if (!lcd) return;
  char txt[24]{};
  snprintf(txt, sizeof(txt), "%.9s %d", label, number);
  constexpr char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  constexpr uint16_t patterns[] = {
    075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717, 025755, 065656,
    074447, 065556, 074647, 074644, 074557, 055755, 072227, 011115, 055655, 044447, 057555, 075555,
    075557, 075744, 075573, 065655, 074717, 072222, 055557, 055552, 055575, 055255, 055222, 071247};
  for (int page = 0; page < 2; page++) {
    uint8_t cmd[] = {0, uint8_t(0xb2 + page), 0, 0x10};
    uint8_t pixels[129] = {0x40};
    for (unsigned i = 0; i < 16 && txt[i]; i++) {
      auto idx = std::strchr(alphabet, txt[i]);
      if (!idx) continue;
      auto bits = patterns[idx - alphabet];
      for (int y = 0; y < 8; y++)
        for (int x = 0; x < 6; x++) {
          int row = (y + 8 * page) / 2;
          if (row < 5 && (bits & (1 << ((4 - row) * 3 + 2 - x / 2)))) pixels[1 + 8 * i + x] |= 1 << y;
        }
    }
    if (i2c_master_transmit(lcd, cmd, sizeof(cmd), 40) != ESP_OK) return;
    if (i2c_master_transmit(lcd, pixels, sizeof(pixels), 40) != ESP_OK) return;
  }
}
void init()
{
  gpio_config_t outputs{};
  outputs.pin_bit_mask = (1ULL << power) | (1ULL << oe);
  outputs.mode = GPIO_MODE_OUTPUT;
  ESP_ERROR_CHECK(gpio_config(&outputs));
  off();
  gpio_config_t inputs{};
  inputs.mode = GPIO_MODE_INPUT;
  inputs.pull_up_en = GPIO_PULLUP_ENABLE;
  inputs.pin_bit_mask = (1ULL << permit) | (1ULL << save);
  ESP_ERROR_CHECK(gpio_config(&inputs));
  adc_oneshot_unit_init_cfg_t cfg{};
  cfg.unit_id = ADC_UNIT_1;
  if (adc_oneshot_new_unit(&cfg, &unit) == ESP_OK) {
    for (int i = 0; i < 2; ++i) {
      adc_oneshot_chan_cfg_t chan{};
      chan.atten = ADC_ATTEN_DB_12;
      chan.bitwidth = ADC_BITWIDTH_DEFAULT;
      adc_cali_curve_fitting_config_t c{};
      c.unit_id = ADC_UNIT_1;
      c.chan = adc_channel_t(i);
      c.atten = chan.atten;
      c.bitwidth = chan.bitwidth;
      if (adc_oneshot_config_channel(unit, c.chan, &chan) == ESP_OK)
        adc_cali_create_scheme_curve_fitting(&c, &cal[i]);
    }
  }
  i2c_master_bus_config_t bc{};
  bc.i2c_port = I2C_NUM_0;
  bc.sda_io_num = GPIO_NUM_39;
  bc.scl_io_num = GPIO_NUM_40;
  bc.clk_source = I2C_CLK_SRC_DEFAULT;
  bc.glitch_ignore_cnt = 7;
  i2c_master_bus_handle_t bus = nullptr;
  if (i2c_new_master_bus(&bc, &bus) != ESP_OK || i2c_master_probe(bus, 0x3c, 40) != ESP_OK) return;
  i2c_device_config_t dc{};
  dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dc.device_address = 0x3c;
  dc.scl_speed_hz = 400000;
  if (i2c_master_bus_add_device(bus, &dc, &lcd) != ESP_OK) return;
  uint8_t init[] = {0,    0xae, 0xd5, 0x80, 0xa8, 63,   0xd3, 0,   0x40, 0x8d, 0x14,
                    0x20, 2,    0xa1, 0xc8, 0xda, 0x12, 0x81, 100, 0xa4, 0xa6};
  if (i2c_master_transmit(lcd, init, sizeof(init), 40) != ESP_OK) {
    lcd = nullptr;
    return;
  }
  uint8_t clear[129] = {0x40};
  for (int i = 0; i < 8; i++) {
    uint8_t cmd[] = {0, uint8_t(0xb0 + i), 0, 0x10};
    i2c_master_transmit(lcd, cmd, sizeof(cmd), 40);
    i2c_master_transmit(lcd, clear, sizeof(clear), 40);
  }
  uint8_t on[] = {0, 0xaf};
  i2c_master_transmit(lcd, on, sizeof(on), 40);
}
void watch(void *arg)
{
  bool socket = arg != nullptr;
  while (true) {
    int mv = measure(socket ? 1 : 0);
    voltage = mv;
    if (!socket) show(rescue::rail(mv) == 33 ? "EXT MV" : "CHECK MV", mv);
    else if (active &&
             !rescue::safe(!gpio_get_level(permit), !gpio_get_level(GPIO_NUM_15), reference, mv))
      off();
    vTaskDelay(pdMS_TO_TICKS(socket ? 40 : 500));
  }
}
void start(bool socket)
{
  init();
  vTaskDelay(pdMS_TO_TICKS(80));
  if (socket) {
    int initial = measure(1);
    if (!gpio_get_level(permit) && initial >= 0 && initial < 200) {
      gpio_set_level(power, 1);
      vTaskDelay(pdMS_TO_TICKS(80));
      voltage = measure(1);
      reference = rescue::rail(voltage);
      if (reference && !gpio_get_level(permit)) {
        gpio_set_level(oe, 1);
        active = true;
      } else off();
    }
    show(active ? "NOR MV" : "OFF MV", voltage);
  }
  if (xTaskCreate(watch, "volts", 4096, socket ? &reference : nullptr, 5, nullptr) != pdPASS) off();
}
}  // namespace panel
