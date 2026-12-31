# Rev C 交付與驗證紀錄

Windows x64，AMD Ryzen 9 3900X，GCC 16.2、CMake 4.4.2、Qt 6、ESP-IDF 5.5.3。測試在本機隔離目錄執行，無探針、無目標板。結果不代表量產或實機驗收。

| 項目 | 結果 | 證據 |
|---|---|---|
| 佈局與連通 | PASS | 140 × 50 mm，81 位號、387 個焊盤和過孔圖形、215 條路徑，最小外層異網間隔 0.165 mm。重新建置 C++23 路由器產生相同 paths.json、板資料與製造檔。 |
| 封裝修正 | PASS | 獨立複核找到三個 SOT-23-5 的 NC 腳偏移。已修正 U2、U5、U6 並加入腳位斷言，重新佈線。 |
| CAM 子集 | PASS | board/readback.py 從 9 份 Gerber 和 Excellon 重建各層，核對含 NC 在內的 83 個網名，187 孔位含 4 鍍槽。board/regression.py 拒絕錯孔、缺焊盤及重疊本體。共用專案資料的自研檢查，無第三方 CAM 認證。 |
| 兩個韌體 | PASS | firmware/merge.py 查驗編譯產生的 sdkconfig.h、LED 腳位、主工作堆疊、JTAG / SWD 選項、bootloader 與 app 校驗和、驗證雜湊及三區段逐位元比對。第一次配置誤用了相同設定，已改用加引號的 SDKCONFIG:FILEPATH 並重建。 |
| 主機及 Qt | PASS | CTest 的 agent-qt、route、waves、host、workbench、sync 與 rescue-offline-sd、rescue-host、rescue-contract 合計 9/9。含雙讀、錯誤雜湊、拒絕舊目錄、回讀、MCP 訊息與雙向設定、Qt 預覽及錯誤復原。桌面控制台用 offscreen 執行。 |
| 寫入及離線防護 | PASS | 獨立審查後，GUI 還原確認期間拒絕調整目標，使用已確認的完整設定。C++ 模擬記憶卡測試覆蓋 W、電源未就緒、缺卡、內容不一致、保留舊檔、卸載失敗不得顯示 SAVED。 |
| 實機電氣 | NOT_RUN | 實板電壓精度、各種容差及啟動順序、短路與倒灌、電流限制、LDO 散熱、USB 訊號、ESD、EMC 未驗。 |
| 實機操作 | NOT_RUN | 未執行實際 UART、JTAG、SWD、NOR 燒錄、SD 與 OLED 試機。IDF 未產生可選的探針 ROM GDB 初始化檔，因隔離工具鏈沒有 ESP_ROM_ELF_DIR。應用程式及開機映像已編譯和查驗。 |
| 生產驗收 | NOT_RUN | 尚待板廠 DFM、阻抗、實際模組尺寸與孔位確認、裝配及台架驗收。 |

## 交付映像 SHA-256

- RevC-jtag.bin (467376 bytes) `b707122ed9bb1d3f22a4c12a0e8e6a02670ffb966639665e3d4f84f2b52bbf26`
- RevC-swd.bin (472608 bytes) `e85322c6b3a321f26437835b8959df3391b941566f12a530150a68b715fc5061`

## 操作與圖面檢查

原本須手動操作不同工具。現在可由 Hardware 選單進入控制台，在專用目錄以 demo 執行雙讀備份，用不同目錄驗證後查看歷史。CLI 或 MCP 同樣會生成兩份資料及 receipt.json。實機與寫入權以額外啟動參數分開授權。未在每台機器上驗證 Windows 高 DPI 或實體鍵盤操作。

獨立複核圖面 94/100、控制台 91/100。最後自查以配置圖、接線、12 頁 PDF、桌面初始和回執畫面、3D 縮圖為依據。構圖 5/5，主體與操作區分明。文字 4/5，小位號需原圖放大。配色 5/5，銅面和腳位可分辨。細節 4/5，已移開 JP4 的 3D 標記及調整座標尺。操作回饋 5/5，離線狀態、確認、忙碌與錯誤可區分。用途 5/5，圖表及接線能追溯至網名。加權 94/100。3D 外廓不作裝配認證。

新模組無相同舊版工作負載。Release 的 doctor 在新程序連續 5 次耗時 226、219、220、226、227 ms，中位 226 ms。獨立再生設計含路由、DRC 與檔案輸出 1 次 9416 ms。這是本機參考，未宣稱效能提升。
