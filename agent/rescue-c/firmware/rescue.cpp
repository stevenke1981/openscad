// Rev C ESP32-S3 companion to Espressif ESP USB Bridge. SPI mode uses native USB.
// Only the externally wired SPI2 device is accessed. No internal flash API.
#include "driver/gpio.h"
#include "driver/spi_master.h"
#ifdef RESCUE_SINGLE
#include "driver/usb_serial_jtag.h"
#else
#include "driver/uart.h"
#endif
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

#include "panel.hpp"
#include "esp_vfs_fat.h"
#include "driver/sdspi_host.h"
#include "sdmmc_cmd.h"
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
static_assert(CONFIG_BRIDGE_GPIO_LED1 == 17 && CONFIG_BRIDGE_GPIO_LED2 == 18 &&
              CONFIG_BRIDGE_GPIO_LED3 == 21);
static_assert(CONFIG_ESP_MAIN_TASK_STACK_SIZE >= 10240);
namespace {
constexpr auto mode = GPIO_NUM_15, arm = GPIO_NUM_16;
#ifndef RESCUE_SINGLE
constexpr auto port = UART_NUM_0;
#endif
constexpr unsigned sector = 4096;
static_assert(CONFIG_DEBUG_PROBE_GPIO_TMS == 8 && CONFIG_DEBUG_PROBE_GPIO_TCK == 10 &&
              CONFIG_DEBUG_PROBE_GPIO_TDI == 3 && CONFIG_DEBUG_PROBE_GPIO_TDO == 9);
static_assert(CONFIG_SERIAL_HANDLER_GPIO_BOOT == 4 && CONFIG_SERIAL_HANDLER_GPIO_TXD == 5 &&
              CONFIG_SERIAL_HANDLER_GPIO_RXD == 6 && CONFIG_SERIAL_HANDLER_GPIO_RST == 7);
spi_device_handle_t chip;
alignas(4) uint8_t tx[sector + 4], rx[sector + 4], frame[9 + sector + 4], reply[11 + sector + 4];
bool transfer(unsigned bytes)
{
  spi_transaction_t t{};
  t.length = 8 * bytes;
  t.tx_buffer = tx;
  t.rx_buffer = rx;
  return spi_device_transmit(chip, &t) == ESP_OK;
}
bool status(uint8_t cmd, uint8_t& result)
{
  tx[0] = cmd;
  tx[1] = 0;
  if (!transfer(2)) return false;
  result = rx[1];
  return true;
}
bool ready()
{
  const auto end = esp_timer_get_time() + 2000000;
  do {
    uint8_t sr = 0;
    if (!status(5, sr)) return false;
    if (!(sr & 1)) return true;
    vTaskDelay(1);
  } while (esp_timer_get_time() < end);
  return false;
}
bool readSector(uint32_t offset)
{
  tx[0] = 3;
  tx[1] = offset >> 16;
  tx[2] = offset >> 8;
  tx[3] = offset;
  std::memset(tx + 4, 0, sector);
  return transfer(sector + 4);
}
bool enabled()
{
  return panel::active && !gpio_get_level(panel::permit) && !gpio_get_level(mode) &&
         !gpio_get_level(arm);
}
bool program(uint32_t offset, const uint8_t *page)
{
  if (!enabled()) return false;
  tx[0] = 6;
  if (!transfer(1)) return false;
  uint8_t sr = 0;
  if (!status(5, sr) || !(sr & 2) || !enabled()) {
    tx[0] = 4;
    transfer(1);
    return false;
  }
  tx[0] = page ? 2 : 0x20;
  tx[1] = offset >> 16;
  tx[2] = offset >> 8;
  tx[3] = offset;
  if (page) std::memcpy(tx + 4, page, 256);
  return transfer(page ? 260 : 4) && ready();
}
// Return nonzero status on every failure. Do not clear any protection bits.
uint8_t execute(uint32_t address, uint16_t& length)
{
  if (frame[4] == 'V') {
    int mv = panel::voltage;
    std::memcpy(reply + 11, &mv, 4);
    reply[15] = panel::active;
    reply[16] = enabled();
    length = 6;
    return 0;
  }
  if (!panel::active || gpio_get_level(mode) != 0 || !ready()) return 1;
  tx[0] = 0x9f;
  if (!transfer(4) || !rescue::match(panel::voltage, rx[1], rx[2], rx[3])) return 2;
  if (frame[4] == 'I') {
    length = 3;
    std::memcpy(reply + 11, rx + 1, 3);
    return 0;
  }
  if (address % sector != 0 || address >= (1U << rx[3])) return 3;
  if (frame[4] == 'R') {
    if (!readSector(address)) return 4;
    length = sector;
    std::memcpy(reply + 11, rx + 4, sector);
    return 0;
  }
  if (frame[4] != 'W' || !enabled()) return 5;
  uint8_t sr1 = 0, sr2 = 0, sr3 = 0;
  if (!status(5, sr1) || !status(0x35, sr2) || !status(0x15, sr3) || (sr1 & 0x1c) || (sr2 & 0x40) ||
      (sr3 & 4))
    return 6;
  if (!readSector(address)) return 4;
  const auto *data = frame + 9;
  if (!std::memcmp(data, rx + 4, sector)) return 0;
  if (!program(address, nullptr)) return 7;
  for (unsigned i = 0; i < sector; i += 256) {
    if (std::all_of(data + i, data + i + 256, [](uint8_t b) { return b == 255; })) continue;
    if (!program(address + i, data + i)) return 8;
  }
  return readSector(address) && !std::memcmp(data, rx + 4, sector) ? 0 : 9;
}
bool receive(uint8_t *dest, unsigned count)
{
  while (count) {
#ifdef RESCUE_SINGLE
    int n = usb_serial_jtag_read_bytes(dest, count, pdMS_TO_TICKS(1500));
#else
    int n = uart_read_bytes(port, dest, count, pdMS_TO_TICKS(1500));
#endif
    if (n <= 0) return false;
    dest += n;
    count -= n;
  }
  return true;
}
void discardInput()
{
#ifdef RESCUE_SINGLE
  uint8_t buf[128];
  while (usb_serial_jtag_read_bytes(buf, sizeof(buf), pdMS_TO_TICKS(50)) > 0) {
  }
#else
  uart_flush_input(port);
#endif
}
#include "backup.hpp"
void serve()
{
  // On a partial frame require a new session. Never resync inside a write payload.
  if (usb_serial_jtag_read_bytes(frame, 1, pdMS_TO_TICKS(75)) != 1) {
    pollButton();
    return;
  }
  if (!receive(frame + 1, 8) || std::memcmp(frame, "ER32", 4) ||
      (frame[4] != 'W' && frame[4] != 'R' && frame[4] != 'I' && frame[4] != 'V')) {
    discardInput();
    return;
  }
  const unsigned bytes = frame[4] == 'W' ? sector : 0;
  if (!receive(frame + 9, bytes + 4)) {
    discardInput();
    return;
  }
  uint32_t address = 0, crc = 0;
  std::memcpy(&address, frame + 5, 4);
  std::memcpy(&crc, frame + 9 + bytes, 4);
  uint16_t length = 0;
  const uint8_t result = crc == esp_rom_crc32_le(0, frame, 9 + bytes) ? execute(address, length) : 10;
  std::memcpy(reply, "RS32", 4);
  reply[4] = result;
  std::memcpy(reply + 5, &address, 4);
  std::memcpy(reply + 9, &length, 2);
  crc = esp_rom_crc32_le(0, reply, 11 + length);
  std::memcpy(reply + 11 + length, &crc, 4);
#ifdef RESCUE_SINGLE
  if (usb_serial_jtag_write_bytes(reply, 15 + length, pdMS_TO_TICKS(2500)) != 15 + length)
    discardInput();
#else
  uart_write_bytes(port, reply, 15 + length);
#endif
}
}  // namespace
extern "C" void rescue_start()
{
  gpio_config_t g{};
  g.pin_bit_mask = (1ULL << mode) | (1ULL << arm);
  g.mode = GPIO_MODE_INPUT;
  g.pull_up_en = GPIO_PULLUP_ENABLE;
  ESP_ERROR_CHECK(gpio_config(&g));
  vTaskDelay(pdMS_TO_TICKS(50));
  if (gpio_get_level(mode) != 0) {
    panel::start(false);
    return;
  }
  esp_log_level_set("*", ESP_LOG_NONE);
  gpio_set_level(GPIO_NUM_35, 1);
  gpio_set_direction(GPIO_NUM_35, GPIO_MODE_OUTPUT);
  spi_bus_config_t bus{};
  bus.mosi_io_num = 37;
  bus.miso_io_num = 38;
  bus.sclk_io_num = 36;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = sector + 4;
  ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
  spi_device_interface_config_t dev{};
  dev.clock_speed_hz = 1000000;
  dev.spics_io_num = 35;
  dev.queue_size = 1;
  ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &dev, &chip));
#ifdef RESCUE_SINGLE
  usb_serial_jtag_driver_config_t cfg{};
  cfg.rx_buffer_size = 16384;
  cfg.tx_buffer_size = 16384;
  ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
#else
  uart_config_t cfg{};
  cfg.baud_rate = 460800;
  cfg.data_bits = UART_DATA_8_BITS;
  cfg.stop_bits = UART_STOP_BITS_1;
  cfg.parity = UART_PARITY_DISABLE;
  cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
  cfg.source_clk = UART_SCLK_DEFAULT;
  ESP_ERROR_CHECK(uart_param_config(port, &cfg));
  ESP_ERROR_CHECK(uart_driver_install(port, 8192, 0, 0, nullptr, 0));
#endif
  panel::start(true);
  for (;;) serve();
}
