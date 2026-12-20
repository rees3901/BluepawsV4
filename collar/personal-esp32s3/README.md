# Field collars | Seeed XIAO ESP32-S3

New builds send only [Data Payload V3](../../docs/protocol/DATA_PAYLOAD_V3.md)
to the Wio Tracker L2 Pro. The old Heltec receiver cannot use these frames.
Keep the Heltec and [previous firmware](https://github.com/rees3901/BluepawsV4/tree/cbc10de/collar/personal-esp32s3)
available until each unit passes the radio and cloud checks below.

## Stage one collar first

1. Preserve the original firmware and private headers. Use the existing
   provisioned collar ID and source key. The XIAO ignores the old header's
   PERSONAL_HUB_ID. The Wio listens at RF 0040 and uses cloud ID 0040.
2. From the root of a private checkout containing this project's existing
   ignored .secrets/credentials.json, run
   `python collar/personal-esp32s3/provision.py --export-wio-keys`.
   This writes only IDs and source keys to the ignored Wio main/collar_keys.inc.
   If a table already exists the export stops. Reconcile missing IDs privately.
   Never regenerate deployed credentials. The fresh bundle generator also
   creates legacy Heltec registration data and is unnecessary for migration.
3. Clean-build the [Wio](../../hub/esp-idf-wio/README.md) with that table
   and its own private configuration. Verify the installed image includes it.
4. Build one collar using the commands below. Verify wake reception in Off-Grid
   with no cloud connection, then double-tap outdoors for a requested report.
   Check the correct marker, time and subsequent sleep/wake updates.
   A local transmit success cannot confirm reception. Keep the Heltec running
   for every remaining unconverted collar.
5. Verify a signed receipt on the serial console. In Home or Portable mode
   check the LoRa observation in Supabase. Queue a profile change, verify
   the ACK and the next profile report, then restore the original profile.
   Test flash, repeat and stop on a fitted D1 collar only. Check the cloud
   queue after an interrupted connection and the next scheduled wake.

## Hardware and references

- XIAO **ESP32-S3**, Wio SX1262 **B2B** edition, L76K GNSS, no cellular modem.
- Radio GPIO: NSS 41, SCK 7, MOSI 9, MISO 8, reset 42, busy 40, DIO1 39.
- L76K: RX GPIO44 (D7), TX GPIO43 (D6), WAKE_UP GPIO1 (D0), UART 9600.
- User button GPIO21; legacy assembly indicator GPIO48. Do not replace this with
  `LED_BUILTIN`: the installed XIAO board package assigns that to GPIO21.
- No verified battery divider, fuel gauge or buzzer is fitted in this profile.
- WAKE_UP requests standby; it does not disconnect the GNSS supply.

Hardware reference: [legacy transmitter at 1b2ef636](https://github.com/rees3901/BluePawzTransmitter/tree/1b2ef636452352916b01f335ac2f09f02006e1c1).
Vendor references: [ESP32-S3 B2B kit](https://wiki.seeedstudio.com/wio_sx1262_with_xiao_esp32s3_kit/),
[L76K module and protocol documents](https://wiki.seeedstudio.com/get_start_l76k_gnss/).
## Behaviour

The shared UK radio profile carries a single signed 64-byte frame per send.
Every wake starts with presence only. Scheduled location reports use type 0,
wake check-ins type 3 and user requests type 4. The collar listens for ten
seconds after each successful report. A signed receipt confirms local reception.
The collar accepts only a command referencing that report. It saves its profile
and a 16-entry command history in the existing NVS layout, then sends a signed
command ACK. A retry can recover a lost ACK without repeating the action.
A missing receipt is logged. The next scheduled report opens another window.

Position reports carry the retained fix timestamp. Unknown or future fixes are
omitted. Failed acquisition or age over 60 seconds marks a retained fix stale.
A failed attempt away from Home also sets the fault flag. Accuracy is estimated
from HDOP. Battery validity bits stay clear without a verified sensor.

- Real GNSS only. Every acquisition allows at most 60 seconds total, including
  receiver wake and 10 seconds of continuous stabilization. A fresh location,
  at least four satellites and HDOP <= 5 are required. quality loss restarts
  stabilization without extending the deadline. Valid NMEA UTC sets
  the RTC. there is no fabricated build-time clock. Position reports require UTC. Wake check-ins can precede a fix. Deep sleep retains the last fix and clock. Cold power loss requires
  time acquisition again. Until a first position exists, every wake attempts GNSS
  even when the Home beacon is present.
- Serial NMEA diagnostics summarize checksum-valid GGA quality, GSA fix type,
  RMC validity, GSV visible satellites/maximum SNR and receiver TXT messages.
  Coordinates are not dumped. GSV visibility is the latest message, not a total
  across constellations. First-NMEA and first-good-fix timing are measured each
  attempt. An old retained collar fix does not establish receiver hot/warm start.
  NMEA does not establish backup-cell voltage or failure. check V_BCKP electrically
  with main power removed if repeated slow starts persist. No cold-reset command
  is sent. A timeout reports the true failure and retains the previous position.
- BLE scans for the existing `BLUEPAWS_HOME` advertisement, with a -90 dBm gate.
  Two missed scans clear Home. The first miss still counts as a scheduled Home
  wake and sends any due check-in, with the fresh-beacon-seen flag cleared.
  Optional `PERSONAL_HOME_BLE_ADDRESS` restricts it
  to the personal hub's observed BLE address. the canonical beacon has no hub ID.
- `[BLE DIAG]` logs controller state, scan-start success, aggregate discovered
  device count/strongest RSSI, Home-name candidates, weak candidates and address
  filter rejects. `-127` means no candidate, not a measured signal strength.
  Nearby devices' names/addresses are not dumped. These are reception diagnostics,
  not an antenna continuity test. L76K `ANTENNA OK/OPEN` messages describe only
  the separate GPS antenna. they do not diagnose the XIAO Wi-Fi/BLE antenna.
## Build and credentials

Run from the repository root. Use an installed PlatformIO executable (`pio` below).

```powershell
# Compile real source with hardware disabled; cannot be uploaded by this target.
pio run -d collar/personal-esp32s3 -e personal_compile_check

# After live registration, select exactly one collar's local credentials.
python collar/personal-esp32s3/provision.py --select 3001
pio run -d collar/personal-esp32s3 -e personal_collar
```

The ordinary live build refuses to compile without `.secrets/personal_config.h`.
It also refuses to transmit with an all-zero key. The compile-check image halts
before any hardware initialization, even if somebody manually flashes its binary.

## Flashing and rollback

1. Verify the physical board, connected port and provisioned ID. Monitor at 115200 baud.
2. Back up the original 8 MB image privately and record its SHA-256.
3. Check the selected header for the expected collar ID and optional
   D1 LED, sequence and BLE address settings. The selection tool regenerates
   the header and does not preserve manual overrides.
4. Upload only from this project using the verified serial port.

```powershell
pio run -d collar/personal-esp32s3 -e personal_collar -t upload --upload-port COMx
```

If the sleeping device does not connect, hold BOOT, tap RESET and release BOOT.
Recheck the port. To roll back, use only the verified backup for that board.
A full restore includes identity, settings and sequence state.

## Replacement hardware with an existing identity

Before reusing an identity on a new board, preserve both boards' recovery images
and check the highest live report number. A private `PERSONAL_SEQUENCE_START`
override can seed a fresh board above that number; its persisted counter then
takes precedence. The default remains 1 for newly registered identities.
Keep the failed board disconnected. Never copy another collar's credentials.

## Optional external D1 LED

The optional LED flashes four times on wake. This indicates local activity only.

Define `PERSONAL_D1_LED 1` only in the fitted collar's private build header.
Wire GPIO2 (XIAO D1) through a 330-ohm to 1-kohm resistor to the LED anode;
connect the cathode to GND. GPIO HIGH lights it; LOW turns it off, including sleep.

USER gestures work both awake and when waking from sleep:

- Single short press: seven rapid D1 flashes (70ms on/70ms off, 910ms total).
  From sleep, this also sends the universal wake presence.
  It does not request GPS or telemetry. From sleep it resumes the remaining
  scheduled sleep when retained UTC is available.
- Double press: second tap within 350ms after the first release requests the
  GPS/report process. Existing GPS quality gates and the 60-second limit apply.
- Hold three seconds: toggle Lost/Active, persist the profile and request a report.
  Holding longer does not repeat the toggle; release is required for another action.

Inputs are debounced for 30ms. A background sampler captures gestures during
blocking radio/library calls; the main loop applies queued actions at its next
service point. BLE scanning is asynchronous so feedback remains serviced.
Single feedback waits for the double-tap window to close. Debug mode is not toggled.
