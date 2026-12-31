// All drawings are generated from the same snapshot as the copper files.
const fs=require("node:fs"),assert=require("node:assert/strict");
const model=JSON.parse(fs.readFileSync("project.json"));
const {parts,pads,traces,labels}=model;
const list=Object.values(parts);
let s;
const ink="#122c40",teal="#006c66",pale="#e0f0ed",gold="#ffda84",red="#ac3b0b",white="white";
function box(x,y,w,h,c,r=0){s+='<rect x="'+x+'" y="'+y+'" width="'+w+'" height="'+h+'" rx="'+r+'" fill="'+c+'"/>'}
function text(x,y,t,z=20,c=ink,b=500,a="start"){s+='<text x="'+x+'" y="'+y+'" font-size="'+z+'" fill="'+c+'" text-anchor="'+a+'" font-weight="'+b+'">'+t+'</text>'}
function mid(x,y,t,z=20,c=ink){text(x,y,t,z,c,700,"middle")}
function line(points,c=teal,w=3){s+='<polyline points="'+points.map(p=>p.join(",")).join(" ")+'" fill="none" stroke="'+c+'" stroke-width="'+w+'" stroke-linejoin="round"/>'}
function dot(x,y,r,c){s+='<circle cx="'+x+'" cy="'+y+'" r="'+r+'" fill="'+c+'"/>'}
const names=[];
function begin(t,sub){
 s='<svg xmlns="http://www.w3.org/2000/svg" width="1960" height="1380" font-family="Microsoft JhengHei,Noto Sans TC,Arial,sans-serif">';
 box(0,0,1960,1380,"#f6faf9");box(0,0,1960,123,ink);
 text(52,58,t,37,white,700);text(52,97,sub,22,"#a7dfdb");
 text(1906,59,"RESCUE    /    C",31,gold,650,"end");text(1906,95,"ESP32-S3    •    "+String(names.length+1).padStart(2,"0"),21,white,600,"end");
}
function emit(n){
 line([[52,1309],[1908,1309]],"#c1d3d0",2);
 text(52,1353,"工程樣板    •    尚未實機驗證    •    更換電壓、晶片或跳線前請先斷電",21,red,650);
 text(1908,1353,"140 × 50 mm    /    FR-4    /    4L    /    1.6 mm",20,ink,500,"end");
 fs.writeFileSync(n+".svg",s+"</svg>\n");names.push(n);
}
function board(x,y,m,layer=0){
 const X=a=>x+m*a,Y=b=>y+m*(50-b);
 box(x,y,140*m,50*m,layer?ink:"#07564f",7);
 if(layer)for(let t of traces.filter(t=>t.layer===layer))line(t.pts.map(([a,b])=>[X(a),Y(b)]),layer===1?"#5ce1bd":"#ffb471",t.width*m);
 for(let [k,p] of Object.entries(pads)){
  if(layer===4&&!p.d)continue;
  if(!layer&&k.startsWith("@"))continue;
  if(p.d){dot(X(p.x),Y(p.y),p.w*m/2,gold);dot(X(p.x),Y(p.y),p.d*m*.45,ink)}
  else box(X(p.x-p.w/2),Y(p.y+p.h/2),p.w*m,p.h*m,layer?gold:"#ccdadd")
 }
 if(layer)return;
 for(const q of list){
  let a=X(q.x),b=Y(q.y),w=q.w*m,h=q.h*m,r=q.ref;
  const body=(col,k=1)=>box(a-w*k/2,b-h*k/2,w*k,h*k,col,3);
  if(r==="U1"){
   body("#122c3e",.94);box(a-8*m,b-5.6*m,16*m,17.7*m,"#c0cdd4",5);
   mid(a,b+5,"U1",20);mid(a,b+42,"ESP32-S3",24);mid(a,b+77,"WROOM-1",20);
   for(let i=0;i<8;i++)line([[a+(i*1.67-7)*m,b-(i%2?11:7)*m],[a+(i*1.67-7)*m,b-(i%2?7:11)*m],[a+(i*1.67-5.33)*m,b-(i%2?7:11)*m]],gold,3)
  }else if(r==="DS1"||r==="SD1"||r==="X1"){
   body(r==="X1"?"#182f37":"#1a4159",.98);
   box(a-w*.4,b-h*.29,w*.8,h*.63,r==="SD1"?"#b8c7cc":"#081f2e",8);
   mid(a,b-16,r==="DS1"?"DS1    SSD1306":r==="X1"?"X1   SOIC8":"SD1   microSD",23,r==="SD1"?ink:white);
   mid(a,b+33,r==="DS1"?"NOR MV  1800":r==="X1"?"1.8 V   /   3.3 V":"3.3 V    SPI",23,r==="SD1"?ink:"#67e3cc");
   if(r==="X1"){dot(a-w*.43,b-h*.4,6,gold);text(a-w*.38,b-h*.38,"1",16,gold)}
   else for(let [k,p] of Object.entries(pads))if(k.startsWith(r+"."))dot(X(p.x),Y(p.y),7,gold);
  }else if(r==="J3"){body("#ccdbde");mid(a,b+4,"USB-C",19);box(a-4*m,b+3*m,8*m,m,ink,4)}
  else if(r.startsWith("SW")){body("#c8d4d7");dot(a,b,1.94*m,ink);mid(a,b+5,r,15,white)}
  else if(r.startsWith("J")||r.startsWith("TP")){
   body("#0e283a");
   for(let [k,p] of Object.entries(pads))if(k.startsWith(r+".")){dot(X(p.x),Y(p.y),9,gold);dot(X(p.x),Y(p.y),6,ink)}
  }else{
    body(r[0]==="R"?"#19272f":r[0]==="C"?"#e7b674":r==="F1"?"#95d464":"#0a1823",r[0]==="U"?.73:.65);
    if(r[0]==="U")mid(a,b+4,r,13,white)
  }
 }
 for(const [a,b,t] of labels)if(!["RESCUE","C","ESP32S3","OLED","SOIC8","SD","1","U2","U3","U4","U5","U6","U7","USB","PWR"].includes(t)&&a<108)text(X(a),Y(b),t,14,white,700);
 mid(X(45),Y(19),"RESCUE   C",26,gold);mid(X(45),Y(16),"UART   JTAG   SWD",16,white);
 mid(X(72.5),Y(27),"TXU0304",15,gold);
 for(const [k,p] of Object.entries(pads))if(/^(U[1-7]|D1)\.1$/.test(k))dot(X(p.x-p.w/2-.38),Y(p.y),3.4,gold)
}
begin("單板救援器    /    元件配置","元件面向上    •    U1 天線朝上並伸出板緣 6 mm    •    J3 USB-C 朝下    •    圖中未安裝短路帽");
board(56,254,13.2);
function card(x,y,w,title,rows){
 box(x,y,w,273,pale,7);text(x+24,y+43,title,27,teal,700);
 rows.forEach((v,i)=>text(x+24,y+90+i*37,v,21))
}
card(56,991,580,"01   ESP / ARM",["J1 + JP1    UART 備份及還原","J2 + JP2    JTAG 或 CMSIS-DAP SWD","外部目標獨立供電，限 3.3 V","SW1、SW2 控制目標板","SW3、SW4 控制探針"]);
card(663,991,626,"02   SPI NOR",["X1 為板載 1:1 SOIC8 轉 DIP8 測試座","JP3 左 M 選取 NOR，右 W 只在寫入時接通","JP4 以中央腳選左 1.8 V 或右 3.3 V","JP5 允許韌體供電。拔除 JP4 可斷開供電路徑","裝入前先核對晶片額定電壓及第 1 腳"]);
card(1316,991,586,"03   離線備份",["DS1   SSD1306 128 × 64，畫面為示例","SD1   microSD 3.3 V SPI，使用 FAT32","SW5   按下後儲存 NOR 全片","回讀成功才將 TMP 改名為 BIN","請等 SAVED 完成再斷電取卡"]);
emit("assembly");
begin("PCB    /    銅箔與鑽孔","從元件面看 L1 與透視 L4    •    L2 接地平面    •    L3 為 3.3 V    •    精確尺寸以 Gerber 和鑽孔檔為準");
for(let i=0;i<2;i++){
 text(65,163+575*i,i?"L4     背面訊號":"L1     元件面訊號",23,teal,650);board(67,181+575*i,10.52,i?4:1)
}
text(1610,219,"設計資料",27,teal,700);
for(const [i,t] of ["81 個元件位號",model.report.pads+" 個焊盤及孔圖形",model.report.holes+" 個孔位","含 USB-C 鍍槽 4 個","最小外層異網間距",model.report.min_gap+" mm","單位為 mm","原點為左下角","雙面圖不作底片使用"].entries())text(1610,282+i*53,t,21);
emit("routing");
begin("貼裝索引    /    81 個位號","方框中心對應 bom.csv 元件中心    •    以左下角為原點，頂視圖，單位 mm    •    金點為接頭或 IC 第 1 腳");
box(55,268,1848,660,ink,5);
for(let i=0;i<=140;i+=10){
 const x=55+i*13.2;line([[x,268],[x,928]],"#2c4758",1);mid(x,996,i,18)
}
for(let j=0;j<=50;j+=10){
 const y=928-j*13.2;line([[55,y],[1903,y]],"#2c4758",1);mid(27,y+6,j,17)
}
for(let p of list){
 const x=55+p.x*13.2,y=928-p.y*13.2;
 const w=p.w*13.2,h=p.h*13.2;
 const narrow=w<26&&h>28;
 box(x-w/2,y-h/2,w,h,p.ref.startsWith("R")?"#237660":p.ref.startsWith("C")?"#55442c":"#32607b",1);
 if(narrow)s+='<g transform="rotate(-90 '+x+' '+y+')">';
 const z=Math.min(Math.max(11,Math.floor((narrow?h:w)/(p.ref.length*.68))),Math.max(11,(narrow?w:h)*.85),21);
 mid(x,y+z*.37,p.ref,z,white);
 if(narrow)s+='</g>';
 if(/^(U|X|J|DS|SD|D)/.test(p.ref)){
  const first=pinsOfPart(p.ref);if(first)dot(55+first.x*13.2,928-first.y*13.2,4,gold);
 }
}
function pinsOfPart(r){return pads[r+".1"]||pads[r+".A1"]}
text(60,1074,"U1 朝上，X1 缺口朝上，JP4 中央為 SET。DS1、SD1 的第 1 腳都在左側。",25,teal,700);
text(60,1137,"U3、U4、U5、U6、U7 第 1 腳在左上。D1 的第 1 腳在左下。J3 金點標示 A1。",23);
text(60,1200,"方框是佈局審查用的名目尺寸。實際孔徑及焊盤請以 pads.csv、Gerber 和元件資料表複核。",22);
emit("locator");
const groups=new Map;
for(const q of list){
 const k=q.value+"|"+q.footprint;
 if(!groups.has(k))groups.set(k,[]);groups.get(k).push(q.ref);
}
let rows=[...groups].map(([k,rs])=>[rs.join(" "),rs.length,...k.split("|")]);
let csv=[["Ref","Qty","Value","Package"],...rows,["JP",10,"2.54 mm jumper","removable"],["PCB",1,"140 x 50 mm","FR4 4L 1.6mm"]].map(r=>r.join(",")).join("\r\n");
fs.writeFileSync("purchase.csv","\ufeff"+csv+"\r\n");
function table(x,y,w,h,cols,rows){
 rows.forEach((row,i)=>{box(x,y+h*i,w,h,i===0?ink:i%2?pale:white);
 row.forEach((v,j)=>text(x+cols[j],y+h*(i+.66),v,21,i===0?white:!j?teal:ink,j?500:700))})
}
for(let i=0;i<rows.length;i+=15){
 begin("採購 BOM    /    "+(i/15+1),"電阻使用 1%    •    陶瓷電容 X5R 或 X7R ≥ 10 V    •    另備 2.54 mm 短路帽 10 個及 USB-C 資料線");
 table(52,160,1856,65,[22,589,729,1290],[["元件位號","數量","規格","封裝"],...rows.slice(i,i+15)]);
 text(55,1260,"X1、DS1、SD1 需核對機構外形與腳序。X1 可用 1:1 DIP8 載座，DS1 與 SD1 採板上排針模組。",22,ink,600);emit("bom"+(1+i/15))
}
const all=new Set();
const pins=r=>Object.values(pads).filter(p=>p.name.startsWith(r+"."));
function symbol(r,x,y,w){
 let p=pins(r),q=parts[r];
 all.add(r);
 if(r==="U1")p=p.slice(0,41).sort((a,b)=>parseInt(a.name.split(".")[1])-parseInt(b.name.split(".")[1]));
 const n=Math.ceil(p.length/2),h=78+41*n;
 box(x,y,w,h,pale,7);text(x+19,y+31,r,23,teal,700);text(x+92,y+31,q.value,20,ink,650);
 if(p.length===2&&/^(R|C|SW|F)/.test(r)){
  const a=x+w/2,b=y+77;
  line([[a-81,b],[a-28,b]]);line([[a+28,b],[a+81,b]]);
  if(r.startsWith("C")){
   for(let d of [-1,1]){
    line([[a+7*d,b-16],[a+7*d,b+16]]);
    line([[a+7*d,b],[a+28*d,b]])
   }
  }else if(r.startsWith("SW")){
    dot(a-28,b,5,teal);dot(a+28,b,5,teal);line([[a-28,b],[a+19,b-18]])
  }else box(a-28,b-8,56,16,teal);
  for(let i=0;i<2;i++){let d=i?1:-1;mid(a+d*55,b-10,i+1,15);text(a+d*92,b+6,p[i].net,19,ink,600,i?"start":"end")}
 }else{
   const center=x+w/2;
   box(center-68,y+51,136,h-64,ink,4);
   p.forEach((a,i)=>{
    let left=i<n,d=left?-1:1,b=y+74+41*(left?i:p.length-1-i),num=a.name.split(".")[1].split("_")[0];
    mid(center+d*38,b+6,num,18,gold);
    line([[center+d*68,b],[center+d*104,b]]);dot(center+d*104,b,4,teal);
    text(center+d*114,b+6,a.net.startsWith("NC_")?"× NC":a.net,20,ink,650,left?"end":"start")
   })
 }
 return h+14;
}
const sheets=[
 ["主控、USB 介面及電源", [["U1"],["J3","D1","U2","F1"],["C1","C2","C3","C4","C5","R9","R10","R11"]]],
 ["除錯、USB 與啟動", [["J1","J2","JP1","JP2","JP3"],["R1","R2","R3","R4","R5","R6","R7","R8"],["R12","R13","R14","SW1","SW2","SW3","SW4","TP1"]]],
 ["燒錄座與電平轉換", [["U3","X1","JP4","JP5"],["C6","C7","C8","C9","R15","R16","R17","R18"],["U4","U5","U6","U7","TP5"]]],
 ["限流、穩壓及電壓量測", [["C10","C11","C12","C13","C14","C15","C16"],["R19","R20","R21","R22","R23","R24","R25","R26"],["C17","C18","TP2","TP3","TP4","SW5"]]],
 ["顯示與記憶卡", [["DS1","SD1"],["C19","C20","R27","R28","R29","R30","R31"],[]]]
];
for(const [i,[title,cols]] of sheets.entries()){
 begin("電路原理圖    /    "+title,"同名網路跨頁相連    •    數字為端子編號    •    U1 的 41 號裸焊盤含 9 區    •    NC 表示個別懸空");
 for(const [j,col] of cols.entries()){
   let y=149;
   for(const r of col)y+=symbol(r,51+624*j,y,605);
   assert(y<1318,title+" "+j+" "+y);
 }
 if(i===4){
   card(1300,150,603,"顯示及儲存模組",["DS1 腳序由左至右，GND 在左","I²C 0x3C，3.3 V，上拉 4.7 kΩ","SD1 使用 SPI，勿接 5 V 模組","SD 卡插入口須朝下緣並保留抽取空間","確認模組腳序後才焊接"]);
   card(1300,464,603,"類比量測",["ADC_EXT    IO1 量測 J1.6","ADC_MEM   IO2 量測 X1.8","兩組 47 kΩ 分壓與 100 nF 濾波","PWR    IO47 控制 U4.EN","OE    IO48 啟用 U3"]);
   card(1300,778,603,"電源路徑",["VBUS → F1 → VIN → U4 → LIMIT","LIMIT → U5 / U6 → JP4 → U7 → MEM","JP4 中央為 SET，只能選一側","U7 的 CE 接 VOUT 防倒灌","JP5 僅提供韌體許可"]);
 }
 emit("schematic"+(i+1));
}
assert.deepEqual([...all].sort(),Object.keys(parts).sort());
begin("操作接線    /    以目標板腳位為準","J1 與 J2 從上往下編號    •    3.3 V 共地    •    外接設備與 X1 燒錄座分開使用");
table(52,169,1856,82,[25,410,624,915,1197,1470,1650],[["介面","1","2","3","4","5","6"],["J1   ESP32","GND","IO0","IO3","IO1","EN","3V3"],["J1   ESP32-S3","GND","IO0","IO44","IO43","EN","3V3"],["J1   ESP32-C3","GND","IO9","IO20","IO21","EN","3V3"],["J2   ESP32 JTAG","GND","IO14 TMS","IO12 TDI","IO15 TDO","IO13 TCK","GND"],["J2   ARM SWD","GND","SWDIO","不接","不接","SWCLK","GND"]]);
table(52,714,1856,77,[25,420,663,970,1280,1620],[["工作模式","JP1","JP2","JP3 左 M","JP3 右 W","JP4 / JP5"],["UART","四列左右接","拔除","拔除","拔除","拔除"],["JTAG","拔除","四列左右接","拔除","拔除","拔除"],["SWD","拔除","第 1、4 列","拔除","拔除","拔除"],["X1 備份","拔除","拔除","接通","拔除","選壓 / 接通"],["X1 還原","拔除","拔除","接通","接通","選壓 / 接通"]]);
text(55,1255,"J2 需使用對應的 JTAG 或 SWD 版探針韌體。若要量測 J2 目標的電壓，只另接 J1.6 至 VTREF，保持 JP1 斷開。",22);
emit("pinout");
fs.writeFileSync("pages.json",JSON.stringify(names));
