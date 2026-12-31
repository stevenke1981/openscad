// Apply to an isolated checkout of ESP USB Bridge at the documented revision.
const path=require("node:path"), fs=require("node:fs"), assert=require("node:assert/strict");
const root=path.resolve(process.argv[2]), main=path.join(root,"main");
const commit=require("node:child_process").execFileSync("git",["-C",root,"rev-parse","HEAD"],{encoding:"utf8",windowsHide:true}).trim();
assert.equal(commit,"3daa620d231451be6c82a304d9bc57bddd4fb1a8");
function edit(name,from,to){
  const file=path.join(main,name),src=fs.readFileSync(file,"utf8").replaceAll("\r\n","\n");
  if(src.includes(to)||src.replace("esp_driver_uart esp_driver_usb_serial_jtag esp_adc esp_driver_i2c fatfs sdmmc esp_driver_sdspi","esp_driver_uart").includes(to))return;
  assert.ok(src.includes(from),name);
  fs.writeFileSync(file,src.replace(from,to));
}
edit("main.c","void app_main(void)\n{","// Modified for Rescue C: sample MODE before USB or debug pins are enabled.\nextern void rescue_start(void);\nvoid app_main(void)\n{\n    rescue_start();");
edit("CMakeLists.txt",'idf_component_register(SRCS "main.c"','# Modified for Rescue C, IDF 5.5.3\nlist(APPEND dependencies esp_driver_spi esp_driver_uart)\nidf_component_register(SRCS "main.c" "rescue.cpp"');
const cm=path.join(main,"CMakeLists.txt");
for(const file of ["panel.hpp","policy.hpp","backup.hpp"])fs.copyFileSync(path.join(__dirname,file),path.join(main,file));
const marker="\n# Single board USB transport\n";
let content=fs.readFileSync(cm,"utf8").split(marker)[0].replace("esp_driver_uart esp_driver_usb_serial_jtag esp_adc esp_driver_i2c fatfs sdmmc esp_driver_sdspi","esp_driver_uart");
{
  content=content.replace("esp_driver_spi esp_driver_uart)","esp_driver_spi esp_driver_uart esp_driver_usb_serial_jtag esp_adc esp_driver_i2c fatfs sdmmc esp_driver_sdspi)");
  content+=marker+"target_compile_definitions(${COMPONENT_LIB} PRIVATE RESCUE_SINGLE=1)\n";
}
fs.writeFileSync(cm,content);
fs.copyFileSync(path.join(__dirname,"rescue.cpp"),path.join(main,"rescue.cpp"));
