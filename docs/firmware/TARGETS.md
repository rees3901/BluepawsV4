# Choosing firmware for a board

Use one repository and one main branch. Give each physical design a build target.
Keep per-device keys, serial ports and fitted options private. A different cat
or a replacement unit does not need another fork.

## Which image do I need?

Run `python tools/firmware.py list` from the repository root. Use
`python tools/firmware.py build NAME` with one of the names below.
The selector never uploads, provisions a device or selects a port.

| Name | Hardware and purpose | Build source |
| --- | --- | --- |
| hub-wio | **Canonical Home Hub** with GNSS, SX1262 and SD maps | [Wio ESP-IDF](../../hub/esp-idf-wio/README.md) |
| collar-xiao | **Current field fleet** with SX1262 B2B and L76K, no LTE | [XIAO compile check](../../collar/personal-esp32s3/README.md) |
| collar-production | **Planned** nRF52840 + SX1262 + Sequans Monarch 2 GM02SP | No board definition or image yet |
| collar-rak | Nordic and LoRa testbed with GNSS spoofing enabled | Root PlatformIO `collar` |
| collar-walter | GM02SP LTE and GNSS testbed with simulated LoRa | [Root PlatformIO walter](collar/WALTER_LTE_TESTBED.md) |
| hub-heltec | Wireless Tracker V2 prototype | Root PlatformIO `hub` |
| hub-guition-s3 | Compact display reference | [GUITION S3 ESP-IDF](../../hub/esp-idf-s3/README.md) |
| hub-guition-p4 | Display and service reference | [GUITION P4 ESP-IDF](../../hub/esp-idf-p4/README.md) |
| monitor-t190 | Passive TLV diagnostic receiver | Root PlatformIO `sniffer` |

The root `pio run` still builds the RAK, Heltec and monitor projects.
Use an activated ESP-IDF 5.5.4 shell for the three ESP-IDF builds.
A clean Wio build has no private credentials. Check the board's local
configuration before deploying a replacement image.

## Keep the field fleet working

Use [Data Payload V3](../protocol/DATA_PAYLOAD_V3.md) for all new field
collar firmware, including the future custom board. The RAK and Walter targets
remain legacy lab tools. Never deploy those images as field replacements.

The XIAO target sends V3 only to Wio RF address **0020** (cloud ID **0040**).
The Wio must have the matching collar keys. Its radio is receive-only.
Keep collars requiring remote commands or cloud relay on their existing
firmware with the [personal Heltec 0030](https://github.com/rees3901/BluepawsV4/tree/5abe25e/hub/personal-heltec)
until those features are available on Wio. The generic Heltec build above
lacks the personal overrides. See [pre-migration firmware](https://github.com/rees3901/BluepawsV4/tree/cbc10de/collar/personal-esp32s3).

The XIAO check builds the actual source with hardware startup disabled.
For a live build, follow the [field instructions](../../collar/personal-esp32s3/README.md)
and confirm the selected identity, key, receiver address and fitted options.
Use the existing private headers. Never regenerate a deployed identity to
resolve a missing file in a fresh worktree.

## Adding and retiring hardware

1. Keep board wiring, power control, drivers and build settings in the board's
   project. Keep packet codecs in `shared/lib/BluepawsProtocol`. Extract reusable
   policy into host-tested modules as a second board needs it.
2. For the production collar, confirm the schematic, power rails, radio and
   modem interfaces, bootloader and pin assignment first. Follow the
   [GM02SP reference](collar/WALTER_GM02SP_UPSTREAM_REFERENCE.md). Add a
   dedicated project under `collar/` and enable its selector entry only then.
3. Register each target in [tools/firmware.py](../../tools/firmware.py), update
   this table and run `python tools/firmware.py check`. Build the affected
   projects and run their host tests before merging a short-lived branch.
4. Record the target name, PCB revision, Git commit, device ID and firmware
   checksum in the private deployment log. Keep a private rollback image per
   physical board. Retire a target only after the last deployed unit migrates.
