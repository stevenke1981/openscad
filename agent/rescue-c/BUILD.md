# Rescue C 重建

命令自 agent/rescue-c 執行。輸出請放在全新目錄，變更路由前先保存 paths.json。不要加 Python -O，以免停用檢查。

## 桌面工具與硬體圖面

Qt 6 Widgets、CMake 3.22 以上、Ninja、C++23、Python 3.12.10、Shapely 2.1.2、NumPy 2.6.0、Node 26.13.1。PDF 另需 sharp、pdf-lib 及支援繁體中文的系統字型。測試執行的 Python 需有 esptool 5.7.0、pyserial 3.5。

~~~text
cmake -S . -B desktop -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build desktop
cmake --build desktop --target rescue-route
ctest --test-dir desktop --output-on-failure
python board/fabricate.py design
python board/regression.py design
cd design
node ../board/sheets.cjs
node ../board/document.cjs
node ../board/model.cjs
~~~

在 OpenSCAD 開啟 assembly.scad。此模型只做尺寸外觀預覽。路由器編入 rescue-route，固定端點與幾何輸入的 SHA-256 對應 board/paths.json。預設使用已驗證的路徑。需要重算時將 RESCUE_ROUTER 指向自行編譯的 rescue-route 絕對路徑，再執行產生程序。請勿指向未審核程式。自訂 SPI 及 ADC 路徑變更後重新執行 regression.py。父專案使用 cmake -S agent -B build/agent -DOPENSCAD_AGENT_QT=ON，建置 openscad-eda-qt 時也會建置控制台。

## 韌體

在專案內的隔離目錄準備官方來源，不變更全域 PATH。避免將下載目錄或硬體備份加入版本控制。

- [ESP-IDF 5.5.3](https://github.com/espressif/esp-idf/commit/2c211b236707889e8400c4dc5644dd5c4ee071e0)
- [ESP USB Bridge](https://github.com/espressif/esp-usb-bridge/commit/3daa620d231451be6c82a304d9bc57bddd4fb1a8)，目錄 cbridge
- [esp-serial-flasher 1.11.0](https://github.com/espressif/esp-serial-flasher/commit/71bac88f810728e178782c58aa73523356dfb48f)，與 cbridge 同層，目錄 esp-serial-flasher
- espressif/tinyusb 0.18.0~6、usb_host_cdc_acm 2.5.0、usb_host_ch34x_vcp 2.2.1、usb_host_cp210x_vcp 2.2.0

在 IDF 的 Python 環境中使用下列 PowerShell 命令。$src 指向本模組的 firmware 目錄，工作目錄是 cbridge 的上層。integrate.cjs 只應套用至該固定版本的獨立 checkout。它調整 main.c 與元件註冊，於 USB 初始化前檢查 JP3，並加入 C++23 的 X1、量測及離線備份。JTAG 與 CMSIS-DAP 使用 Espressif 專案已有的兩種設定。

~~~powershell
Copy-Item "$src/serial_handler.yml" cbridge/components/serial_handler/idf_component.yml
node "$src/integrate.cjs" cbridge
if ($LASTEXITCODE) { throw 'Integration failed' }
foreach ($profile in 'jtag','swd') {
  $cfg = Get-Content "$src/sdkconfig" -Raw
  if ($profile -eq 'swd') {
    $cfg = $cfg.Replace('CONFIG_DEBUG_PROBE_IFACE_JTAG=y','# CONFIG_DEBUG_PROBE_IFACE_JTAG is not set').Replace('# CONFIG_DEBUG_PROBE_IFACE_SWD is not set','CONFIG_DEBUG_PROBE_IFACE_SWD=y')
  }
  $file = Join-Path $PWD "$profile.config"
  [IO.File]::WriteAllText($file,$cfg)
  cmake -S cbridge -B "c$profile" -G Ninja "-DSDKCONFIG:FILEPATH=$file" -DIDF_TARGET=esp32s3 -DCOMPONENTS=main
  if ($LASTEXITCODE) { throw 'Configure failed' }
  cmake --build "c$profile"
  if ($LASTEXITCODE) { throw 'Build failed' }
}
~~~

回到含 esptool 5.7.0 的主機環境，建立 probe 目錄，執行 python "$src/merge.py" . probe。工具核對最終產生的 sdkconfig.h、bootloader 及 app 校驗和與 validation hash，並逐位元核對合併後的三段。DIO 80 MHz，2 MB 分割組態。映像含建置資訊，跨時間與路徑重編譯的雜湊可能不同。

## 元件資料

參考 [WROOM-1 封裝與腳位](https://documentation.espressif.com/esp32-s3-wroom-1_wroom-1u_datasheet_en.pdf)、[ESP32-S3 硬體設計](https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32s3/pcb-layout-design.html)、[USB4085](https://gct.co/files/drawings/usb4085.pdf)、[TLV757P](https://www.ti.com/lit/ds/symlink/tlv757p.pdf)、[TXU0304](https://www.ti.com/lit/ds/symlink/txu0304.pdf)、[TPS2553](https://www.ti.com/lit/ds/symlink/tps2553.pdf)、[LM66100](https://www.ti.com/lit/ds/symlink/lm66100.pdf) 及 [W25Q64FW](https://media.digikey.com/pdf/Data%20Sheets/Winbond%20PDFs/W25Q64FW_RevN_05182017_SFPD.pdf)。
