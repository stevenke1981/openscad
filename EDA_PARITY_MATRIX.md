# OpenSCAD EDA Studio / Forma3D 對齊矩陣

本表以可重跑的電路、幾何及檔案行為判定進度。參考軟體只用於辨認公開功能與輸出語意。本次數值比對使用 ngspice，未對 KiCad、LTspice、Altium 或 FreeCAD 進行操作速度或數值等效認證。既有 OpenSCAD 與第三方授權、原始碼和告知義務維持原狀。

## 解除自製元件的限制

基準為 `f3b7539`，在分支 `eda/component-limits` 實作。用法見 [元件說明](agent/COMPONENT.md)。下一節描述的是這次修改前的狀態，兩節不同之處以本節為準。

| 參考能力 | 實作與測試證據 | 尚未驗收與優先順序 |
|---|---|---|
| 焊墊與孔 | PASS。custom、梯形、倒角、偏離孔心的焊墊、槽孔，以及非鍍通孔周圍的銅環，都用於 DRC、多層板、Gerber、鑽孔與讀回。[板面測試](agent/tests/boardshapes.cc) 與 [製造測試](agent/tests/fabshapes.cc) 含改動後必須失敗的案例。gerbonara 讀取 macro 與 X2 屬性，外框與獨立計算相同。 | P1。鋼網、阻焊細節與絲印不輸出。板廠 CAM NOT_RUN。kicad-cli 不能讀 Gerber，未用 KiCad 檢視。P2。每層形狀不同的 pad stack 會拒絕。 |
| KiCad 官方封裝 | PASS。KiCad 10.0.9 的 15,472 個封裝中，15,111 個可轉換。這些封裝正反兩面各做一塊板，跑完擺放、DRC、Gerber 與讀回，30,222 塊中 30,123 塊通過。底面用隨機角度。其餘為封裝內不同編號的焊墊重疊、焊墊伸入固定孔，以及測試板小於封裝。 | P1。掃描時板間距設為 0，未逐一佈線。1,944 塊的電源層會被淨空切開，改以無電源層檢查。 |
| 擺放 | PASS。[測試](agent/tests/sides.cc) 涵蓋底面、任意角度、伸出板邊、雙面碰撞與外殼開孔。`pnp.csv` 有 `Side` 欄。與 kicad-cli 的座標檔比對，底面零件的角度固定差 180°。 | P2。正反面零件之間，DRC 只比對焊墊與孔，本體穿板後較寬的部分由 `mechanical` 檢查。`precision` 仍只裝型錄封裝。 |
| 模擬模型 | PASS。元件可附 `.SUBCKT`，接受一般廠商的二極體、BJT 與 level 1 MOS 參數。[測試](agent/tests/simmodel.cc) 與 [ngspice 47 比對](agent/tests/simmodel-crosscheck.cjs) 都在容差內。未使用的參數會列出，會改變工作點的未知參數會拒絕。 | P1。VDMOS、JFET、B 電源與含檔案的 `.LIB` 會拒絕。電容固定為零偏壓值。P2。82,000 個隨機電路中約 0.32% 不收斂，會回報錯誤。 |
| 3D 外形 | PASS。由高度產生封裝、引腳與 pin 1 標記，或匯入 STEP 與 STL。`mechanical`、`copper`、`stackup`、`finish`、`assembly` 使用同一外形，DRC 與 `case` 計入外形的實際範圍與穿板深度。[測試](agent/tests/bodies.cc)。 | P1。產生的本體是方塊，彎腳連接器需匯入模型。`.wrl` 不支援。專案檔上限 900 KiB。P2。零件多的板子，CGAL 輸出 GLB 可能超過 60 秒上限。 |
| 操作入口 | PASS。瀏覽器版 Studio 可匯入元件並放到板上，由 [HTTP 端到端測試](agent/tests/studio-place.cjs) 驗證。Qt 的 Place 對話框可選板面、角度、伸出板邊、模型與 3D 外形。 | P1。實體螢幕 NOT_RUN。P2。Studio 匯入上限 1 MiB。 |

Windows 11、Release。GCC 16.2 含 Qt 與 OCCT23 為 137/137，無 Qt、無 OCCT23 為 127/127，單獨建置 electrical 為 5/5。MSVC 無 Qt、無 OCCT23 為 126/127，`agent-p0` 在同時執行其他算圖時，呼叫 OpenSCAD 超過 60 秒逾時，隨後單獨重跑該項通過。改動行以 clang-tidy 檢查，約 136 項中修正約一半，其餘判斷為誤報或風格建議，手動修改後未再重跑。Linux、macOS、Clang 建置、MSVC 搭配 Qt 或 OCCT、板廠 CAM、實體螢幕與完整 OpenSCAD 主程式重建均為 NOT_RUN。

## 自製元件放入電路專案與 PCB

基準為 `3698fd3`，在分支 `eda/custom-components` 實作。用法與限制見 [元件說明](agent/COMPONENT.md)，範例為 [place-component.json](agent/examples/place-component.json)。

| 參考能力 | 實作與測試證據 | 尚未驗收與優先順序 |
|---|---|---|
| 專案元件庫、接線與 ERC | PASS。[library](agent/electrical/library.h) 將元件文件存入專案，零件以 `component` 引用。[測試](agent/tests/custom.cc) 涵蓋多腳接線、不接腳、輸出互接、還原，以及拒絕刪除使用中的元件。 | P1。無電氣模型的零件須設 `excludeFromSim` 才能分析其餘電路，尚不能附加 SPICE 子電路。P2。ERC 只檢查未接、不接腳與輸出衝突，沒有 KiCad 的完整腳位矩陣。 |
| 任意角度的焊墊 | PASS。[pads](agent/pads/pads.h) 支援圓形、長圓、矩形與圓角矩形，用於 DRC、Gerber、鑽孔、電源層淨空、佈線器與讀回。非鍍通孔另存 `-NPTH.drl`。改動尺寸、形狀、角度或孔徑都會讓讀回失敗。gerbonara 讀取五種焊墊，外框與理論值相同。 | P1。custom、梯形、倒角焊墊與槽孔會拒絕。鋼網、阻焊細節與絲印不輸出。板廠 CAM NOT_RUN。 |
| KiCad 官方封裝上板 | PASS。KiCad 10.0.9 的 15,472 個封裝中，14,397 個可轉換並產生板面，1,075 個拒絕並說明原因。[檔案測試](agent/tests/component-files.cjs) 將官方 NE555D 與 SOIC-8 放入分壓板，自動佈線後輸出製造檔。 | P1。板面掃描未逐一佈線或輸出 Gerber。P2。僅能放在頂面，旋轉以 90° 為單位，超出板邊的元件會拒絕。 |
| 操作入口 | PASS。`eda` 與 `live` 的 `place` 一次處理元件、零件、接線、位置與走線，套用後為一個版本。Qt 的 [Place 對話框](agent/qt/component_place.h) 由 [事件測試](agent/tests/qt_component.cc) 驗證。瀏覽器版 Studio 可顯示、改值與新增專案內的元件。 | P1。實體螢幕 NOT_RUN。P2。瀏覽器版不能匯入新元件。 |
| 外殼與 3D | PASS。以封裝的 courtyard 與輸入高度產生方塊，用於預覽與外殼檢查。 | P1。無實際 3D 外形，`mechanical` 拒絕含自製元件的板子。`copper`、`stackup`、`finish`、`zones`、`dfm`、`boardem` 僅接受圓形焊墊。 |

Windows 11、GCC 16.2、Release。含 Qt 與 OCCT23 為 126/126，無 Qt、無 OCCT23 為 116/116，單獨建置 electrical 為 4/4。兩套完整測試同時執行時，`agent-qt-workbench` 曾因負載逾時，單獨重跑整套後通過。P4 Rev B 命令的執行時間與基準 `ff30c4f` 相同，約 1.06 秒。暫時移除繞孔、封裝 Y 軸轉換、ERC 與缺模型檢查後，新測試都會失敗。新增與修改的 C++ 行以 clang-tidy 檢查為零警告。Linux、macOS、MSVC 與完整 OpenSCAD 主程式重建均為 NOT_RUN。

## 純電氣 target 與 KiCad 元件編輯器

基準為 `ff30c4f`，在獨立分支 `eda/electrical-kicad` 實作。[OpenSCAD::Electrical](agent/electrical/electrical.h) 沿用 `OpenSCAD::EDA` 的 JSON 要求與 `openscad.eda/1` 專案格式，可用 `cmake -S agent/electrical` 單獨建置，不需 PCB、幾何、Qt 或外部程序。

P1 分壓案例為 5 V 與兩顆 1 kΩ。同一份 [eda-create.json](agent/examples/eda-create.json) 交給三個求解器，由 [交叉比對](agent/tests/electrical-crosscheck.cjs) 逐點核對所有節點電壓與電源電流。每項差異都須小於 1e−9，最後一點另與解析值核對。

| 分析 | 點數 | V(mid) | 與 ngspice 47 的最大差 | 與 Forma3D CLI 的最大差 | 狀態 |
|---|---:|---:|---|---|---|
| 工作點 | 1 | 2.5 V | 0 V、0 A | 0 V、0 A | PASS |
| R2 改為 2 kΩ | 1 | 3.3333333333 V | 4.44e−16 V、0 A | 4.44e−16 V、0 A | PASS |
| DC 0 至 5 V，每步 0.1 V | 51 | 2.5 V | 2.22e−15 V、1.30e−18 A | 0 V、0 A | PASS |
| AC 10 至 1000 Hz，線性，1 V | 100 | 0.5 V | 0 V、0 A | 0 V、6.12e−20 A | PASS |
| 反證：R2 誤差 1% | 1 | 非比對項 | 差 12.438 mV，能察覺 | 差 12.438 mV，能察覺 | PASS |

線性電阻網路只證明接線、單位、符號與掃描格點一致，不能推論電容、電感、非線性元件或暫態的準確度。

| 參考能力 | 實作與測試證據 | 尚未驗收與優先順序 |
|---|---|---|
| 純電氣 C++23 target | PASS。[介面測試](agent/tests/electrical.cc) 涵蓋建立、預覽、套用、還原、重做、原理圖、網表、求解、CSV 與波形。單獨建置 3/3。含電路板的專案可讀取與分析，回報 `boardChecked: false`，並拒絕修改。 | P1。RLC 與暫態的三方比對、C ABI 與版本相容承諾 NOT_RUN。 |
| KiCad 符號與封裝檔 | PASS。[讀寫](agent/component/component.h) `.kicad_sym` 與 `.kicad_mod`，未支援的內容以原文保留。KiCad 10.0.9 附帶的 10,597 個符號與 15,472 個封裝讀入、寫出再讀入，資料相同。67 個封裝的空白 tags 欄位會省略。10 個符號可讀取，但因重複或空白腳號而無法匯出。 | P1。使用 `extends` 的 12,340 個衍生符號拒絕匯入，需改開母符號。P2。KiCad 5 以前的格式不支援。 |
| KiCad 實際開檔 | PASS。[測試](agent/tests/component-files.cjs) 用 kicad-cli 10.0.9 讀取並重存兩種範本、官方庫的 11 個符號與 6 個封裝，以及手寫的 KiCad 6／7 格式舊檔，再比對內容。兩種範本另輸出非空 SVG。 | P1。KiCad 8 與 9 開檔 NOT_RUN，僅查閱公開原始碼的部分語法。KiCad 圖形介面開檔 NOT_RUN。 |
| 元件編輯畫面 | PASS。Qt 的 Component 分頁可編輯符號與封裝。[事件測試](agent/tests/qt_component.cc) 以滑鼠與鍵盤放置、移動、旋轉、復原，並驗證屬性表、多單元、存檔衝突、關閉前詢問及 640 × 420 視窗。以離屏視窗檢視亮色與暗色畫面。 | P1。實體螢幕、原生檔案對話框與高 DPI NOT_RUN。P2。圖形沒有拖曳控制點，自訂焊盤僅顯示錨點，Bézier 保留但不顯示，也不能新增自訂欄位。 |
| CLI、MCP 與專案整合 | PASS。`component` 提供 template、check、export、import，CLI 與 MCP 輸出檔逐位元組相同。已有檔案不覆寫。 | P2。3D 模型編輯與供應商同步尚未實作。 |

Windows 11、GCC 16.2、Release。含 Qt 與 OCCT23 為 125/125，無 Qt、無 OCCT23 為 115/115，基準 `ff30c4f` 為 118/118。基準首輪有 8 項因執行環境的 PATH 與 Python 設定失敗，修正設定後單獨重跑通過。新增的 C++ 檔以 clang-tidy 23.1.7 檢查為零警告。Linux、macOS、MSVC、`EXPERIMENTAL=OFF` 與完整 OpenSCAD 主程式重建均為 NOT_RUN。

獨立唯讀審查提出 10 項。9 項已修正，行為修正的測試在修正前的程式上會失敗。1 項查閱 KiCad 8 原始碼後確認不成立。

## Rescue C 單板硬體救援器

| 項目 | 目前實作與證據 | 尚待驗證 |
|---|---|---|
| 電壓、供電、電平轉換及測試座 | [四層 PCB、原理圖、BOM](agent/rescue-c/output/Rescue-C.pdf) 與 [Gerber 回讀](agent/rescue-c/board/readback.py)，X1 支援 1.8 V 與 3.3 V，J1、J2 限 3.3 V | P0 實際電壓、限流、倒灌、機構、熱與 USB 訊號 |
| JTAG、SWD、備份 | [兩種探針韌體](agent/rescue-c/output/Rescue-C-probe.zip)，C++23 測試涵蓋 SD 操作和失敗路徑 | P0 目標板、OLED、記憶卡及實機寫入回讀 |
| 操作入口 | [Qt、CLI、MCP、Skills](agent/rescue-c/README.md) 及 [實測記錄](agent/rescue-c/VERIFICATION.md)，獨立 openscad-rescue | P1 人工試機、量產驗收與擴充支援清單 |

## 1.15.0 原生 USB-C 四層電源板 P4 Rev B

基準為 `87e1b3864f1e06ff89a2f37ef6bf9319a069049d`，重跑 113/113。[Rev B 操作、資料表與限制](agent/POWERBOARD.md) 及 [JSON](agent/examples/powerboard-b.json) 使用同一個 `powerboard` 入口。省略 revision 保留 Rev A。OpenSCAD 主程式仍為 C++17，模組使用 C++23。

| 參考能力 | 實作與測試證據 | 尚未驗收與優先順序 |
|---|---|---|
| USB-C 與保護電路 | PASS。[原生插座與網表](agent/powerboard/input.cc) 依 Kycon 六腳垂直式圖面，兩條 CC 各接 5.1 kΩ，MF-R025、1N5817 與 P6KE6.8A 分別接入保險絲、反向阻隔與 TVS 支路。[接腳與異常測試](agent/tests/powerboard.cc) 驗證雙向插入的兩組電源腳、極性、網路及不合法參數。 | P0。僅 5 V 受電，無 PD。過流跳脫曲線、反向漏電、插拔、浪湧與 ESD 實測 NOT_RUN。TVS 額定脈衝箝位高於 U1 耐壓。 |
| 全板、覆銅與板廠資料 | PASS。80 × 36 × 1 mm，26 條外層線，DRC 未接 0，8057 次 DFM 檢查。[佈線](agent/powerboard/powerboard.cc) 計入長圓形外殼銅箔。L2 接地 2260.98 mm² 和 9 處熱焊盤，L3 電源 2257.42 mm² 和 5 處。26 個鍍通圓孔、8 個 [G85 電鍍槽](agent/powerboard/slots.cc) 與 4 個非鍍通孔。 | P0。端子焊盤改為 Ø1 mm，最小名義環寬 0.10 mm。需確認板廠能力、焊錫填充、板厚與剛性。 |
| 獨立 CAM 回讀 | PASS。[獨立解析器](agent/powerboard/audit.cc) 不使用原有 CAM 讀取器或 Gerber 寫入器。另由 [重建程式](agent/examples/build-power.cjs) 把十份檔案從磁碟讀回。比對層別、極性、焊盤、走線、機殼焊腳間距、覆銅面積與熱連接、孔位及槽長寬。篡改銅層、阻焊、鑽孔、刪除板框均遭拒。 | P0。限本機 P4 X2 與 G85 格式。含原檔一致性檢查，絲印僅測非空與內容一致。外部板廠 CAM 和實體打樣 NOT_RUN。 |
| 電源、暫態與熱 | PASS。[原生模型](agent/powerboard/protection.cc) 與 [ngspice 獨立積分](agent/examples/revb-spice.cjs) 比較峰值、負載最低和穩態，30231 筆，三項最大差約 28.13 µV。5 V、1 kΩ、1 ms 切入 50 mA，啟動峰值 3.4325 V，切換最低 3.2754 V，穩態 3.2923 V。25 °C 下 U1 68.38 mW，預估升溫 6.29 °C。 | P0。3 µs 迴路及 30 s 熱時間常數為假設，TO-92 θJA 92 °C/W。廠商動態模型、實際溫升與長時間穩定性 NOT_RUN。 |
| OCCT23 與公差 | PASS。[參數實體](agent/powerboard/assembly.cc) STEP 回讀 72 個實體，含板材、端子與外殼。105 組元件配對、插頭量規和外殼，採 0.35 mm 相對公差時殼體剩 0.65 mm，C1/C2 剩 0.23 mm。12 mm 低蓋或 0.85 mm 公差均阻止輸出。 | P0。尺寸化幾何保留簡化。插座腳槽模型扣 0.05 mm 偏移僅餘 0.032 mm。外購件全尺寸實測、固定件、插拔力與密封 NOT_RUN。 |
| Qt、CLI、雙向 MCP | PASS。[Qt 測試](agent/tests/qt_workbench.cc) 切換 Rev B、預覽曲線、單獨輸出 STEP、拒絕干涉。兩種離屏視窗 1024 × 680 和 640 × 420。[跨介面測試](agent/tests/studio-transport.cjs) 83 工具，有 OCCT 92 請求、18 通知，無 OCCT 85 請求、11 通知。[Skill](agent/skills/openscad-validation/SKILL.md)、help、doctor 已更新。 | P1。窄視窗圖內字偏小。完整 OpenSCAD 主視窗重建與實體螢幕測試 NOT_RUN。 |

Windows 11、Ryzen 9 3900X、GCC 16.2、Qt 6.12.1、OCCT23，Release 115/115，無 GUI 的 C++ deterministic gate 109/109。最後調整裝配圖標籤後重跑 JavaScript check 與無 GUI 板級測試 5/5。安裝版重建 26 份設計檔，只有 STEP 標頭的產生時間不同。完整封裝 33 份與製造包 10 份解壓並逐檔比對。獨立複查視覺 97/100。

同一 Rev B 輸入以兩版 Release CLI 交替執行，各預熱 1 次後各取 5 個樣本，要求 OCCT，不輸出 STEP。加入包圍盒距離下限篩選前後，預覽中位時間 3417 → 700 ms，含製造資料 3644 → 925 ms，兩組結果各自逐位元組相同。[既有串流](agent/tests/stream-alternating.cjs) 各 20 組、每組 36 幀，1／4／9／33 組輸入的中位時間由 2.238／2.157／2.195／11.677 ms 變為 2.190／2.201／2.188／11.475 ms，未見一致加速。

## 1.14.0 四層 USB-C 電源板 P4 Rev A

基準為 fork 的 `dc5ab9fe2aeafa0d2ff09e39fc2ab3f73e074352`，本機先重跑 110/110。以 [P4 操作與裝配](agent/POWERBOARD.md) 的單一 [JSON](agent/examples/powerboard.json) 驅動 C++23 [powerboard](agent/powerboard/powerboard.cc)，主程式維持 C++17。下列 PASS 限數位原型。廠商型號、方向與接腳參考 [Adafruit 4090](https://www.adafruit.com/product/4090) 及 [MCP1700](https://ww1.microchip.com/downloads/en/DeviceDoc/MCP1700-Data-Sheet-20001826F.pdf)。

| 參考能力 | 本版實作及實測證據 | 缺口與優先順序 |
|---|---|---|
| 元件庫、裝配與網表 | PASS。[料件與腳位](agent/powerboard/library.cc) 重用 catalog、AXIAL_10、HEADER_2，加入 USB-C 模組、成形 TO-92、兩顆 2.2 µF、紅色 LED 與 TP1–TP3。七個裝配位，24 個鍍通孔。輸出 BOM、位置與接腳表。 | P0。僅 5 V 受電。無 PD、資料線、獨立保險絲、TVS 或防倒灌。採購及實體尺寸核對 NOT_RUN。 |
| 佈線、規則與電源層 | PASS。[測試](agent/tests/powerboard.cc) 與 [覆銅](agent/powerboard/fabrication.cc)。56 × 36 mm，線寬 0.45 mm、間距規則 0.22 mm，globalroute 產生 14 條外層走線，修整後重跑 wholeboard，未接 0。L2 GND 1538.74 mm²、7 處熱焊盤，L3 3.3 V 1536.44 mm²、5 處。4 個 Ø3.2 mm 非鍍通孔周圍保留半徑 3.5 mm 禁銅區。 | P1。固定板框、零件位置與接線次序，未評估其他封裝、承載電流及製程容差。 |
| DC 與交叉驗證 | PASS。[MNA 等效模型](agent/powerboard/simulation.cc) 與 agent-power-spice。5 V、50 mA 外部負載、1 kΩ，輸出 3.292291 V，LED 1.392291 mA，LDO 損耗 87.77 mW。ngspice 同方程誤差小於 1e−8 V 及 1e−9 A。4.75、5.25 V 各驗 0、80 mA。 | P0。假設通過元件固定壓降、0.15 Ω 輸出電阻、1.9 V LED。實際穩壓、啟動、暫態、熱設計與硬體量測 NOT_RUN。 |
| X2、Excellon 與 CAM | PASS。[重建程式](agent/examples/build-power.cjs) 讀回 4 銅、2 阻焊、1 絲印、1 板框和分開的 PTH、NPTH，檢查內層異網隔離、同網接觸、線段、阻焊極性及孔位。4434 次 DFM 檢查。安裝版重建 21 份檔案逐一相同。 | P0。使用內建 CAM 回讀。板廠或第三方 CAM、實物打樣與 USB 符合性 NOT_RUN。 |
| 機電整合 | PASS。[OCCT23](agent/powerboard/enclosure.cc) 以 28 孔板體、元件包絡和開槽殼體檢查最短距離。14 mm 蓋高淨距最小 1 mm，6 mm 觸發衝突且不產生製造檔。以 [OpenSCAD](agent/examples/power-views.cjs) 檢視裝配及開殼。 | P0。尚無線材、支撐柱、螺帽、焊點與插拔空間公差。精確外購件 STEP 未驗證。 |
| Qt、雙向 MCP 與 CLI | PASS。[工作台](agent/tests/qt_workbench.cc) 離屏測試鍵盤預覽、JSON 匯出、衝突拒絕，檢視 1024×680、640×420。[傳輸](agent/tests/studio-transport.cjs) 83 工具，有 OCCT 時 90 請求與 17 通知，無 OCCT 時 83 請求與 10 通知。help、doctor、[Skill](agent/skills/openscad-validation/SKILL.md) 與安裝範例同步。 | P1。工作台匯出整份 JSON，拆檔使用重建程式。完整 OpenSCAD 主視窗重建與實體螢幕測試 NOT_RUN。 |

Windows 11、Ryzen 9 3900X、GCC 16.2 Release、Qt 6.12.1、OCCT23 通過 113/113。[相同 CLI 串流負載](agent/tests/stream-alternating.cjs) 每組 36 次請求、20 個樣本，1、4、9、33 組輸入的中位毫秒分別從 2.316、2.106、2.231、11.556 變為 2.186、2.150、2.080、11.641。所有回覆一致，未觀察到一致加速。新工具啟動獨立程序、要求 OCCT、各預熱一次後測五次，預覽與含製造資料的中位時間為 418、895 ms，各組輸出逐位元組一致。 無 GUI 的 C++ deterministic gate 為 107/107，JavaScript check 通過。獨立審查複查兩種視窗與圖面為 97/100，窄視窗圖內文字偏小。

## 1.13.0 實作板、場解、拆線重布與連續間隙

以 fork 的 `a67ba2d7b95e95c56fca0eb92f706eac8200336d` 為基準，Release 重跑 105/105。C++23 模組位於 agent，OpenSCAD 主程式保留 C++17。下表的 PASS 僅指實測範圍。完整 BSIM、工業級 HDI、完整 CAM 與完整 GD&T 尚未達標。

| 參考能力 | 本版實作及實測證據 | 缺口與優先順序 |
|---|---|---|
| 從電路設計到製造資料 | PASS。[RC-01 操作](agent/FILTER.md) 與 [產板程式](agent/examples/build-filter.cjs) 以同一份腳位網路驅動 32 × 18 mm 雙層板與電路。1 kΩ、100 nF，解析解與 MNA 截止點為 1591.54943 Hz、−3.01030 dB、−45°。ngspice 47 的 81 點複數傳遞函數最大絕對誤差 2.38×10⁻¹⁶ 以下。100 項內部 DFM 檢查、6 層 X2 回讀與 8 鑽孔比對通過。20 次各 19 個輸出檔一致。 | P0。只驗證理想無負載單一拓撲。獨立 CAM、實料尺寸、實際製板與量測 NOT_RUN。 |
| BSIM3/4 與 PDK | PASS。[四端測試](agent/tests/bsimdc.cc) 驗證 GIDLMOD=1 的簡化 GIDL/GISL、鏡像 PMOS 電流極性與 KCL。5 V NMOS 合成卡與 ngspice 的漏電增量各約 4.19801 mA。本機另以 −5 V PMOS 核對合成卡，原生增量 −4.198008 mA，ngspice −4.198015 mA。[選模測試](agent/tests/foundry.cc) 驗證漏電參數 L/W/P 分箱。 | P0。完整模型、噪聲、NQS 及完整閘極漏電仍缺。真實廠商 PDK 驗證 BLOCKED，沒有授權測試資料。 |
| 三維 GPU FEM | PASS。[OpenCL](agent/gpufem/gpufem.cc) 保留複數 CSR 與 BiCGSTAB 迭代向量，CPU 控制迭代並重算殘差。[測試](agent/tests/sparsefem.cc) 以相同容差比較 CPU/GPU，小案例峰值相對差 1.66×10⁻¹¹。 | P0。GPU 內積仍為序列歸約，逐次讀回純量。範例小網格 GPU 比 CPU 慢，大型網格未驗收。 |
| FDTD 吸收邊界 | PASS。[CPML](agent/cpml/cpml.cc) 在 CPU 與 OpenCL 使用 12 個卷積歷史項，初始場和歷史明確清零。[測試](agent/tests/gpufdtd.cc) 比較 PEC 能量、探針及無效參數。 | P1。斜入射、寬頻與材料介面尚無獨立反射率驗證。 |
| 多 GPU 分區 | PASS。[partition](agent/partition/partition.cc) 對同一靜電位網格做 Z 向分區、主機交換邊界。[測試](agent/tests/partition.cc) 比對 CPU 單區與多區、單張實體 GPU，含未收斂情況。 | P0。實體多卡 BLOCKED，僅一張 RTX 3060。每次迭代仍回讀分區。FEM 與 FDTD 跨卡分割未實作。 |
| 整板連線、拆線重布 | PASS。[wholeboard](agent/wholeboard/wholeboard.cc) 合併同網銅箔，推導待連接焊盤群，依指定 ID 拆線、鎖定、重布並重驗導通及 DRC。[失敗測例](agent/tests/wholeboard.cc) 還原原板。RC-01 拆 track_IN 且保留 OUT 和 GND，三網各一個連通分量。 | P0。每次最多 64 條推導連線。未完成自動選擇拆線對象、大型 HDI 收斂與量產板基準。預覽不會自行改寫專案。 |
| Gerber X2 CAM | PASS。[讀取器](agent/cam/cam.cc) 支援 mm 4.6、G75 雙向圓弧、C/R/O 光圈、極性及屬性。[回歸](agent/tests/cam.cc) 覆蓋屬性差異、錯誤半徑和不完整分隔符。參考 [Ucamco 規格](https://www.ucamco.com/files/downloads/file_en/456/gerber-layer-format-specification-revision-2024-05_en.pdf)。 | P0。圓弧折線近似。巨集、步進重複、完整極性布林合成和獨立製造 CAM 尚缺。 |
| OCCT23 運動碰撞與公差 | PASS。[motion](agent/motion/motion.cc) 以位移上界及二分遞迴檢查 OCCT 精確距離與交集體積。[測例](agent/tests/motion.cc) 包含兩端安全但中間碰撞、深度耗盡時拒絕輸出與 STEP 回讀。[公差鏈](agent/tolerance/tolerance.cc) 合計雙邊、幾何和位置度半徑。 | P0。採單一剛體及 Euler 線性插值，僅支援最壞情況純量公差。多體、基準系、材料條件及精確首次接觸時刻尚缺。 |
| Qt、CLI、雙向 MCP | PASS。[操作及限制](agent/VALIDATION.md)、[Skill](agent/skills/openscad-validation/SKILL.md)、help 與 doctor。Qt 離屏測試含鍵盤預覽、窄視窗、錯誤與過期修訂。安裝版 82 工具、87 跨介面請求、16 通知，含 STEP。無 OCCT 版本 80 請求、9 通知。 | P1。新工具提供預覽與 JSON，事件由既有專案提交觸發。未驗證所有主視窗平台及深色外觀。 |

Windows x64、Ryzen 9 3900X、RTX 3060、GCC 16.2、Qt 6.12.1。Release Qt + OCCT23 CTest 110/110，無 GUI CTest 104/104。C++ deterministic full gate 與 JavaScript check 通過。38 個變更的 C++ 編譯單元經 clang-tidy 無診斷，beautify --check 使用 clang-format 23.1.7，未測 CI 的 22.1.8。以 [交錯測試](agent/tests/stream-alternating.cjs) 對照 1.12 和本版，長駐 stream 每組 36 幀，交錯執行各 20 次並逐筆核對結果。快取由 8 筆增為 32 筆，總量仍限 8 MiB。1、4、9、33 種輸入的中位耗時依序為 2.124→2.104、2.083→2.158、11.766→2.108、11.168→11.387 ms。9 種輸入的 P95 由 12.667 降為 2.467 ms，其他工作集沒有一致加速。

以 examples/sparsefem.json 與 examples/gpufdtd.json 各啟動一次暖身，再交錯測量 CPU 與 OpenCL 各 5 次，含程序啟動的中位時間。三頻 FEM 為 264.6 / 3288.4 ms，CPML FDTD 為 757.3 / 259.7 ms。兩者採樣最大絕對差除以 CPU 峰值分別為 1.99×10⁻⁹ 與 2.89×10⁻¹²。

## 1.12.0 製程分箱、GPU 場解、HDI 佈線、CAM 與運動公差

從 fork 的 `86c37982c54cdfc9a5ca7bf6fa2b959169d7b120` 重新建置基準並跑過 101/101。新增模組在 C++23 的 agent 目錄，保留 OpenSCAD 主程式的 C++17 設定。[操作說明](agent/VALIDATION.md) 和 [Skill](agent/skills/openscad-validation/SKILL.md) 列出輸入、結果判讀與邊界。PASS 僅涵蓋表內實測案例。

| 參考能力 | 實作與驗證 | 尚缺項目與優先順序 |
|---|---|---|
| ngspice BSIM3/4、四端電流 | PASS。[bsimphysics](agent/bsimphysics/bsimphysics.cc) 擴充短通道與窄寬閾值、溫度相依接面電流、非線性耗盡電荷與簡化閘極至基體漏電。[測試](agent/tests/bsimdc.cc) 驗證 PMOS 大小寫、電流與電荷守恆、電容矩陣。合成 NMOS 49 / PMOS 54 對 ngspice 47 的掃描最大電流差分別為 329.813 / 243.883 µA，正向接面最大差分別為 1.392 / 1.660 pA。 | P0。通道仍簡化。完整原生 BSIM3/4、GIDL、NQS、雜訊及完整閘極漏電未完成。NOT_RUN 實廠偏壓與 AC 電容資料比對。 |
| 廠商 PDK 與幾何分箱 | PASS。[foundry 測試](agent/tests/foundry.cc) 涵蓋虛擬 include、巢狀 lib、縮排續行、單位與不支援欄位。[pdkdeck](agent/pdkdeck/pdkdeck.cc) 在選中模型後計算支援的 L/W/P 係數。[BSIM4 手冊](https://www.simetrix.co.uk/supplementary/Docs/BSIM4/BSIM4_Manual.pdf#page=179) 中 BINUNIT 控制分箱係數尺度，幾何上下限仍按 SI 和 SPICE 後綴解析。 | P0。BLOCKED 未取得授權廠商 deck 和黃金資料。複雜幾何修正、完整方言與製程統計未涵蓋。 |
| GPU 三維 FEM | PASS。[sparsefem 測試](agent/tests/sparsefem.cc) 驗證場切片、殘差與拒絕未收斂結果。CPU 組裝 Nédélec 四面體和控制 BiCGSTAB，[OpenCL](agent/gpufem/gpufem.cc) 計算複數 CSR 矩陣向量乘積。909 邊、600 四面體測例殘差 9.7982×10⁻⁹，小案例 GPU 峰值相對差 5.81×10⁻⁹。 | P1。求解迴圈仍往返主機記憶體，大網格收斂、FEM 開放邊界和全 GPU 常駐求解未驗證。 |
| FDTD 吸收邊界 | PASS。[gradedLoss](agent/absorber/absorber.cc) 在外壁前加入分級電導率。[測試](agent/tests/gpufdtd.cc) 比較 CPU 和 OpenCL 時序，24³、2,000 步的 CPU 脈衝案例末端能量低於 PEC 的 70%，晚期探針峰值低於 98%。 | P1。尚無 CPML、寬頻反射上界或斜入射校正。targetReflection 是輸入設計值。 |
| 多 GPU | PASS。[測試](agent/tests/multigpu.cc) 以注入的雙裝置驗證並行、順序、部分失敗與無卡退回。單張實體 RTX 3060 執行兩種求解器。 | P1。BLOCKED 主機只有一張 GPU。未證實多卡加速，僅分派獨立工作，未做單一網格分割。 |
| HDI 全域佈線 | PASS。[globalroute](agent/globalroute/globalroute.cc) 以分層空間索引搜尋障礙物，重排重布時以擁塞引導候選，以輸出線長與換層成本評比。[測試](agent/tests/globalroute.cc) 覆蓋跨層、預算不足、64 條平行線無額外過孔、偏離格點端點成本。 | P0。單批最多 64 條連線、100,000 個三維格點、4 輪搜尋。固定既有銅箔，未達工業級整板重布與量產認證。 |
| 大型 BGA | PASS。[32×32 測試](agent/tests/bga.cc) 產生 1,024 個焊盤、1,024 條 dogbone 與 2,048 個相鄰層微孔，通過最終多層 DRC。[容量測試](agent/tests/multilayer.cc) 覆蓋原 1,024 銅形狀上限和新 8,192 上限。 | P0。限局部 L1–L2–L3 疊孔逃線。1,024 腳完整扇出至目標端與真實板廠疊孔限制 NOT_RUN。 |
| Gerber X2 CAM | PASS。[cam 測試](agent/tests/cam.cc) 回讀銅、阻焊、錫膏、絲印、板框五種輸出，拒絕幾何、網路或腳位不符和不完整指令。可指定第二份 Gerber 逐物件比較。 | P0。限 [Gerber](https://www.ucamco.com/en/gerber) 的 X2 輸出子集，僅線性路徑、圓光圈與區域等。外部 CAM 互認、光圈巨集、任意圓弧及等價圖形正規化 NOT_RUN。 |
| OCCT23 裝配公差與運動 | PASS。[motion 測試](agent/tests/motion.cc) 驗證碰撞交集體積、保守間距、無後端狀態及安全末姿 STEP 回讀。安裝版範例 9 個姿態最小間距 1.31 mm。 | P0。只驗證平移與歐拉角取樣，continuousMotionProven 固定為 false。未做連續掃掠碰撞或完整 GD&T 公差鏈。 |

### 驗證環境與效能

Windows x64，Ryzen 9 3900X，RTX 3060 12 GB，WinLibs GCC 16.2，Qt 6.12.1，Release。以下時間皆為毫秒，僅能比較同一列的案例。

| 量測項目 | 基準 p50 | 1.12 p50 | 判讀 |
|---|---:|---:|---|
| stream，重複 1 組 | 2.713 | 2.688 | p95 從 3.126 增至 3.574。 |
| stream，交替 4 組 | 12.515 | 2.226 | p95 從 13.592 降至 2.790。 |
| stream，交替 9 組 | 12.418 | 12.805 | 超出快取容量，p50 增加約 3.1%，p95 約 13.82。 |
| gpufdtd 範例，96×48×24、120 步 | CPU 379.47 | OpenCL 271.61 | 兩者均為 1.12。最大探針波形差除以 CPU 峰值為 2.39×10⁻¹²。 |
| sparsefem 範例，5×5×4、3 個頻點 | CPU 258.18 | OpenCL 1086.01 | 兩者均為 1.12。小網格 GPU 較慢，最大場峰差除以 CPU 峰值為 5.58×10⁻¹⁰。 |

[stream 測速](agent/tests/stream-alternating.cjs) 比較 1.11 和 1.12 的常駐 CLI，每種先暖機，再交錯量測各 20 次，每次 36 個 compact 請求，逐筆斷言結果相等。只重用成功的純記憶體請求，採 8 筆、合計 8 MiB 上限。場解以範例分別指定 cpu 或 opencl，移除 deviceIndex，先暖機，再交替順序各跑 5 次，計入每次啟動 CLI 與 OpenCL 初始化。

| 驗證對象 | 觀察結果 |
|---|---|
| 建置與診斷 | PASS。Qt + OCCT23 Release CTest 105/105。關閉兩者的 C++ deterministic gate 99/99。兩組有重疊，不合併計數。初次 gate 期間修正路徑成本導致 UNKNOWN，固定原始碼後已重跑。JavaScript check、beautify --check、異動 C++ 來源 clang-tidy 通過，當地 clang-format 23.1.7 與 CI 22.1.8 版本不同。 |
| Qt 與專案同步 | PASS。Qt 離屏工作台、C++17 host 載入模組、鍵盤操作、拒絕過期寫入及取消訂閱。初版與最終畫面經檢視，調大 BGA 範例佔板比例。沿用現有 OpenSCAD 主程式匯出 assembly.csg 成功。NOT_RUN 本輪完整桌面主視窗互動、不同桌面佈景。 |
| 安裝版 CLI、MCP、Skills | PASS。help 79 工具，doctor 要求繪圖與模擬時成功。啟用 STEP 的 [跨通道測試](agent/tests/studio-transport.cjs) 84 個請求、16 次通知。無 STEP 版 77 個請求、9 次通知。安裝範例與 Skill 可讀。 |

## 1.11.0 三維場解、四端電流、HDI、Gerber X2 與機電裝配

基準為 fork 的 `d1b817790314a549596cabe6329bfab6a0762e15`，改版前重跑 92/92。C++23 模組置於 agent，保留 OpenSCAD 主程式的 C++17 設定。操作與輸入限制見 [使用說明](agent/FABRICATION.md) 和 [Skill](agent/skills/openscad-production/SKILL.md)。表中 PASS 指下列具體案例。完整商用等效性仍待驗證。

| 參考能力 | 實作與證據 | 驗證狀態、缺口及優先順序 |
|---|---|---|
| BSIM3 / BSIM4 原生數值 | `bsimdc` 增加短窄通道修正、溫度相關接面電流、電荷、電容矩陣與選用閘極漏電。compact 組裝四端 KCL 和 Jacobian。agent-bsimdc、agent-compact 與 agent-production 驗證 KCL、電荷、正負極性、側壁參數和模型串接。 | PASS 指定案例。ngspice 47 的合成 N/P 通道掃描最大絕對差為 329.813 / 243.883 µA，接面掃描為 1.39223 / 1.66002 pA。完整方程、噪聲、NQS、GIDL 及全偏壓精度 NOT_RUN，P0。 |
| 廠商 PDK | `foundry` 解析虛擬目錄、.include、.lib、.param、幾何分箱與固定 seed 參數變動。agent-foundry 驗證缺檔、循環、越界、未知參數和重跑。agent-production 將選取結果送入原生 DC 與 MNA。 | PASS 合成模型庫。未提供授權廠商套件及其 golden data，實際 PDK 驗收 BLOCKED。專有指令、加密模型及統計相關性尚缺，P0。 |
| 3D FEM | `sparsefem` 以複數稀疏邊元素、Jacobi 預條件 BiCGSTAB、顯式殘差檢查求解。agent-sparsefem 比對小網格、零激勵、PEC、迭代失敗與恢復。範例改 mesh 為 [12,10,7]、conductivity 1 S/m、空 boxes、5.9 GHz、tolerance 1e-7、maxIterations 1450。 | PASS 5,040 四面體、6,731 邊，1,092 次、殘差 9.95e-8。另 [10,10,8] 在相同預算為 1,262 次、殘差 8.53e-8。僅 CPU、矩形 PEC 腔體。更大網格與 GPU FEM NOT_RUN，P1。 |
| 3D FDTD / GPU | `gpufdtd` 在 Windows 由 OpenCL 執行 H、E 與探針核心。agent-gpufdtd 逐點比對 CPU 波形、DFT 及場切片。boardem 可自 PCB 建立兩種新求解器的材料網格。 | PASS RTX 3060，範例改 160×128×96、200 步、opencl，共 393,216,000 格步。上限 200 萬格、10 億格步。吸收邊界、多 GPU 及跨平台 OpenCL NOT_RUN，P1。 |
| HDI 全域規劃 | `globalroute` 使用分層 A*、重排與有限次拆線重算，對完整候選走線做多層 DRC。agent-globalroute 驗證三個連線、端點層、不同候選、盲埋孔、預算耗盡和錯誤復原。 | PASS 小型板。需顯式指定接腳配對。大批量實板、任意疊孔規格與全域最優性 NOT_RUN，P1。 |
| Gerber X2 與製造可行性 | `x2` 輸出銅、阻焊、錫膏、絲印或外框，標註檔案、光圈及物件屬性。`dfm` 檢查線寬、間距、板邊、孔、環寬、深徑比、阻焊橋與絲印。agent-x2、agent-dfm、agent-production 與 studio-transport.cjs 回讀座標及驗證拒絕寫檔。 | PASS 子集。圓形焊盤、矩形板框，孔深採等距銅層估算。獨立 CAM 驗證及實際板廠能力簽核 NOT_RUN，P0。 |
| OCCT23 精確裝配 | `ecadfit` 以製程後板件 STEP 及位姿轉換後的 STEP / 方塊零件做實體交集。agent-ecadfit 驗證板件對零件、零件間干涉、匯入、STEP 回讀及無後端拒絕。 | PASS 指定幾何。方塊僅為包絡近似。配合公差、運動干涉與實體零件尺寸校驗 NOT_RUN，P1。 |
| Agent 介面 | CLI、雙向 MCP、Qt、help、doctor 與安裝後 Skill 共用工具。stream 僅重用連續、完全相同、無外部狀態且成功的白名單分析，逐幀保留序號。agent-stream 驗證大輸入、錯誤及恢復。 | 同一 live scope 發佈 BSIM 掃描、讀回游標。全域路由為候選輸出，需審閱後另行套用，P1。未驗證全平台部署。 |

### 1.11 驗證紀錄

Windows 11、Ryzen 9 3900X、32 GB、WinLibs GCC 16.2 UCRT、Qt 6.12.1、OCCT23、ngspice 47、GeForce RTX 3060。自訂原生裝置模型和合成模型庫的驗證範圍限於上述案例。

| 檢查 | 觀測與判定 |
|---|---|
| 基準與建置 | PASS。Qt + OCCT23 CTest 101/101，關閉 Qt 和 OCCT 的 C++ deterministic gate 95/95。JavaScript check、beautify --check 及異動來源 clang-tidy 通過。兩套測試有重疊，分別計算。 |
| CLI / MCP / Qt | PASS。studio-transport.cjs 比對 75 個工具、79 個請求、16 次 session 通知。無 OCCT 時 72 個請求與 9 次通知。scope 獨立到 revision 6，涵蓋 BSIM 發佈及游標值。安裝後 help、doctor、八個範例與 production.cjs 通過。 |
| 主程式 | PASS。原 OpenSCAD C++17 主視窗載入面板，檢查 3D、同步、走線、波形、稀疏場解及 BSIM。Qt 工作台以 Home/End 選擇、Space 執行、滑鼠發佈，驗證錯誤復原、過期版本拒絕、Gerber 匯出與 STEP 重讀。鍵盤單獨觸發發佈 NOT_RUN。 |
| 獨立審查 | PASS 修正後複核。補零激勵、PEC 內激勵、源極側壁與接面電容測例。修正平台標頭範圍、場圖標題裁切與 BSIM 重複摘要。其他作業系統建置 NOT_RUN。 |

### 1.11 效能紀錄

以下時間為本機測量，包含 CLI 程序或通訊成本。執行 `agent/tests/stream-benchmark.cjs`，舊版和新版各先暖機再測 20 組，每組 10 個請求，每次深度比對舊版輸出。單位為 ms / 組。

| 工作負載 | 1.10 p50 / p95 | 1.11 p50 / p95 | 結果 |
|---|---|---|---|
| stream，完全相同的內嵌 compact | 1.42 / 1.66 | 0.51 / 0.62 | 中位耗時降低 64%，僅適用可重用的相同輸入 |
| stream，按路徑重新讀 divider | 2.15 / 2.53 | 2.21 / 2.62 | 中位耗時增加約 3%，保留每次重新讀檔 |
| 新程序 batch，內嵌 compact | 26.50 / 27.55 | 26.42 / 27.14 | 未證實顯著改善 |
| 新程序 batch，讀取 divider | 23.94 / 24.59 | 23.90 / 25.08 | 未證實顯著改善 |

將 gpufdtd 範例改為 128×64×64、80 步，每次啟動 CLI，CPU 與 OpenCL 交錯執行。各暖機一次後取五次中位數，CPU 1,067.32 ms、OpenCL 321.39 ms，約 3.32 倍。探針、DFT 和切片逐項比對，最大絕對數值差 6.94e-17。這是後端間的一致性檢查，物理精度仍需實測資料驗證。

## 1.10.0 三維板級場解、BGA 疊孔與表面製程

[使用方式與限制](agent/PHYSICS.md) · [Agent 操作流程](agent/skills/openscad-physics/SKILL.md) · [可執行範例](agent/examples)

下列 PASS 僅涵蓋各列所列的行為。產品對齊仍依缺口欄追蹤。

| 參考功能 | 目前實作與實測 | 測試證據 | 缺口與優先順序 |
|---|---|---|---|
| 3D 時域 Maxwell 場解 | PASS。fdtd 以三維 Yee 交錯網格更新六分量，支援 PEC 盒、導電損耗、脈衝、探針、DFT 與切片。腔模峰值距離散解析值小於 1%。零激勵與違反 CFL 的反例均驗證。 | [fdtd.cc](agent/tests/fdtd.cc) | P1。封閉 PEC 邊界，10 萬格、1,600 萬次格點更新上限。PML、波埠校正與開放空間輻射 NOT_RUN。 |
| 3D 頻域 Maxwell 場解 | PASS。fem 使用四面體一階 Nédélec 邊元素。均質無損案例有 162 個四面體、279 條邊，掃頻峰值 5.900 GHz，解析值 5.854206 GHz，相對差 0.782%。每個頻點檢查複數殘差，有損或異質材料不套用此誤差。 | [fem.cc](agent/tests/fem.cc) | P1。稠密求解限制為 512 邊。未驗證任意幾何、自適應收斂或量測板。 |
| 同一份 PCB 驅動兩種求解器 | PASS。boardem 從板或專案產生互斥的介質與 PEC 體素。走線加寬改變 FDTD 探針，新增孔壁改變 FEM 場切片。整板銅箔完全漏取時拒絕求解。 | [boardem.cc](agent/tests/boardem.cc) | P1。等距層、格心取樣，粗網格可漏掉局部細節。尚未納入覆銅區、封裝、非矩形板框與粗糙度。 |
| HDI 與高密度 BGA 逃線 | PASS。fanout 對 8×8、0.8 mm 間距的 64 網路產生 64 條 dogbone、64 個 L1→2 盲孔與 64 個同中心 L2→3 埋孔，逐候選與最終板執行 DRC，遇阻礙會回報失敗。 | [fanout.cc](agent/tests/fanout.cc) | P1。固定三層路徑與有限候選搜尋，仍須接續 L3 走線。未驗證任意疊孔製程、全域最佳化或封裝廠規。 |
| BSIM3／4 原生模型與廠商 PDK | PASS。process 讀取 .lib、續行與尺寸分箱，分開回報外部與原生警告。mos 處理 LEVEL 49 TOX、54 TOXE 的部分 DC 方程、數值導數及近似電荷。compact 可用 modelEngine=mos 進入 Newton MNA。比對 ngspice 47 同一組 16 點合成 NMOS 掃描，最大電流絕對差分別為 0.301636 和 0.310523 mA。 | [process.cc](agent/tests/process.cc)、[mos.cc](agent/tests/mos.cc)、[compact.cc](agent/tests/compact.cc)、[physics.cjs](agent/tests/physics.cjs) | P0。完整 BSIM3／4、晶圓廠驗證 NOT_RUN。尚缺完整接面、漏電、NQS、暫態電荷、雜訊、統計模型與廠商語法。差值是回歸觀測，無精度等效宣稱。 |
| 多覆銅區與跨層孤島 | PASS。planes 以優先權、穩定 ID 與較大間距保留邊界，透過實際層跨度、同網走線、焊盤和過孔連通。測試 100 mm² 兩區分配 40 + 60、重排不變、失去焊盤錨點、移除孤島和指定層 Gerber。 | [planes.cc](agent/tests/planes.cc)、[physics.cjs](agent/tests/physics.cjs) | P1。最多 32 區、5,000 個多邊形片。高優先區的空洞不回填。圓形間距以外接多邊形近似，未做 CAM 廠認證。 |
| OCCT23 板面處理 | PASS。finish 共用 planes 結果，對實體阻焊層切圓孔，沿向量線段拉伸絲印並避開窗。範例有 4 個開窗、2 條絲印、1 個熱焊盤。檢查幾何有效性、開窗後體積及 STEP 回讀。 | [finish.cc](agent/tests/finish.cc)、[範例](agent/examples/finish.json) | P1。僅名目圓形開窗與顯式筆畫，尚缺最小阻焊橋、文字排版及製程補償。外殼檢查沿用原層疊包絡，未依成品油墨重算。 |
| Qt、雙向 MCP、CLI 與 Skills | PASS。67 個工具，含 8 個新入口。66 組跨介面請求一致、14 次發布通知。Qt 原生頁籤實測輸入、鍵盤、失敗回復、Gerber／STEP 匯出及 I(d) 波形發布。主視窗測試載入 DLL，切換 3D、佈線、波形、FDTD 和 MOS。 | [studio-transport.cjs](agent/tests/studio-transport.cjs)、[qt_workbench.cc](agent/tests/qt_workbench.cc)、[流程](agent/skills/openscad-physics/SKILL.md) | P2。OpenSCAD C++17 主程式沿用既有建置的靜態庫重新連結測試宿主。未跑全平台或上游完整回歸。 |

### 1.10 驗證與效能

Windows 11、Ryzen 9 3900X、32 GB、WinLibs GCC 16.2 UCRT、C++23 Release、Qt 6.12.1、OCCT23、ngspice 47。以同機 1.9.0 `838a7325` 為基準，保留完整回應相等檢查。每筆含 10 個相同請求，預熱後各取 20 筆，數字為毫秒 p50 / p95。常駐模式含 JSON、IPC 與驗證。

| 工作負載 | 1.9.0 | 1.10.0 |
|---|---:|---:|
| 內嵌 compact，單次 batch 程序 | 27.30 / 28.08 | 25.58 / 26.98 |
| 內嵌 compact，常駐 stream | 2.90 / 3.09 | 1.40 / 1.53 |
| 檔案型分壓器，單次 batch 程序 | 23.75 / 24.44 | 23.29 / 23.97 |
| 檔案型分壓器，常駐 stream | 2.11 / 2.23 | 2.16 / 2.29 |

[重跑量測](agent/tests/stream-benchmark.cjs)。每個批次保留一個成功的純內嵌結果，鍵值含工具名稱與完整序列化參數。檔案型請求仍重新開檔，常駐案例略慢。不同輸入和一次性工作不能套用上述加速比。

- 測試基準為 83 項。新版本含 Qt 與 OCCT23 的 92 項、無 GUI 的 86 項分開執行。外部 BSIM330 與 BSIM482 範例各讀入一張 N1 模型卡，驗證模型選取與相容性警告，沒有把匯入成功計作完整原生求解。
- 獨立審查重新檢查來源邊界、材料盒重疊、反向 MOS 和有損腔體標示。Qt 八個工具初版畫面 84 分，修正覆銅統計、色階、探針與切片標示後 90 分。構圖 4（64 腳圖仍密集）、可讀性 4（窄版資訊較密）、對比 5（對數色階）、一致性 5（摘要和分層結果可分辨）、回饋 4（含執行與錯誤狀態）、用途 5（座標單位、電流與層別可辨）。圖像為本機驗收紀錄，Qt 測試可重建。

## 1.9.0 導波色散、HDI、原生 MOS、覆銅及實體層疊

[操作與物理假設](agent/ADVANCED.md) · [Agent 工作流程](agent/skills/openscad-advanced/SKILL.md) · [跨模組驗證](agent/tests/advanced.cjs)。PASS 只涵蓋下列輸入和斷言。完整商用軟體對齊及製造簽核仍待驗證。

|參考能力與優先級|實作範圍|驗證結果與證據|待補項目|
|---|---|---|---|
|P4 · 全波模態阻抗及色散|`maxwell` 在空氣埠間解平行板 TEM 或矩形波導 TE10，單段均勻介質、單極 Debye 與導電損耗。逐頻輸出複數阻抗、傳播常數、S11/S21|PASS · [解析檢查](agent/tests/maxwell.cc) 涵蓋空氣截止頻率、相位和零長度。在 ωτ=1 的測試點驗證 εr=3−j、TEM 阻抗幅值及被動性|任意 PCB、過孔、非均勻材料和高階模態的三維全波解 NOT_RUN。既有 field 仍為準靜態|
|P2 · HDI 自動走線及 BGA 逃線|`escape` 由球位、腳位網路及方向產生頂層短線與盲孔。`hdi` 可從內層出口續接，依連接層縮短孔跨距，整批重新檢查|PASS · [球位及碰撞](agent/tests/escape.cc)、[HDI](agent/tests/hdi.cc) 及跨模組測試。L1/L2 障礙迫使搜尋新增 L2→L3 埋孔及 L1→L3 盲孔，另驗證預覽、套用、舊版本拒絕及復原|搜尋仍先以通孔篩選候選點。BGA 需既有專案焊盤位置與網路吻合。任意高密度封裝全逃線、疊孔製程與板廠限制 NOT_RUN|
|P1 · 原生 MNA 與 BSIM|`compact` 解 R、V、四端 NMOS／PMOS DC；阻尼 Newton、端點共用及反向導通。LEVEL 49、54 共用簡化 BSIM3 通道方程|PASS · [原生測試](agent/tests/compact.cc) 含偏壓、極性、KCL/KVL、奇異及矛盾源。**完整 BSIM 數值等效未達成**。合成 LEVEL 49，VDS=1 V、W/L=10/1 μm、VGS=0…1.5 V、步進 0.1 V，共 16 點。ngspice 峰值 1.089915 mA，原生 1.391551 mA，最大絕對差 0.301636 mA，約為參考峰值 27.7%|0.32 mA 測試上限只監測此案例的回歸。缺完整 BSIM3/4、接面、電荷、寄生、溫度及製程校準|
|P1 · 廠商模型輸入|`pdk` 解析有界 .lib/.endl、全域與局部 .param、續行、多卡、參數運算及覆寫。保留未知參數並阻止不支援的原生求解|PASS · [PDK](agent/tests/pdk.cc) 拒絕循環、錯字、外部包含及未支援指令。相同合成模型 TT→SS→TT，在 1 V 閘極、1 kΩ 負載時電流依序為 0.98623、0.45096、0.98623 mA|未以授權晶圓廠 PDK 做認證。加密模型、分箱、統計模型及任意廠商語法 NOT_RUN|
|P2/P4 · Gerber 多邊形銅區|`zones` 以向量交點切片、異網避讓、四向熱焊盤、共邊連通與面積條件移除孤島，輸出單層 G36/G37|PASS · [幾何回歸](agent/tests/zones.cc) 驗證 10×10 mm 正方形開 0.2 mm 貫穿槽後 98 mm²、只保留一側 49 mm²、2×2 mm 內孔後 96 mm²。獨立回讀範例區域面積 319.374246 mm²|錨點限同網焊盤或過孔中心，單靠遠端走線的連接可能被移除。未持久化至專案或自動整合整套製造檔。多區優先級與板廠 CAM 驗證 NOT_RUN|
|P3 · OCCT23 外殼及材料層疊|`stackup` 由下至上指定 1–64 層，重用銅箔走線、環形焊盤、孔與選配銅面。STEP 實體可旋轉平移，以共同體積檢查干涉|PASS · [OCCT 測試](agent/tests/stackup.cc) 六層合計 1.69 mm、兩個銅層體積小於整板薄片。回讀裝配 STEP，原位重疊報錯、移開通過。無後端時 checksPerformed=false|材料以 JSON 表達。介質、膠、阻焊與絲印為名義全板層，沒有實際阻焊開窗、字形、zones 熱焊盤同步或 STEP 材料屬性。外殼須可讀且包含有效實體，工作區輸入上限 1 MiB|
|P0 · 雙向控制及一致性|Qt Engineering、CLI、MCP、說明、doctor 及 Skills 共用七個工具。live 用於專案修訂，scope 另有版本，支援正反向 DC 電壓掃描與暫態時間軸|PASS · [CLI/MCP](agent/tests/studio-transport.cjs) 59 工具、56 組請求結果比對、12 次工作階段通知。[即時同步](agent/tests/live-sync.cjs) 檢查閒置接收、取消訂閱與競爭拒絕。[Waves](agent/tests/qt_waves.cc) 和 [工作台](agent/tests/qt_workbench.cc) 檢查鍵盤、匯出防覆寫、更新與游標回寫|原生工具以結構化輸入及結果圖操作。同步資源包含電路專案及波形選取，未同步每個面板的草稿或焦點|

### 1.9 驗收環境與實測時間

Windows 11、Ryzen 9 3900X、32 GB、WinLibs GCC 16.2 UCRT、Qt 6.12.1、OCCT23、ngspice 47。主程式維持 C++17，獨立 agent 使用 C++23。基準為 fork `71d0d66`，修改前同機重跑 75/75。更新後 Qt + OCCT23 Release 83/83，停用這兩個後端的 C++ gate 77/77，JavaScript check、30 個變更編譯單元的 clang-tidy 及格式檢查 PASS。兩組測試有重疊，不能相加。安裝版嚴格 doctor、七個範例、Studio 與走線瀏覽器測試通過。以既有主程式靜態庫連結隔離測試入口，實際載入更新後的面板 DLL，在 OpenSCAD 的 3D 視窗切換阻抗與 MOS 曲線。根目錄完整回歸、其他 OS 與獨立 Forma3D 整合 NOT_RUN。

[CLI 單次測試](agent/tests/cli-benchmark.cjs) 及 [批次測試](agent/tests/stream-benchmark.cjs) 使用同一個 2.5 V 分壓器工作區。各排除一次暖身，20 組，含 JSON 及程序通訊，逐次核對輸出。以下單位為 ms，欄位依序為 p50 / p95。

|請求|1.8.0|1.9.0|
|---|---:|---:|
|新程序一次求解|22.32 / 22.73|22.27 / 22.90|
|新程序 batch，每批 10 次相同求解|30.85 / 31.43|23.16 / 23.65|
|常駐 stream，每幀 10 次相同求解|9.32 / 9.72|2.07 / 2.30|

每次仍開檔並比較完整位元組。僅在單一批次內重用最近一個相同輸入及動作的純 EDA 結果。跨幀等長換檔、錯誤復原及拒絕寫入都有回歸案例。不同檔案、大板或不同分析的加速幅度不可由此推論。

### Qt 介面與獨立驗收

開啟 Window → EDA Studio → Engineering，選工具後可直接試算範例，或用 Load input 載入資料。先前 DC 分析需在工作台外核對輸出。現在 compact 可直接發佈到 Waves，移動游標會更新 scope。HDI 結果列出逃線、走線及過孔數，用 live 套用時再次比對專案與版本。

獨立審查員比較 640×420 及 1024×680 前後畫面，重跑工作台與波形測試。修正工具列重疊、銅區切片假線、薄層文字重疊及 BGA 缺少焊盤參照後，六項加權 94/100，無重大缺陷。可將截圖目錄作為 agent-test-qt-workbench 的第一個參數重現各狀態。

|檢查|評分|觀察與證據|
|---|---:|---|
|構圖與層級|5/5|workbench-small 顯示左右輸入、結果與主要操作，標題完整|
|文字可讀性|4/5|workbench-pdk 依參數列出值，長卡片會換行，窄視窗仍需捲動|
|色彩與對比|5/5|workbench-escape 實心焊盤與空心孔、workbench-maxwell 曲線和圖例可辨|
|間距與一致性|4/5|工作台測試確認窄版控制項無重疊，密集 JSON 保留捲動區|
|互動與回饋|5/5|鍵盤焦點、空白鍵執行、匯出防覆寫、舊版本衝突、無效輸入及 DC 游標回寫通過|
|用途適配|5/5|workbench-compact 標示方程範圍，workbench-hdi 顯示走線與孔跨距類別，層疊與 Gerber 各有專用結果圖|

## 1.8.0 盲埋孔、場解、時延與整板檢查

[操作、單位和限制](agent/FRONTIER.md) · [Agent 工作流程](agent/skills/openscad-frontier/SKILL.md) · [跨模組實測](agent/tests/frontier.cjs)。PASS 限表內測試與欄位，完整產品對齊仍有缺口。

|參考功能和優先序|目前實作|測試證據和觀察|缺口|
|---|---|---|---|
|P0 · KiCad 多層板、鑽孔檔|原生 Qt 換層與差分對轉層支援通孔、盲孔、埋孔。以層跨度判定連通、避讓、SCAD 與裝配鑽孔。Excellon 依跨度分檔|PASS · [vias](agent/tests/vias.cc)、[layerchange](agent/tests/layerchange.cc)、[Qt](agent/tests/qt_route.cc) 及跨模組測試。四層板 6 孔分 3 份檔案，逐檔回讀。移除一個跨度後驗證失敗|需另核准工廠壓合次序、孔徑能力與疊孔規則。舊 mechanical 路徑會拒絕非通孔|
|P0 · 差分對時延|[delay](agent/delay/delay.cc) 依走線各層 ps/mm、過孔實際穿越層距與封裝時延，對較快支路作蛇形補償|PASS · [delay 測試](agent/tests/delay.cc) 與 field → pairroute → delay → live。外層使用場解，內層指定 6.7 ps/mm，封裝差 1.5 ps，殘差低於 0.01 ps。拒絕過期套用，復原及重做比對設計|兩條支路獨立累加。過孔殘樁、串擾、頻率色散與 TDR 尚未建模|
|P0 · 準 TEM 阻抗|[field](agent/field/field.cc) 二維靜電有限體積、雙介質與真空能量、單端與奇模微帶線、平行板及電位圖|PASS · [解析解與網格測試](agent/tests/field.cc) 比較平行板解析值、三階網格、奇模反對稱、未收斂拒絕，以及從輸出逐格獨立積分介面能量|有限邊界與零厚度導體。解析 profile 與場解分開，未作全波、實板或商用場解器等效驗證|
|P0 · 高密度佈線|[dense](agent/dense/dense.cc) 空間索引、連通群組、直連與多層 A*，完成後跑整板 DRC。單次走線交易最多 1,024 筆|PASS · [壅塞測試](agent/tests/dense.cc) 400 焊盤、101 網、315 走線與 68 通孔。跨模組測試另生成 512 焊盤、257 網、255 走線。獨立混合孔測試確認內層不會誤接到 L4|網距下限 0.5 mm，最多 100 萬層網格與 500 萬節點展開。自動新增通孔，沒有自動選擇盲埋孔製程或萬腳 BGA 驗證|
|P0 · ngspice／廠商模型|[bsim](agent/bsim/bsim.cc) 離線解析單張數字模型卡，由 ngspice 跑固定 Id–Vgs。 [spiceexpr](agent/spiceexpr/spiceexpr.cc) 支援局部參數及括號四則運算|PASS · [合成卡](agent/tests/bsim.cc) NMOS／PMOS，LEVEL 49、14、54，檢查極性、警告、無後端與不整除掃描。 [RC 交叉比對](agent/tests/subckt-reference.cjs) 檢查展開結果和直接執行的子電路|未認證廠商 PDK、加密模型、多 corner、完整函式、任意 BSIM 子電路或原生 MNA BSIM|
|P0 · OCCT23 機電協作|[copper](agent/copper/copper.cc) 銅層、焊盤、孔環、鍍孔、平面與多邊形避讓。同網同層實體聯集，板材、銅與元件對外殼做實體交集|PASS · [幾何測試](agent/tests/copper.cc) 驗證 0.1 mm 異網覆銅間隔避讓後的體積、線距、埋孔深度、窄外殼、上蓋衝突、無後端和 STEP 回讀|矩形板與箱體、等距層、標稱鍍厚及四種精密封裝。板材為鑽孔後包絡，非分材料質量模型。請求內覆銅尚未持久化或轉出多邊形 Gerber。熱焊盤與孤島處理待補|
|P0 · Agent 與 Qt|共用工具表、help、doctor、MCP、Qt Engineering 與 Skills。CLI [stream](agent/batch/stream.cc) 跨行保留唯讀批次工作階段|PASS · [傳輸](agent/tests/studio-transport.cjs)、[Qt](agent/tests/qt_workbench.cc)、[錯誤恢復](agent/tests/stream.cc)。52 工具，45 組 CLI/MCP 比對、10 次通知，含 STEP|stream 僅供 CLI，MCP 直接用 batch。工作區沿用單一寫入者約定|

### 1.8 驗收環境與測量

- Windows 11、Ryzen 9 3900X、32 GB、WinLibs GCC 16.2 UCRT Release、Qt 6.12.1、ngspice 47、OCCT23。基線 `f6ef2a267` 重跑 67/67。新版 Qt／OCCT 75/75，另測無 Qt／OCCT 組態 69/69。C++ deterministic full gate、JavaScript check、41 個變更的翻譯單元 clang-tidy、clang-format 23.1.7 的 beautify.sh --check 均 PASS。跨平台和根專案全套測試 NOT_RUN。
- 安裝版嚴格 doctor 啟用 requireDrawing 和 requireSpice。本機 ngspice 47 的 examples/mos/nmos_pmos_BSIM330.sp 及 nmos_pmos_BSIM482.sp 各抽出一張 NMOS 與一張 PMOS 模型卡，4/4 取得 16 點且電流方向正確。輸入 vds 為正值幅度，PMOS 回傳負偏壓，Vgs 需用負步長。局部參數 RC 對照 ngspice 6 點最大絕對差 0.004361 V。前版會拒絕此局部參數。場解範例修正導體邊緣位置後，41×33、61×49、81×65 分別為 92.16、94.71、95.93 Ω。最後一次相對變化由修正前 10.47% 降到 1.27%，屬於網格敏感度，未與實測阻抗比較。
- Windows 實機用既有 OpenSCAD 主程式靜態庫連結測試入口，載入新 DLL。Window → EDA Studio、3D 預覽、路徑、波形、電位圖、BSIM、隱藏與還原通過。Qt 測試另含鍵盤啟動、無效輸入、版本衝突、套用及 STEP 不覆寫。更新前密集走線和同層銅量的文字重疊，改為圖外分類與每層合計後，獨立複核 1024×680、640×420 與停駐狀態。組構 5（左右分區）、閱讀 4（小窗文字較密）、色彩 5（分層與場圖可辨）、細節 4（圖例不再重疊）、互動 4（有效性與停用狀態）、適用性 5（幾何與原始資料可切換），加權 91/100，無重大視覺缺陷。未重新編譯完整主程式。

[單次](agent/tests/cli-benchmark.cjs)、[逐次](agent/tests/batch-benchmark.cjs) 及 [持續批次](agent/tests/stream-benchmark.cjs) 在同機交錯執行，各暖機一輪後量 20 輪，單位 ms，表列 p50 / p95。相同分壓器專案逐筆深比對並確認 2.5 V。新程序欄含啟動，常駐欄含 JSON 及行間傳輸，排除首次啟動。

|工作量|1.7.0 新程序|1.8.0 新程序|1.8.0 常駐 stream|
|---|---:|---:|---:|
|單次 solve|26.07 / 27.51|24.04 / 25.24|N/A|
|10 次獨立 solve|257.67 / 261.76|234.27 / 237.72|N/A|
|同批 10 次 solve|34.06 / 34.86|32.04 / 32.82|9.72 / 10.38|

整板比較採 1.8.0 同一 Release 行程內先 boardroute 再 dense，獨立啟動 5 次。對同一 400 焊盤範例，預覽中位數為 3,193.94 與 1,101.81 ms，均通過 DRC 且產生 315 條走線。dense 五次均展開 36,046 個節點，空間檢查 1,327,496 次。固定執行順序和單一壅塞板型限制了可推論的範圍。

## 1.7.0 跨層佈線、模型匯入與裝配驗證

基準為 [1.6.0 dd3c16b](https://github.com/stevenke1981/openscad/commit/dd3c16be9b3668f27b98f3c2787750e21464df83)，修改前重跑 58/58。操作見 [Engineering 工作台](agent/ENGINEERING.md) 和 [Skill](agent/skills/openscad-engineering/SKILL.md)。下表 PASS 只涵蓋列出的案例。各工具使用 C++23，沿用既有 OpenSCAD 主視窗外掛邊界。

|優先與參考能力|目前實作|驗收證據與結果|待補項目|
|---|---|---|---|
|P1 · KiCad / Altium 跨層差分對|[pairroute](agent/pairroute/pairroute.cc) 在中心線直段插入成對通孔，檢查焊盤、間距、孔環、長度偏差與最終 DRC|PASS · [四層範例](agent/examples/pairroute.json) L1 → L3，2 孔，兩線各 28.137734 mm，偏差 0，線隙 2.04 mm，孔環邊距 1.94 mm。[測試](agent/tests/pairroute.cc) 涵蓋失敗及 ID 碰撞|直段指定換層，層深均分。尚無盲埋孔、殘樁延遲及電氣時延配平|
|P1 · 長度調校|[meander](agent/meander/meander.cc) 指定目標或參照線，依線段、週期上限與振幅產生交替折線|PASS · [測試](agent/tests/meander.cc) 和 [範例](agent/examples/meander.json) 5 → 8 mm，兩週期，誤差低於 1 μm，保留端點並驗證間距|單一走線幾何調長。待補多網群組與耦合約束|
|P1 · 阻抗控制|[impedance](agent/impedance/impedance.cc) 依 [TI SLLA311 式 4–7](https://www.ti.com/lit/an/slla311/slla311.pdf) 估算微帶與對稱帶狀線，可反推線寬並量化，差分路徑逐層檢核|PASS · [計算測試](agent/tests/impedance.cc) 含反解、超限及拒絕不完整層規則。100 Ω 範例量化至 0.225 mm，估計 100.1305 Ω。跨層案例分別為 100.3049 / 99.6191 Ω|均勻截面近似。未驗證實板、阻焊、損耗、過孔不連續或場求解|
|P1 · 進階自動佈線|[reroute](agent/reroute/reroute.cc) 按明確可移動清單逐步拆線、試排網路順序，最後一次提交整批變更|PASS · [測試](agent/tests/reroute.cc) 和 [範例](agent/examples/reroute.json) 第一次失敗，第二次搜尋展開 146 個狀態得到三條線，保留固定線|有搜尋預算，最多指定 24 個物件。未涵蓋全域最優與大型密集板成功率|
|P1 · 即時推擠|[Qt](agent/qt/route_controls.cc) 以 85 ms 計時器合併游標變更，顯示新舊走線，預覽與套用分開。推擠上限雙向檢查整段|PASS · [U 形捷徑回歸](agent/tests/shove.cc) 修正前超限仍成功，修後拒絕。[QTest](agent/tests/qt_route.cc) 在同一案例驗證 5 mm 拒絕、20 mm 推動兩條、Esc、DRC、單次版本更新|單層，Via 與 Shove 互斥。無法證明整段符合上限時保守拒絕。85 ms 是排程間隔，沒有最壞延遲保證|
|P1 · SPICE 模型匯入|[subckt](agent/subckt/subckt.cc) 解析 .SUBCKT、續行、參數、指定模型和巢狀 X，依宣告順序展開並由自研暫態求解器求解|PASS · [解析回歸](agent/tests/subckt.cc) 含 pF、未知參數、遞迴和模型拒絕。[合成 RC 參照](agent/tests/subckt-reference.cjs) 2 kΩ、500 pF，400 步取 6 點比對 ngspice 47，最大差 4.361 mV，門檻 20 mV，另核對斜坡解析解|支援的語法與元件子集見工作台文件。MOS Level 1、BJT 簡化模型，未全面驗收第三方原廠庫、行為源及加密模型|
|P1 · OCCT23 整板裝配|[assembly](agent/assembly/assembly.cc) 將每個 placement 映射至共用精密封裝，對鑽孔板件及元件執行交集體積檢查，通過才輸出 STEP|PASS · [測試](agent/tests/assembly.cc) 覆蓋旋轉、重疊、孔越界、名稱歧義、未支援封裝、無後端與 STEP 回讀。CLI 和 MCP 均匯出兩顆元件與一個過孔的範例|目前支援四種封裝、矩形板與機械實體，未納入銅層、平面與任意外殼。無後端只做映射檢查|
|P0 · GUI、CLI、MCP、Skills|[Qt 工作台](agent/qt/workbench.cc) 六項工具、非同步運算、路徑及剖面預覽、版本保護套用、波形發布、STEP 匯出，重用 live / scope|PASS · [Qt 測試](agent/tests/qt_workbench.cc)、[傳輸比對](agent/tests/studio-transport.cjs)、[即時同步](agent/tests/live-sync.cjs)。安裝版 help 列 47 工具，doctor 通過，37 組 CLI/MCP 比對與 9 次通知通過|工作台以可編輯 JSON 設定參數，需手動選擇使用目前專案。範例預覽獨立於旁邊的 3D 場景|
|P0 · CLI 效能|[batch](agent/batch/batch.cc) 一個行程內依序處理 1–64 個唯讀工作，另將 CLI 輸入改成分塊讀取|PASS · [批次測試](agent/tests/batch.cc) 及 [CLI 負例](agent/tests/cli.cmake) 驗證拒絕寫入、遞迴、輸入上限及無效參數，效能見下|輸出預算 4 MiB。逐項重讀檔案，沒有跨工作快照|

### 1.7 驗收環境與測量

- Windows 11、Ryzen 9 3900X、32 GB，WinLibs GCC 16.2、Qt 6.12.1、OCCT23、ngspice 47。Qt / OCCT 啟用 CTest **67/67 PASS**，無 Qt / OCCT 的 C++ deterministic gate **61/61 PASS**，JavaScript 9 項檢查 PASS。安裝版 Studio 與路由瀏覽器流程 PASS。受影響的 30 個 C++ 翻譯單元 clang-tidy 無專案警告，beautify.sh --check 使用本機 clang-format 23.1.7。其他編譯器、跨平台及根專案全套測試 NOT_RUN。
- 實機驗證沿用已建置的 OpenSCAD 主程式靜態庫，以隔離設定的測試入口載入新版 DLL，檢查 Window 選單、F5、浮動、停駐、板件、波形、差分對及阻抗圖。獨立審查確認初版窄面板右側截斷，工具列拆兩排後同步狀態、圖、載入及匯出按鈕均完整。另驗證 640×420 與 1024×680、鍵盤焦點、錯誤和過期版本。
- 獨立視覺複核依序為構圖 5/5（3D 與雙欄工作台）、可讀性 5/5（長度與間距摘要）、色彩 5/5（分層線色及剖面）、間距 5/5（無右側裁切）、互動 5/5（預覽、拒絕與套用狀態）、用途 5/5（板件及孔位對照）。按 20/15/20/15/15/15 加權得 100/100，無重大缺陷。畫面證據為本機測試輸出 integrated-pair、integrated-impedance、integrated-board、workbench-compact 及 route-shove-drc，未提交建置產物。
- 同機比較基準與安裝版，使用相同 divider.eda.json，先暖機，每組交錯測 20 次，時間含啟動與輸出，單位 ms。[單次求解](agent/tests/cli-benchmark.cjs) 驗證 2.5 V，[十次求解](agent/tests/batch-benchmark.cjs) 再逐筆比對完整 JSON。使用 batch 後相對基準逐次啟動的中位數加速 7.49 倍，單次請求無明顯提升。單板小型測量無法代表所有負載。

|量測|1.6.0 逐次 p50 / p95|1.7.0 逐次 p50 / p95|1.7.0 批次 p50 / p95|
|---|---|---|---|
|單次求解|28.33 / 29.49|28.23 / 29.88|N/A|
|十次求解|276.10 / 304.26|281.60 / 296.43|36.86 / 42.07|

## 1.6.0 原生工作區、整板走線與元件模型

以 [1.5.0 a953513](https://github.com/stevenke1981/openscad/commit/a95351325d5e62949d8431b73c5453e59170fb5a) 為基準，修改前重跑 49/49。以下 PASS 限於所列輸入及觀察，歷史章節保留各版當時的限制。操作見 [Native EDA tools](agent/NATIVE.md) 和 [Skill](agent/skills/openscad-native/SKILL.md)。

|優先與參考能力|目前實作|驗收證據與結果|待補項目|
|---|---|---|---|
|P0 · OpenSCAD 主視窗|選配 `ENABLE_EDA_STUDIO`。Window → EDA Studio 從應用程式目錄延遲載入 Qt 6 外掛。主程式維持 C++17，EDA 為獨立 C++23，核心不連結 Qt|PASS · [載入測試](agent/tests/qt_host.cc) 驗證錯誤工作區、建立、窄視窗捲動、浮動與停駐。以同一主程式靜態庫連結本機測試入口，隔離 QSettings。在 Windows 桌面觸發選單、3D 預覽、隱藏再開啟、查看板件與波形。正式執行檔亦通過 CSG 及四層板 STL 匯出|預設關閉。需相容 Qt 與 C++ 執行環境。其他平台、Forma3D 和根目錄全套 GUI 測試 NOT_RUN|
|P0 · 原生互動佈線|從實際焊盤點選起訖，設定線寬、折點、層與通孔。預覽、取消、套用與復原共用 live 版本|PASS · [QTest](agent/tests/qt_route.cc) 驗證鍵鼠、異網拒絕、DRC、換層、撤銷與 revision 0 衝突|手動換層目前在第一個折點，尚無連續多次換層與即時推擠|
|P0 · 原生波形及雙向 MCP|讀取暫態 JSON、選擇電壓或電流、縮放、平移、鍵盤與滑鼠取樣。獨立的 `openscad://scope` 和 `openscad://live` 版本與訂閱|PASS · [波形](agent/tests/qt_waves.cc)、[跨程序](agent/tests/qt_sync.cc)、[資料檢查](agent/tests/scope.cc) 驗證 80 筆 AO3400A 模擬、游標及雙向變更通知|單一訊號，1 MiB 上限。輪詢可合併通知，分析大檔、多曲線及 FFT 待補|
|P1 · 整板與自動跨層|[boardroute](agent/boardroute/boardroute.cc) 以連通分量與有界多層搜尋接線，保留原銅，全批通過檢查後寫入|PASS · [四層範例](agent/examples/boardroute.json) 跨越固定障礙，補齊 3 個網路，8 條走線、6 個通孔，展開 2,350 次。[測試](agent/tests/boardroute.cc) 包含無解與過期版本|限 2–8 層、通孔與 100 萬次展開。網格及順序會影響成功率，尚無拆線重排保證|
|P1 · 差分對|[diffpair](agent/diffpair/diffpair.cc) 由中心線產生雙側折角、核對焊盤、異網、實際邊距與長差，原子套用|PASS · [幾何範例](agent/examples/diffpair.json) 兩線各 22.485281 mm，最小邊距 2.14 mm，長差 0。[測試](agent/tests/diffpair.cc) 包含反向折返和不合法輸入|範例以訊號及回流線驗證幾何。限單層，未實作跨層差分、蛇形調長、阻抗與 SI|
|P1 · 電晶體暫態|[device](agent/device/device.cc) 擴展 onsemi 與 AOS 四款資料擬合模型，使用自研適應步長求解器。含 Early 效應、通道長度調變、固定寄生電容等|PASS · [模型測試](agent/tests/device.cc)、[ngspice 47 對照](agent/tests/device_crosscheck.cc) 各 80 點，2N3904、2N3906、AO3400A、AO3401A 最大電壓差依序為 70.93、87.70、29.35、27.27 mV|[資料來源](agent/vendor/SOURCES.md) 為簡化擬合。對照的是相應等效電路，未經廠商認證，未覆蓋溫度、自熱、完整電荷模型或任意廠商子電路|
|P1 · OCCT23 精密封裝|[precision](agent/precision/precision.cc) 依公開尺寸建構 TO‑92、SOT‑23、DIP‑8、0805 的解析實體，查詢來源、上下界與假設。選定板上位置時輸出鑽孔座標|PASS · [測試](agent/tests/precision.cc) 4 × 3 組 STEP 回讀、實體數量與體積、0805 裝配、TO‑92 旋轉 90° 孔中心與三孔扣除體積、錯誤封裝與越界拒絕|板上裝配為單一元件與板件。SOT‑23 目前僅單件。外形、肩部及端子簡化，缺少標註的尺寸保留建模假設，未作整板公差分析|
|P0 · Agent 入口|共用 SDK、CLI、MCP、help、doctor、範例及 Skills。新增 `boardroute`、`diffpair`、`device`、`precision`、`scope`|PASS · [傳輸測試](agent/tests/studio-transport.cjs) 安裝版 40 個工具、28 組 CLI/MCP 對照與 8 則通知，含 STEP。兩組瀏覽器操作回歸通過|自動佈線與差分對由工具預覽和發布，Qt 從相同工作區讀回。doctor 不代替實際 GUI 啟動與 STEP 驗收|

### 1.6.0 驗證紀錄

- 環境為 Windows 11、Ryzen 9 3900X、32 GiB、GCC 16.2 UCRT64、Release、Qt 6.12.1。以已鎖定 gitlink 的隔離主程式來源建置，工具鏈和相依套件留在專案建置目錄。Luna Swarm 0.2.0 的 22 個 GPT-6 Luna High 工作均完成，用於設計及演算法檢查。
- PASS · Qt 與 OCCT23 版 58/58，無 Qt 與無 OCCT 版 53/53。C++ 及 JavaScript deterministic 檢查、改動檔案格式檢查通過。使用本機 clang-format 23.1.7。根目錄測試組態關閉，[主視窗測試](src/guitests/TestMainWindow.cc) 另以啟用 GUI 測試的定義做語法編譯，未執行該套件。
- [CLI 效能對照](agent/tests/cli-benchmark.cjs) · 同主機及分壓器專案，暖機後交錯啟動新程序各 20 次。每次要求 2.5 V 並逐項比較完整 JSON。基準與本版 p50 各為 26.26 和 26.50 ms，p95 各為 27.41 和 27.81 ms。執行檔為 36,606,976 與 37,144,576 bytes。樣本未顯示加速，不能推估大型板件效能。
- 獨立視覺複審 PASS · 比較原生主視窗的浮動、停駐、深色、錯誤與衝突畫面。構圖 4/5（停駐後 3D 視窗較窄）、字體 4/5（軸標可讀但偏小）、色彩 5/5（標題與深色狀態清楚）、間距 4/5（可收合元件欄）、互動 5/5（違規停用套用）、用途 5/5（路由與 40 µs 波形可完整檢視）。按權重 20、15、20、15、15、15 計算為 90/100，未見重大缺陷。

## 1.5.0 共享工作區、走線、暫態與實體

本版以 [1.4.0 aaafcb2](https://github.com/stevenke1981/openscad/commit/aaafcb26b03ec02e4485c08764338d73abb40f0a) 為基準，先重跑 40/40。下表的 PASS 僅涵蓋指定案例。1.4.0 段落保留當時的限制與測量，現況以本節為準。入口見 [Live 操作說明](agent/LIVE.md)、[範例](agent/examples/transient.json) 和 [Skill](agent/skills/openscad-live/SKILL.md)。

|優先與參考能力|目前實作|驗收證據與結果|待補項目|
|---|---|---|---|
|P0 · Qt 工作區|選配 Qt 6 Widgets、可嵌入的 `OpenSCAD::EDAPanel`、獨立 `openscad-eda-qt`。顯示原理圖與 PCB、元件欄位、預覽、套用、復原與重做|PASS · [Qt](agent/tests/qt.cc) 實際改值與衝突處理，[跨程序](agent/tests/qt_sync.cc) 以鍵盤輸入、Space、Tab 提交|未改動主線 OpenSCAD 選單。互動走線與波形操作在網頁版。完整主線與 Forma3D 嵌入 NOT_RUN|
|P0 · GUI 與 MCP 雙向同步|同一目錄內的版本化專案，系統鎖與原子替換。MCP 訂閱 `openscad://live`，Qt 與瀏覽器自動更新|PASS · Qt 提交後 MCP 在 stdin 閒置時收到通知，MCP undo 後 Qt 回到 1 kΩ。[live](agent/tests/live.cc)、[並行寫入](agent/tests/live-sync.cjs) 驗證過期拒絕、損壞檔保留、預覽靜默及取消訂閱|本機輪詢，可能合併連續通知。無跨主機協作、分支合併或硬即時保證|
|P2 · KiCad / Altium 推擠走線|以新線為固定障礙，對其他網路尋找保留端點的折線，支援鎖線、位移界線、整批 DRC|PASS · [整合案例](agent/tests/shove_integration.cc) 修改 t2，推動 t1，兩端仍對齊 V1.1 與 R1.1，鎖定的 t3 逐欄不變。[單元測試](agent/tests/shove.cc) 另驗位移上限與異層|有界搜尋，可能拒絕可行解。沒有連續拖曳推擠或差分對|
|P2 · 換層放孔|以 mm 座標選取中間點，一次提交兩段走線與貫穿孔|PASS · [layerchange](agent/tests/layerchange.cc) 四層板 1 → 4、錯誤鑽徑、單層拒絕。[瀏覽器](agent/tests/route-browser.cjs) 實際點選 (24, 20) mm 放孔|盲孔、埋孔、多次連續換層|
|P2 · 自動佈線|單網兩焊盤、單層 A*，避開異網銅箔、焊盤、過孔與板邊，限制格點及幾何工作量|PASS · [autoroute](agent/tests/autoroute.cc) 繞障、離格端點、重走線、過寬及版本衝突|整板協同佈線、自動換層、長度匹配|
|P1 · ngspice 非線性暫態|R/C/V/I/D、簡化三端 MOSFET 與 BJT，Newton 阻尼、步長加倍誤差估計、脈波邊界、固定輸出格點、波形游標與 JSON|PASS · [RC 與失敗案例](agent/tests/transient.cc)、[ngspice 47](agent/tests/transient_crosscheck.cc) NPN 和 NMOS 各 80 點。電壓容許 0.12 V 加自研值的 4%，最大 KCL、KVL 門檻 20 µA、20 µV。範例接受 172 步、拒絕 2 步|PNP、PMOS 交叉驗證 NOT_RUN。暫態分析使用獨立元件陣列，原理圖仍限兩端元件。缺寄生電容、電荷儲存、廠商參數與大型稀疏矩陣|
|P3 · FreeCAD 實體與 STEP|OCCT23 SDK 建立標稱封裝與引腳 B-Rep，扣除焊盤孔、過孔和指定安裝孔。STEP 回讀比較實體數、有效性及體積|PASS · [mechanical](agent/tests/mechanical.cc) 驗證四種兩端封裝、1.8 mm 銅環使用 1.0 mm 鑽孔，以及 3.2 mm 孔移除 π × 1.6² × 1.6 mm³|非廠商實測模型。TO_92、DIP_8 整機測試 NOT_RUN。額外機構孔不會寫入 Excellon|
|P0 · CLI / MCP 工具一致性|共享 API、help、doctor、Skills。CLI 依指令決定是否搜尋外部程式，MinGW Release 移除 CLI 符號表|PASS · [傳輸](agent/tests/studio-transport.cjs) 比對 35 個工具、17 組請求、5 次原有檔案發布通知。另測新 live 通知|大型板、常駐 MCP 吞吐量與跨平台效能 NOT_RUN|

### 1.5.0 驗證環境

- Windows 11 x64、Ryzen 9 3900X、32 GiB、GCC 16.2、Ninja、OpenSCAD 2021.01、ngspice 47。UCRT64 Qt 6.12.1、OCCT23Geometry 與 OpenCASCADE SDK 的 Release 組態通過 49/49 項 CTest。無 Qt、無實體後端組態通過 47/47 項，後端缺席時只驗證明確拒絕。Linux、macOS 與 MSVC 為 NOT_RUN。
- [效能測試](agent/tests/cli-benchmark.cjs) 以相同的 2.5 V 分壓器執行 `eda solve`，完整 JSON 逐次比對。兩版各暖機一次後交錯啟動 20 個新程序，未設 OPENSCAD_BIN 和 NGSPICE_BIN。1.4.0 → 1.5.0 的中位耗時為 28.79 → 25.05 ms，P95 為 30.36 → 26.63 ms。CLI 大小為 51,117,089 → 36,606,976 bytes。數值包含程序啟動與輸出擷取。
- 獨立程式與畫面複查通過。初版 Qt 標題對比與右側板框裁切、網頁錯誤狀態殘留已修正。Qt 使用 offscreen 外掛，桌面原生視窗管理與多螢幕 NOT_RUN。Chrome 以無頭模式執行 [Studio](agent/tests/studio-browser.cjs) 和 [進階操作](agent/tests/route-browser.cjs)。下表六項皆 4.5/5，依權重計算 90/100，未發現阻擋操作的缺陷。

|畫面評分項目|權重|觀察及證據|
|---|---:|---|
|構圖與層次|20|1160 × 740 Qt 原理圖能同時看到選取元件與線路，930 × 650 板框完整|
|文字可讀性|15|標題與版本改用淺色，節點名稱與折線分開|
|色彩與對比|20|異層線路和過孔可區別，失敗狀態清除舊的綠色通過提示|
|間距與細節|15|暫態圖刻度、取樣游標、殘差與匯出控制同時可見，機構欄位可捲動|
|互動與回饋|15|Tab、Space、Enter、滑鼠放孔與舊版本拒絕，錯誤後可復原|
|用途符合度|15|檢視實際腳位、走線、暫態資料與 STEP 回讀值，預覽與提交有明確區別|

## 版本與架構

- 1.4.0 的基準為 [Agent 1.3.0 db67c0e](https://github.com/stevenke1981/openscad/commit/db67c0e07c9317301285cf46703590ba648eed78)，重跑 33/33。1.4.0 增加 7 項，Release 含 OCCT23 SDK 與原生無 SDK 兩組各通過 40/40。這是選定組態的 CTest 成績，沒有把未驗證的參考產品能力列入通過項目。
- 既有 OpenSCADLibInternal 與 OpenSCADExe 使用 C++17，MSVC 設定為 C++20。Qt6 GUI 與 CSG 維持主線。新增功能限於獨立 [agent](agent/CMakeLists.txt) 的 C++23 目標。核心不連結 Qt。
- 由 [專案快照](agent/EDA.md) 重播電路編輯，透過 [接線圖](agent/eda/connectivity.cc) 展開網路，再衍生 [PCB](agent/eda/layout.cc)、網表和求解資料。OpenSCAD 只處理幾何。顯示網格不回寫網路。CLI、MCP 共用 Session，外部 C++ 程式可直接連結 `OpenSCAD::EDA`。舊有單項工具繼續接受原格式。
- 操作入口見 [範例](agent/examples/eda-create.json)、[預覽批次](agent/examples/eda-preview.json)、[完整操作](agent/EDA.md) 與 [Skill](agent/skills/openscad-eda/SKILL.md)。[Studio 操作](agent/STUDIO.md) 和 [Studio Skill](agent/skills/openscad-studio/SKILL.md) 說明新增六個工具。沒有新增只能經 GUI 完成的設計操作。

## 1.4.0 的六項交付

以下 PASS 只涵蓋列出的驗收案例，各項對標仍有缺口。GUI 是本機瀏覽器工作區，C++23 服務和命令列都呼叫同一套工具。用戶明確儲存快照後才能跨工作區交換變更。

|模組及優先|參考能力|本次驗證及證據|仍缺少的功能|本次案例|
|---|---|---|---|---|
|Studio · P0|跨視圖工作區|[瀏覽器測試](agent/tests/studio-browser.cjs) 實際操作新建、拖曳、Apply、Undo、Redo、分析、封裝、機構及錯誤回復。[傳輸測試](agent/tests/studio-transport.cjs) 核對 30 個工具、12 組 CLI/MCP 請求、roots/list 與 5 次發布通知|未嵌入 Qt 或 Forma3D，無多人即時同步|PASS|
|原理圖 · P1|KiCad 互動編輯|[editor](agent/tests/editor.cc) 檢查 XY 成對、座標限值與版本。空白頁放 V、R、接地和 3 條線後通過檢查。拖曳保留網路|扁平視圖，尚缺分頁、母線、任意折線及多腳符號編輯|PASS|
|走線 · P2|KiCad、Altium 手動走線|[routing](agent/tests/routing.cc) 檢查正交、45°、格點。另用[真實核心](agent/tests/studio.cc) 和 GUI 修改 t2，0.1 mm 違反最小線寬時禁止 Apply|一次一條，缺推擠、互動換層放孔及覆銅顯示|PASS|
|元件庫 · P2|KiCad 元件與封裝對應|[catalog](agent/tests/catalog.cc) 搜尋、版本化增改刪、驗證型別和模型、重複 ID、擺放提案，GUI 匯入範本後可接線|v1 專案僅可放 R/L/C/V/I。自由符號繪製見元件編輯器，缺放入專案及供應商同步|PASS|
|進階 MNA · P1|ngspice 非線性 DC|[nonlinear](agent/tests/nonlinear.cc) 含奇異矩陣、迭代上限、電容開路、Shockley 參數。[實機比對](agent/tests/nonlinear_crosscheck.cc) 含 OP 與 0 至 5 V、0.5 V 間隔的 11 點掃描|27 °C 二極體，稠密矩陣。未驗證非線性暫態、AC 小訊號、MOS 或 BJT|PASS|
|機構 · P3|FreeCAD 實體、Altium ECAD/MCAD|[mechanical](agent/tests/mechanical.cc) 旋轉零件相交、過孔禁入區及 SDK 缺席。完整 SDK 的 48 × 36 mm 分壓板、3 個元件包絡與 56 × 44 × 24 mm 殼體回讀 5 個有效實體，體積差 0 mm³。9 mm 殼深遭攔截|包絡約束。未切削實際鑽孔、建立焊銅及倒圓角，也未以第三方 CAD 交叉驗收|PASS|

### 專項驗收

- Windows 11 x64、GCC 16.2、Ninja、OpenSCAD 2021.01、ngspice 47。兩種組態皆有 40 項非空測試。無 SDK 時只驗證清楚回報 unavailable。完整建置另在安裝目錄執行瀏覽器和 CLI/MCP 測試。兩項皆 PASS。完整主線 Qt、Linux、macOS 與 MSVC 為 NOT_RUN。
- 非線性 OP 與掃描比對容許 0.5 mV 加相對 3e-5。另以歐姆定律與 Shockley 方程核對電流，容許 3e-8 A 加相對 3e-5。求解器自身門檻為 KCL 1e-10 A、支路 KVL 1e-8 V。若無法收斂，整批失敗且不發布部分結果。
- GUI 由 Playwright 使用 Chrome 驗證 1280 × 800、800 × 600 及 390 × 844。初版窄螢幕溢位和覆蓋已修正，次版重跑無橫向溢出。獨立覆核確認 45° 格點修正、衝突阻擋及小螢幕配置。畫面可由上述測試重建。
- 視覺評估 94/100。構圖 5/5，圖面居中且檢查區獨立。文字 4/5，手機標籤較小。色彩 5/5，選取、銅箔及違規可區分。間距 4/5，窄視窗的設定區需捲動。互動 5/5，焦點、無結果、草稿、錯誤攔截及還原皆有測例。用途 5/5，圖面與明確節點及實際走線資料相符。權重依序為 20、15、20、15、15、15。
- 效能以同一台機器、相同快照、同一 eda solve 指令和 2.5 V 結果核對。含啟動時間，各預熱一次後交替執行 20 次，P95 取第 19 筆。1.3.0 的中位數與 P95 為 14.25、14.99 ms，1.4.0 完整 SDK 版為 17.88、18.78 ms。中位數增加 3.63 ms，約 25.5%。這是命令整體延遲，尚未分離載入與求解開銷。新增 nonlinear 範例為 16.51、18.85 ms，含殼 STEP 回讀為 108.63、109.78 ms。後兩者無同功能舊版基準。

## 判讀

PASS 限表列條件。PARTIAL 表示有可執行子集且仍有缺口。NOT_RUN 表示沒有相應驗證。BLOCKED 表示列出的依賴未具備。優先欄是實作順序，與測試狀態分開。

|優先|參考功能|目前行為與範圍|證據|缺口與下一個驗收點|狀態|
|---|---|---|---|---|---|
|P0|共用 EDA 模型|版本 1、mm、度、電氣 SI、穩定物件 ID、來源與事件記錄|[project](agent/tests/project.cc) 拒絕版本與單位錯誤，重開檔核對|跨版本遷移與大型設計壓力資料尚缺|PARTIAL|
|P0|可審閱批次編輯|副本預覽、同版次套用、Undo/Redo、分岔、拒絕過期與半套用|[project](agent/tests/project.cc) 變更 R2、同批故障、undo 後分岔|只保證指定快照與單一寫入者，多人合併另驗|PASS|
|P0|無 GUI 整合|獨立 CMake 函式庫，JSON 值呼叫，30 個 MCP 工具與同名 CLI，help、doctor、session 訂閱|[API](agent/eda/project.h)、[MCP](agent/tests/mcp.cc)、project。外部 CMake consumer 輸出 2.5 V|尚無 ABI 相容承諾、Forma3D 外掛或 Qt 編輯器|PARTIAL|
|P0|既有應用相容|原 Agent renderer、模型、製圖、電子工具及 CLI 測試保留|[render](agent/tests/render.cc)、[P0](agent/tests/p0.cmake)、[P1](agent/tests/p1.cc)、[drawing](agent/tests/drawing.cc)|完整 OpenSCAD 主線 GUI 建置及測試未跑|PARTIAL|
|P1|[KiCad 接點及階層](https://docs.kicad.org/9.0/en/eeschema/eeschema.html)|具名接點、導線、兩端腳位、子頁與明確父頁 port，跨頁展開|[connectivity](agent/tests/connectivity.cc) 含階層、名稱衝突與斷線|缺重複頁實例、匯流排、多腳元件專案編輯、分頁繪圖|PARTIAL|
|P1|符號、網表、ERC|電路導出 SVG 和 .cir，重複參照、地、回路與短路檢查|[schematic](agent/tests/schematic.cc)、[erc](agent/tests/erc.cc)、[netlist](agent/tests/netlist.cc)|目前 SVG 是平面網路圖，缺自由佈線、引腳方向矩陣及規則豁免|PARTIAL|
|P1|[ngspice 基礎線性分析](https://ngspice.sourceforge.io/docs.html)|獨立複數 MNA，R/L/C/V/I，OP、DC、AC、固定步長 backward Euler，奇異或殘差失敗即停止|[mna](agent/tests/mna.cc) 分壓、RC、RL、奇異網路，[crosscheck](agent/tests/crosscheck.cc) 實際 ngspice|以小電路為界，稀疏大型求解待實作。適應步長見 1.5.0|PASS|
|P1|[LTspice 波形與分析](https://www.analog.com/en/resources/design-tools-and-calculators/ltspice-simulator.html)|游標、複數幅相、單位、CSV、JSON、離線互動 HTML|[samples](agent/tests/samples.cc)、[waveform](agent/tests/waveform.cc)，實測游標、縮放與鍵盤重設|沒有 LTspice 執行對照，缺雙游標、運算式及多軸比較|PARTIAL|
|P2|[KiCad 封裝與元件庫](https://www.kicad.org/about/kicad/)|既有六個示範封裝、焊盤、幾何尺寸、符號類型與 placement 對應|[footprints](agent/tests/footprints.cc)、[layout](agent/tests/layout.cc)、[enclosure](agent/tests/enclosure.cc)|自訂符號與封裝見元件編輯器。缺大規模料號管理、放入專案及供應商 3D 裝配模型|PARTIAL|
|P2|[PCB 佈局與層疊](https://docs.kicad.org/9.0/en/pcbnew/pcbnew.html)|矩形板框、焊盤、貫孔、走線、矩形平面避空，單層或 2/4/6/8 層|[multilayer](agent/tests/multilayer.cc)、[pcb](agent/tests/pcb.cc)、四層製造回讀|缺自由多邊形、局部重灌、盲埋孔與介質層材料|PARTIAL|
|P2|雙向同步|元件衍生焊盤網路，references 依 placement ID 反註記，上下游預覽與復原|[project](agent/tests/project.cc) R2 改 R7 保持網路，layout 拒絕另塞 nets|缺完整 ECO、差異合併、衝突 UI|PARTIAL|
|P2|手動走線與 DRC|依 ID 增改折線，預覽 DRC，短路、未接、線寬、間距、孔徑、板邊、網路類別最小線寬|[drc](agent/tests/drc.cc)、[layout](agent/tests/layout.cc)、project 拒絕未知網路與過細走線|推擠與單網自動佈線見 1.5.0，缺每類間距矩陣|PARTIAL|
|P3|[Altium ECAD/MCAD 變更交換](https://www.altium.com/documentation/altium-codesigner)|case 以安裝高度、壁厚和間隙產生 SCAD，fit 讀回數字欄位，給出板框提案|[enclosure](agent/tests/enclosure.cc)、[project](agent/tests/project.cc) 確認提案不改原檔，過低上蓋回報|支援生成檔的固定參數區。缺任意 CSG 追蹤、連接器開口與精確實體干涉。固定孔僅底層 enclosure API 測試，尚未貫穿專案製造流程|PARTIAL|
|P3|[glTF 2.0 展示](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html)|OpenSCAD → STL → GLB，公尺、Y 朝上、邊界盒置中，單面板依高度著色|[render](agent/tests/render.cc) 與 Blender 5.2.1 回讀 6,200 面、48 × 36 × 6.42 mm|缺即時增量更新、精確材質與零件階層|PARTIAL|
|P3|[FreeCAD 參數化實體與組裝](https://www.freecad.org/features/)|OCCT23Geometry 負責線段。另一套 SDK 執行實體布林運算、STEP 匯出與回讀|[mechanical](agent/tests/mechanical.cc)、[geometry](agent/tests/geometry.cc) 與下列機構測試|標稱封裝與孔洞見 1.5.0，缺零件階層、公差裝配與廠商實體|PARTIAL|
|P4|[Gerber](https://www.ucamco.com/en/gerber/downloads)、Excellon|解析自有輸出的公制 4.6 子集、光圈、平面輪廓、極性、鑽孔|[readback](agent/tests/readback.cc) 拒絕篡改及不支援指令，project 比對四層與平面|缺獨立 CAM 對照、阻焊、鋼網、絲印與實廠測試|PARTIAL|
|P4|BOM、Pick & Place|參照、封裝、值、XY 與旋轉 CSV，整包發布和回讀|[project](agent/tests/project.cc) 末檔碰撞回滾，[readback](agent/tests/readback.cc) 數量與欄位|缺底面鏡像、DNP、料號替代與生產線座標校正|PARTIAL|
|P4|半導體模型|既有獨立 spice 工具與 D/Q/M 模型、廠商參數擬合|[vendor](agent/tests/vendor.cc)、[來源與限制](agent/vendor/SOURCES.md)、[solver](agent/tests/solver.cc)|缺版本化專案中的多腳連接、模型曲線驗證。自研 MNA 新增二極體 DC，尚無完整電晶體曲線|PARTIAL|
|P4|容差、溫度、混合訊號|尚未建立分析批次與基準資料|無|逐一建立可重播角落條件、溫度模型、事件與類比時間對齊測試|NOT_RUN|
|後續|差分線、阻抗、EMC、SI/PI、熱分析|未納入首版驗收|無|各自建立層疊、量測及場解算參考資料|NOT_RUN|
|獨立路線|[IC、RTL、半導體製程](IC_EDA_ROADMAP.md)|與 PCB 分開規劃|無|先定義 RTL 模擬、綜合與等價性測試，再評估製程資料、晶片佈局及簽核工具|NOT_RUN|

## 可重現基準

在 Windows 11 x64、Ryzen 9 3900X、32 GiB、GCC 16.2、CMake 4.4.2、Ninja、OpenSCAD 2021.01、ngspice 47 執行。保留同一批原有案例的成功條件。先以基準 commit 建置，再在獨立建置目錄重跑新版。下列命令沿用本機設定，其他機器請代入對應絕對路徑。

```powershell
cmake -S agent -B build/agent -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DOPENSCAD_AGENT_OCCT23=ON "-DCMAKE_PREFIX_PATH=F:/OCCT23/build/installed-geometry;F:/OCCT23/build/sdk" "-DOpenCASCADE_DIR=F:/OCCT23/build/sdk" "-DOPENSCAD_TEST_EXECUTABLE=F:/openscad/build/runtime/openscad-2021.01/openscad.exe" "-DNGSPICE_TEST_EXECUTABLE=F:/openscad/build/p0/Spice64/bin/ngspice_con.exe"
cmake --build build/agent -j 6
ctest --test-dir build/agent --no-tests=error --output-on-failure
```

確認清單包含 agent-nonlinear_crosscheck、agent-crosscheck、agent-solver 和 agent-render。缺依賴時 CMake 會略過部分測試，請標記 NOT_RUN。切換至原生幾何後端時在另一個建置目錄設定 `-DOPENSCAD_AGENT_OCCT23=OFF -DCMAKE_DISABLE_FIND_PACKAGE_OpenCASCADE=TRUE`。

### 誤差與失敗條件

- 5 V、兩個 1 kΩ 分壓，工作點 2.5 V。R2 改為 2 kΩ 後量得 3.33333333333333 V，最大 KCL 殘差 4.34 × 10⁻¹⁹ A，支路 KVL 殘差 0 V。還原與重做得到 2.5 V、3.33333333333333 V。
- 求解器逐列檢查矩陣殘差，門檻為 1e−12 加 1e−9 乘上該列的量值尺度。矩陣奇異、非有限解或超出工作上限即回報錯誤。
- ngspice 對照涵蓋分壓 OP、6 點 DC、5 點 RC AC 與 100 點 RC 暫態。OP 與 DC 電壓絕對誤差限 1e−10 V。AC 幅值門檻 1e−8 加相對 1e−8，相位絕對項 1e−6 度。脈衝採 1 ns 上升時間，適應步長輸出內插至 10 µs 固定網格。暫態對解析值容許 25 mV 加 1%，兩求解器之間容許 35 mV 加 1%。這些門檻只適用於上述試題。

### 歷史命令列延遲（1.2.0 與 1.3.0）

同一個 5 V、兩顆 1 kΩ 分壓器，交替順序，每組預熱 1 次後量 20 次，含程序啟動及 JSON 回傳，每次核對 2.5 V。P95 採排序第 19 筆。基準與新版沿用 simulate 的輸入相同。新增模式以同電路另列，不推論其他 EDA 產品或大型板的速度。

|Windows Release|中位數 ms|P95 ms|
|---|---:|---:|
|2c87a4e simulate|8.80|9.21|
|1.3.0 simulate|9.18|9.59|
|1.3.0 mna|9.16|9.65|
|1.3.0 eda solve 含快照重播與 ERC/DRC|10.50|10.98|
