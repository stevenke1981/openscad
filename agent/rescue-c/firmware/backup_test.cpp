// Offline integration test. Redirect FatFs paths to a private temporary folder.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <stdexcept>
#include <unistd.h>
#include <sys/stat.h>
#include "policy.hpp"
namespace {
constexpr int sector = 4096, arm = 16, ESP_OK = 0, SPI3_HOST = 3, SPI_DMA_CH_AUTO = 1, GPIO_NUM_14 = 14;
constexpr int pdMS_TO_TICKS(int n)
{
  return n;
}
void vTaskDelay(int)
{
}
bool unmountError = false, saved = false;
bool writeEnabled = false, corrupt = false, cardMissing = false;
int gpio_get_level(int n)
{
  return n == arm ? !writeEnabled : 1;
}
namespace panel {
constexpr int save = 41;
bool active = true;
void show(const char *label, unsigned)
{
  if (std::strcmp(label, "SAVED C") == 0) saved = true;
}
}  // namespace panel
struct spi_bus_config_t {
  int mosi_io_num, sclk_io_num, miso_io_num, quadwp_io_num, quadhd_io_num, max_transfer_sz;
};
struct sdmmc_card_t {
};
struct sdmmc_host_t {
  int slot, max_freq_khz;
};
struct sdspi_device_config_t {
  int host_id, gpio_cs;
};
struct esp_vfs_fat_sdmmc_mount_config_t {
  int max_files;
  bool format_if_mount_failed;
};
sdmmc_host_t SDSPI_HOST_DEFAULT()
{
  return {};
}
sdspi_device_config_t SDSPI_DEVICE_CONFIG_DEFAULT()
{
  return {};
}
int spi_bus_initialize(int, spi_bus_config_t *, int)
{
  return 0;
}
int esp_vfs_fat_sdspi_mount(const char *, sdmmc_host_t *, sdspi_device_config_t *,
                            esp_vfs_fat_sdmmc_mount_config_t *c, sdmmc_card_t **)
{
  return cardMissing || c->format_if_mount_failed;
}
int esp_vfs_fat_sdcard_unmount(const char *, sdmmc_card_t *)
{
  return unmountError;
}
uint8_t frame[sector + 13], reply[sector + 15];
int reads = 0;
int execute(unsigned a, uint16_t& len)
{
  if (frame[4] == 'I') {
    len = 3;
    reply[13] = 13;
    return 0;
  }
  if (frame[4] != 'R') throw std::logic_error("write attempted");
  ++reads;
  len = sector;
  std::memset(reply + 11, (a / sector) + 1, sector);
  if (corrupt && reads > 2) reply[11] ^= 1;
  return 0;
}
#define stat(p, s) stat((p) + 4, s)
#define open(p, f, m) open((p) + 4, f, m)
#define fopen(p, f) fopen((p) + 4, f)
#define rename(a, b) rename((a) + 4, (b) + 4)
#include "backup.hpp"
#undef stat
#undef open
#undef fopen
#undef rename
void check(bool ok)
{
  if (!ok) throw std::runtime_error("offline verification failed");
}
}  // namespace
int main()
{
  namespace fs = std::filesystem;
  auto before = fs::current_path();
  auto dir = fs::temp_directory_path() / ("rescue-c-" + std::to_string(std::rand()));
  if (!fs::create_directory(dir)) return 1;
  fs::current_path(dir);
  pollButton();
  writeEnabled = true;
  check(!snapshot());
  writeEnabled = false;
  panel::active = false;
  check(!snapshot());
  panel::active = true;
  cardMissing = true;
  check(!snapshot());
  cardMissing = false;
  check(snapshot() && reads == 4 && fs::file_size("C0001.BIN") == 8192);
  reads = 0;
  corrupt = true;
  check(!snapshot() && fs::exists("C0002.TMP") && !fs::exists("C0002.BIN"));
  reads = 0;
  corrupt = false;
  check(snapshot() && saved && fs::exists("C0003.BIN"));
  saved = false;
  unmountError = true;
  check(!snapshot() && !saved);
  check(rescue::match(1800, 0xef, 0x60, 0x17) && !rescue::match(3300, 0xef, 0x60, 0x17));
  check(!rescue::safe(true, false, 18, 1800) && !rescue::safe(false, true, 33, 3300));
  for (auto n : {"C0001.BIN", "C0002.TMP", "C0003.BIN", "C0004.BIN"}) fs::remove(n);
  fs::current_path(before);
  fs::remove(dir);
}
