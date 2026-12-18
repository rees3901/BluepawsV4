# BluePaws Home Hub — Wio Tracker L2 Pro

First hardware validation build for the enclosed Seeed Studio unit. See
[Seeed's pin table](https://wiki.seeedstudio.com/meshtastic_wio_tracker_l2_intro/),
[board support reference](https://github.com/spangap/hw-seeed-l2pro) and
[NV3031B controller reference](https://github.com/spangap/spangap-lcd/blob/main/esp-idf/src/lcd_ui/lcd_panel_nv3031b.cpp).

Build from this directory in an ESP-IDF 5.5.4 shell with `idf.py build`.
The target selects ESP32-S3, 16 MiB flash and 8 MiB octal PSRAM.
Use the complete flash set in build/flash_args for the first install.
Before replacing Meshtastic, export its configuration and make a verified
full flash backup. Keep that backup private. Do not reuse a previous COM port
without checking the attached board. No SD formatting is performed.

- LVGL renders the compact S3 interface at 480×320 and scales to 320×240.
  Verify orientation, RGB order, four touch corners and keyboard usability.
- Use a FAT32 microSD with the BluePaws road pack at
  /bluepaws/maps/layers/osm-road-100km/tiles/{z}/{x}/{y}.jpg.
  Stock Meshtastic map packs are not a substitute.
- UART1 listens for checksummed L76K RMC at 9600 baud. Check outdoors.
  The initial map centre is the existing S3 fallback, never a reported fix.
  The first valid fix recentres once. Fixes expire after ten seconds.
- RF counts authenticated reports addressed to this hub (hex 0020 by
  default). The SX1262 uses the UK profile in docs/protocol/TLV_PROTOCOL_V1_1.md
  with fixed 64-byte [BluePaws Data Payload v3](../../docs/protocol/DATA_PAYLOAD_V3.md)
  framing. This receiver excludes legacy, cloud-addressed, broadcast,
  ACK and configuration packets from the map. It does not transmit.
  To admit local markers add ignored main/collar_keys.inc entries of the
  form {numeric_id, {32 key bytes}}, one per collar. Use actual provisioned
  keys only. Collar percentage comes from valid reported SOC.
  Without SOC the screen shows voltage when available.
  The shared store rejects older observations during a session. No persistent
  replay protection, RF forwarding or downlinks in this build.
- Leave cloud sync disabled until the gateway identity and token are
  provisioned together. No demo collars or simulated battery. Speaker,
  mic and side buttons are pending hardware validation.

The ADS1115 at 0x48 reads AIN0 via the 2:1 divider enabled by P1.7.
Every five seconds the hub filters a burst of five conversions and smooths
the voltage. After 15 seconds without valid data the indicator clears.
Settings > Info shows millivolts. Compare against a meter on a rested cell
before relying on the estimate. Charging and load affect terminal voltage.
The percentage curve follows the [L2 Pro board reference](https://github.com/spangap/hw-seeed-l2pro/blob/main/esp-idf/src/l2pro.cpp).
