// Included after the SPI driver. No erase/program operation is used in this path.
bool snapshot()
{
  if (!panel::active || !gpio_get_level(arm)) return false;
  frame[4] = 'I';
  uint16_t len = 0;
  if (execute(0, len) || len != 3) return false;
  const unsigned size = 1U << reply[13];
  static bool started = false;
  if (!started) {
    spi_bus_config_t b{};
    b.mosi_io_num = 11;
    b.sclk_io_num = 12;
    b.miso_io_num = 13;
    b.quadwp_io_num = -1;
    b.quadhd_io_num = -1;
    b.max_transfer_sz = sector;
    if (spi_bus_initialize(SPI3_HOST, &b, SPI_DMA_CH_AUTO) != ESP_OK) return false;
    started = true;
  }
  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = SPI3_HOST;
  host.max_freq_khz = 4000;
  sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
  slot.host_id = SPI3_HOST;
  slot.gpio_cs = GPIO_NUM_14;
  esp_vfs_fat_sdmmc_mount_config_t cfg{};
  cfg.max_files = 2;
  cfg.format_if_mount_failed = false;
  sdmmc_card_t *card = nullptr;
  if (esp_vfs_fat_sdspi_mount("/sd", &host, &slot, &cfg, &card) != ESP_OK) return false;
  char path[32], finalPath[32];
  struct stat st{};
  bool ok = false;
  unsigned saved = 0;
  for (unsigned i = 1; i < 10000; i++) {
    snprintf(path, sizeof(path), "/sd/C%04u.TMP", i);
    snprintf(finalPath, sizeof(finalPath), "/sd/C%04u.BIN", i);
    if (stat(finalPath, &st) == 0 || stat(path, &st) == 0) continue;
    const int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0) break;
    auto file = fdopen(fd, "wb");
    if (!file) {
      close(fd);
      break;
    }
    ok = true;
    frame[4] = 'R';
    for (unsigned a = 0; a < size && ok; a += sector) {
      if (a % 262144 == 0) panel::show("SAVE PC", a * 100 / size);
      ok = gpio_get_level(arm) && !execute(a, len) && len == sector &&
           fwrite(reply + 11, 1, sector, file) == sector;
    }
    ok = fclose(file) == 0 && ok;
    if (ok) {
      file = fopen(path, "rb");
      ok = file != nullptr;
      for (unsigned a = 0; a < size && ok; a += sector) {
        if (a % 262144 == 0) panel::show("CHECK PC", a * 100 / size);
        ok = gpio_get_level(arm) && !execute(a, len) && len == sector &&
             fread(frame + 9, 1, sector, file) == sector && !std::memcmp(frame + 9, reply + 11, sector);
      }
      if (file) ok = fclose(file) == 0 && ok;
    }
    if (ok) ok = rename(path, finalPath) == 0;
    if (ok) saved = i;
    break;
  }
  if (esp_vfs_fat_sdcard_unmount("/sd", card) != ESP_OK || !ok) return false;
  panel::show("SAVED C", saved);
  return true;
}
void pollButton()
{
  static bool held = false;
  static bool previous = true;
  if (previous && !panel::active) panel::show("POWER OFF", 0);
  previous = panel::active;
  if (gpio_get_level(panel::save)) {
    held = false;
    return;
  }
  if (held) return;
  held = true;
  vTaskDelay(pdMS_TO_TICKS(50));
  if (!gpio_get_level(panel::save) && !snapshot()) panel::show("SD ERROR", 0);
}
