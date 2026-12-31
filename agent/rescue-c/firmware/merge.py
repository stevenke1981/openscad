"""Verify generated Kconfig, then merge a bootable probe image with esptool 5.7."""
from pathlib import Path
import hashlib
import subprocess
import sys

if not __debug__:
    raise RuntimeError("Enable assertions")
for profile in ("jtag", "swd"):
    build = Path(sys.argv[1]) / ("c" + profile)
    out = Path(sys.argv[2]) / ("RevC-" + profile + ".bin")
    config = (build/"config/sdkconfig.h").read_text()
    for item in ["DEBUG_PROBE_IFACE_"+profile.upper()+" 1", "BRIDGE_GPIO_LED1 17",
                 "BRIDGE_GPIO_LED2 18", "BRIDGE_GPIO_LED3 21", "ESP_MAIN_TASK_STACK_SIZE 10240",
                 "ESP_CONSOLE_SECONDARY_NONE 1", "IDF_TARGET_ESP32S3 1"]:
        assert "#define CONFIG_"+item+"\n" in config, item
    args = [sys.executable,"-I","-m","esptool","--chip","esp32s3"]
    chunks = {0:build/"bootloader/bootloader.bin",0x8000:build/"partition_table/partition-table.bin",
              0x10000:build/"bridge.bin"}
    for obj in [chunks[0],chunks[0x10000]]:
        status = subprocess.check_output(args+["image-info",obj], text=True)
        assert status.count("(valid)") >= 2 and "(invalid)" not in status
    merge = args+["merge-bin","--output",out]
    for addr,obj in chunks.items():
        merge.extend([hex(addr),obj])
    subprocess.run(merge,check=True)
    raw=out.read_bytes()
    for addr,obj in chunks.items():
        src=obj.read_bytes()
        assert src and raw[addr:addr+len(src)]==src
    print(profile,len(raw),hashlib.sha256(raw).hexdigest())
