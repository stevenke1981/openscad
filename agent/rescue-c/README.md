# Rescue C｜ESP32-S3 單板救援器

[12 頁工程圖](output/Rescue-C.pdf) · [採購表](output/purchase.csv) · [板資料](output/project.json) · [Gerber X2 與鑽孔](output/Rescue-C-fab.zip) · [兩種探針韌體與授權](output/Rescue-C-probe.zip) · [驗證](VERIFICATION.md)

U1 採 ESP32-S3-WROOM-1-N8，直接回焊在四層板上。X1 為插在同板 DIP8 孔位的 SOIC8 測試座，DS1 和 SD1 採同板 2.54 mm 排針模組。目標是小量工程驗證，尚未投板或接實機。限本人管理或經授權的開發板。存檔可能含裝置私有設定，請離線保管。

![元件配置](output/assembly.png)

## 製板與上電

- FR-4，140 × 50 × 1.6 mm。L1 訊號，L2 接地，L3 為 3.3 V，L4 訊號。四層銅箔、前後阻焊、正面錫膏、正面絲印、板框及 PTH.drl 共 10 檔。板廠需核對 0.3 mm 蓋油過孔、0.4 mm 成品孔、0.125 mm 最小環寬、四個 G85 鍍槽和內層避空。USB 主段線寬和間距各 0.19 mm，請以實際疊構複核 90 Ω 差分目標。天線伸出上緣 6 mm，避免金屬遮擋。
- 座標從元件面左下角算起，單位 mm。bom.csv 是位置表，沒有貼片旋轉資訊。TP1 量測外部 VT，TP2、TP4 接地，TP3 是探針 3.3 V，TP5 是低有效 FAULT。F1 為 0805、0.5 A 自恢復保險絲，耐壓至少 6 V。確認電容直流偏壓後的有效電容量。先核對 C4、C5 與 U2 的熱設計。
- X1 需 1:1 對應腳號的 150 mil SOIC8 測試座，DIP8 兩排相距 7.62 mm，外廓限 24 × 26 mm。不可使用重新排列 SPI 腳位的模組。DS1 限 28 × 27 mm，左至右 GND、3V3、SCL、SDA，SSD1306 128 × 64，位址 0x3C。SD1 限 26 × 18 mm，由左至右 GND、3V3、MISO、MOSI、CLK、CS，卡槽朝下。採原生 3.3 V SPI 模組。模組腳序、排針偏移、開蓋及插卡空間都須依實際採購品複核。
- 斷電拔除跳線及目標，確認電源無短路。先用限流電源檢查 U2、輸入電流和溫升。再用 USB-C 資料線接探針。禁止用 TP3 供電。外部目標自行供電且共地，無電氣隔離。切換電壓或更換晶片先斷電，勿讓任一側經訊號線倒灌。

## 操作與限制

| 工作 | 接法 |
|---|---|
| UART | J1 由上往下為 GND、BOOT、目標 RX0、目標 TX0、EN、VTREF。JP1 四列各自左右短接。M、W、JP2、JP4、JP5 都拔除。 |
| JTAG | JTAG 版韌體，JP2 四列各自左右短接。J2 為 GND、TMS、TDI、TDO、TCK、GND。傳統 ESP32 的訊號腳依序 IO14、12、15、13。確認 GPIO12 的 Flash 電壓綁定。 |
| CMSIS-DAP SWD | SWD 版韌體，JP2 只裝第 1 和第 4 列。J2.1 接 GND，J2.2 接 SWDIO，J2.5 接 SWCLK。未引出專用 SWD nRESET。 |
| X1 備份 | JP1、JP2 與 JP3 右欄 W 拔除，JP3 左欄 M 上下短接。JP4 中央與左腳短接為 1.8 V，中央與右腳為 3.3 V。接 JP5，重啟探針。 |
| X1 還原 | 先完成備份及核對雜湊，斷電後加 W，保持同一顆晶片及 JP4 選壓。W 只限制 X1 寫入。 |

J1、J2 只接 3.3 V 目標，不能用於 1.8 V 或 5 V。一次只使用一種介面。UART 的 BOOT/RX0/TX0 對應 ESP32 IO0/3/1、S3 IO0/44/43、C3 IO9/20/21。留意 C3 GPIO8 高、S3 GPIO46 低或浮接、ESP32 GPIO2 低或浮接。SW1 為目標 BOOT，SW2 是目標 EN。手動下載可按住 SW1，短按 SW2，再釋放 SW1，搭配 host/rescue.py 的 --manual。避免 1200 baud 或拖曳到 MSC 磁碟，這些路徑沒有本工具的備份保護。

J1.6 外部電壓經分壓送 ADC1，OLED 顯示 EXT MV 或 CHECK MV。這是量測提示，無法硬體隔離 J1 或 J2。JTAG、SWD 可另外接 J1.6 量測，但 JP1 保持斷開。請以電表交叉確認。

**JP4 必須依晶片規格手動選擇。** 量測電壓不能推斷未供電晶片的額定電壓。首次請先空座測量 X1 第 8 腳對第 4 腳，斷電後才裝晶片。JP5 是韌體許可，拔掉 JP4 才能切斷兩路穩壓器至座子的供電。供電只提供給 X1。U4 TPS2553 以 R19 210 kΩ 設定限流，U5、U6 產生兩種電壓，U7 LM66100 處理倒灌。上電預設關閉，只有啟動時 M 及 JP5 同時有效並通過電壓檢查才啟用 TXU0304。量測失效、移除許可或偏離範圍會停止驅動，寫入途中斷電仍可能損壞資料。

- 1.70 至 1.92 V 僅接受 EF6017，對應 1.8 V 的 W25Q64FW/JW 類型。3.15 至 3.45 V 接受 EF4016/17/18。JEDEC ID 無法辨識個體。保護狀態不會被清除。不支援 NAND、eMMC 或整機供電。
- 離線備份限 X1。插入已格式化的 FAT32 microSD，拔掉 W，按 SW5。先寫 C0001.TMP，再逐區回讀晶片及檔案，比對成功才改名 BIN。成功卸載後才顯示 SAVED C 編號。錯誤時保留現有檔案，不會格式化或自動還原。看到 SD ERROR 時保留卡片內容，重新核對。不要在主機傳輸期間同時使用 SW5。
- JTAG 與 SWD 是兩份獨立探針映像。兩者都有 UART 與 M 模式的 X1 功能。只有在新製或已備份的 U1 上安裝，拔除全部跳線與目標，按住 SW4 及短按 SW3 進入原生下載模式。以下 COM5 是範例，安裝後按 SW3。絕不可把探針映像寫到待修目標。

~~~text
python -m esptool --chip esp32s3 --port COM5 write-flash 0x0 RevC-jtag.bin
openocd -f board/esp32-bridge.cfg -c "adapter speed 500"
~~~

改用 RevC-swd.bin 後使用相符的 OpenOCD target，例如具備外接 SWD 腳位的 STM32F4 開發板。指令僅為日後台架驗證示例。

~~~text
openocd -f interface/cmsis-dap.cfg -c "transport select swd" -f target/stm32f4x.cfg -c "adapter speed 500"
~~~

## 主機控制台

使用 Python 3.12、esptool 5.7.0、pyserial 3.5。可設定行程環境變數 RESCUE_PYTHON 指向已安裝這些套件的 python.exe。先在專用空目錄測試。可用 PowerShell 7 執行 Start-Rescue.ps1 啟動離線視窗。-Mcp 會保留標準輸入輸出供代理連線。-Hardware 與 -AllowWrite 分別開放硬體與寫入權。Windows 解壓包的執行檔在 windows 內。EDA Studio 的 Hardware 選單提供離線與硬體兩個入口。

~~~text
openscad-rescue help
openscad-rescue doctor
openscad-rescue --gui
openscad-rescue backup
openscad-rescue history
openscad-rescue --gui --mcp
~~~

未開放硬體時預設使用 8192 bytes 的記憶體模擬資料。模擬還原只在該次操作生效。以下為 PowerShell 範例，COM7、COM9 及電壓應改用本機量測值。

~~~powershell
openscad-rescue ports --hardware
openscad-rescue sense '{"target":"nor","port":"COM9"}' --hardware
openscad-rescue backup '{"target":"nor","port":"COM9","volts":"1.80","directory":"save01"}' --hardware
openscad-rescue verify '{"target":"nor","port":"COM9","volts":"1.80","directory":"check01","image":"save01/original.bin"}' --hardware
openscad-rescue backup '{"target":"esp32","port":"COM7","volts":"3.30","directory":"esp01"}' --hardware
~~~

備份時讀兩次，保留 original.bin、second.bin 及 receipt.json。還原需顯式啟動 --hardware --allow-write，使用 program，完整提供 target、port、volts、directory、image、id、original、sha256 八個字串。id、original 取自當下已審核的備份收據 target 和 original。sha256 是完整待寫映像的 SHA-256 小寫十六進位。資料夾必須全新，映像限工作區內或直接子目錄下的 .bin。寫入前重新雙讀核對，寫入後整片回讀。白片、錯誤雜湊、裝置變更或保護狀態都應停止。不要把 OTA、單分割區或加密裝置備份當成通用還原檔，備份不含 eFuse。遇到存取限制就停止。

MCP 以 stdio 每行一筆 JSON-RPC。先 initialize、notifications/initialized、tools/list，再用 rescue_set、rescue_status、rescue_plan。--gui --mcp 讓同一個行程共享狀態，GUI 變更及工作回執以 notifications/message 回傳。關閉連線結束共用模式。細節見 [SKILL.md](SKILL.md)。

[重建程序](BUILD.md) · [離線驗證與尚待確認的項目](VERIFICATION.md)
