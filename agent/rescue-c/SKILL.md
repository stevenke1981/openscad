---
name: openscad-rescue-c
description: Operate the local Rescue C ESP32-S3 console or its MCP server, plan wiring, check receipts, and verify board outputs.
---

Use an empty workspace directory. Start openscad-rescue doctor and openscad-rescue help. Use openscad-rescue --mcp for stdio or --gui --mcp for shared state. Initialize the MCP session, send notifications/initialized and call tools/list. Read rescue_status and rescue_plan before execution. Set string fields with rescue_set. GUI edits produce notifications/message. Confirm with rescue_status after reconnection.

Default target demo is a volatile 8192-byte example. A backup creates two matching copies in a fresh directory and receipt.json. Verify using a different output directory and the relative path to the original.bin. Consult rescue_history to find recent receipts. Never present demo data as a real device.

For authorized hardware, start with --hardware only after checking power and wiring. List ports using rescue_ports. For nor use rescue_sense and check the physical selector, device marking, measured voltage, active flag and W. J1 and J2 require independently powered 3.3 V targets. Only X1 supports 1.8 V. Use the matching JTAG or SWD probe profile. Do not connect more than one target.

Writes additionally require a separately authorized launch with --allow-write. Use a fresh verified backup, review original and image SHA-256 and target ID, and pass every setting explicitly to rescue_program. Never set W on a backup. Stop on mismatch or missing receipt. Never overwrite an existing backup. Neither the firmware nor this skill disables target security.

For offline manufacturing checks run board/fabricate.py followed by board/readback.py using the same new directory, then run board/sheets.cjs inside it. Do not set RESCUE_ROUTER unless deliberately regenerating the routes with the reviewed local binary. Keep output files and hardware captures outside version control.
