# BluePaws Data Payload v3

This is the fixed wire format for new BluePaws firmware. The Wio Tracker L2 Pro
is the first receiver. The [October discussion draft](PROTOCOL_V3_PROPOSAL.md)
records the rationale. The rules below take precedence for interoperability
testing. The [shared C++ codec](../../shared/lib/BluepawsProtocol/data_payload_v3.h)
uses explicit little-endian serialization and signed two’s-complement values.

## Wire layout

Every packet is exactly 64 bytes. Bytes 0–55 form the authenticated body.
Bytes 56–63 are the first eight bytes of HMAC-SHA256 over that body using
the provisioned 32-byte source key. No extensions or padding are transmitted.
Radio metadata such as RSSI, SNR and receipt time stays outside the body.

| Section | Offset | Bytes | Field | Type | Meaning |
|---|---:|---:|---|---|---|
| Header | 0 | 1 | `version` | u8 | Protocol version 3 |
| | 1–2 | 2 | `source_id` | u16 | Sender identity |
| | 3–4 | 2 | `destination_id` | u16 | Intended recipient |
| | 5–6 | 2 | `message_seq_id` | u16 | This message's per-source sequence |
| | 7 | 1 | `message_type` | u8 | Report, ACK, command, wake check-in or user-requested report |
| | 8–11 | 4 | `gps_time_unix` | u32 | UTC Unix timestamp of the included GNSS fix |
| | 12–13 | 2 | `ref_message_seq_id` | u16 | Sequence of the message being acknowledged or answered |
| State and validity | 14 | 1 | `state` | u8 | Low nibble: status; high nibble: active power profile |
| | 15 | 1 | `flags` | u8 | Operational conditions; see below |
| | 16–17 | 2 | `valid_fields` | u16 | Sixteen validity bits; see below |
| Position and GNSS | 18–21 | 4 | `latitude_e7` | i32 | Latitude in degrees multiplied by 10,000,000 |
| | 22–25 | 4 | `longitude_e7` | i32 | Longitude in degrees multiplied by 10,000,000 |
| | 26–27 | 2 | `horizontal_accuracy_m` | u16 | Estimated horizontal accuracy in metres |
| | 28–29 | 2 | `fix_age_s` | u16 | Age of the included fix when the sender prepared the payload |
| | 30 | 1 | `satellite_count` | u8 | Satellite count associated with the fix |
| | 31–32 | 2 | `altitude_m` | i16 | Altitude in whole metres; reference remains open |
| | 33 | 1 | `gnss_ttff_s` | u8 | Time to first fix in seconds |
| Activity | 34 | 1 | `activity_score` | u8 | Provisional accelerometer-derived activity score |
| Battery and power | 35–36 | 2 | `battery_mv` | u16 | Battery voltage in millivolts |
| | 37 | 1 | `battery_soc_pct` | u8 | Estimated battery state of charge, 0–100 percent |
| | 38 | 1 | `power_status` | u8 | Power, charging and low-battery conditions; see below |
| Device health | 39–40 | 2 | `firmware_version` | u16 | Major/minor encoding remains to be formalised |
| | 41 | 1 | `reset_reason` | u8 | Cause of the most recent reset |
| | 42–45 | 4 | `uptime_s` | u32 | Seconds since the current boot |
| | 46–47 | 2 | `boot_count` | u16 | Persisted boot counter |
| Commands/results | 48 | 1 | `action_code` | u8 | Proposed requested-action identifier |
| | 49 | 1 | `action_value` | u8 | Proposed small action parameter |
| | 50 | 1 | `result_code` | u8 | Proposed receipt or command outcome |
| Unallocated | 51–55 | 5 | — | u8[5] | Unallocated; zero in draft reference packets |
| Authentication | 56–63 | 8 | `auth_tag` | u8[8] | First eight bytes of HMAC-SHA256 over bytes 0–55 |

## Initial firmware assignments

Validity bits in ascending order follow the fields in wire order.

| Bit | Field | Bit | Field |
|---|---|---|---|
| 0 | UTC fix time | 8 | Activity |
| 1 | Reference sequence | 9 | Millivolts |
| 2 | Latitude and longitude | 10 | State of charge |
| 3 | Horizontal accuracy | 11 | Power status |
| 4 | Fix age | 12 | Firmware version |
| 5 | Satellite count | 13 | Reset reason |
| 6 | Altitude | 14 | Uptime |
| 7 | Time to first fix | 15 | Boot count |

Clear bits require zero bytes. A valid zero is meaningful, including a zero
reference or empty battery. Spare bytes 51–55 must be zero. Time, accuracy,
age, altitude and the stale flag require coordinates. Latitude and longitude
must be within ±90 and ±180 degrees. SOC is limited to 0–100.
The UTC value already represents fix time. Never subtract age from it.

The low state nibble encodes Home, Out, Lost and Error as 0–3. The high
nibble encodes Power Save, Normal, Active, Lost Alert and Debug as 0–4.
Flags 0–3 denote recent home beacon, geofence breach, stale fix and fault.
Power status bits 0–2 denote external power, charging and low battery.
All other flag and power bits are reserved and must be zero.

| Type | Meaning | Constraints |
|---|---|---|
| 0 | Report | Action, value and result zero |
| 1 | ACK | Reference valid, including sequence zero |
| 2 | Command | Nonzero action, zero result |
| 3 | Wake check-in | Same as report, fix optional |
| 4 | User-requested report | Same as report, fix optional |

The codec rejects unknown types, source 0 or FFFF and self-addressed frames.
Wio admits reports from keyed collar IDs addressed to its own nonzero hub ID.
Hub IDs are multiples of 16. No ACK or command can update a marker.
The Wio and each collar use the individual collar key in both directions.
The Wio uses 0040 on air and in the gateway wrapper. A local ACK references
the report sequence, with action, value and result zero. It confirms reception
only. No radio ACK is sent for another ACK.

Commands have a nonzero cloud sequence, a valid reference to the current
uplink and a zero result. The collar accepts them for ten seconds after TX.
Action 1 selects a profile (value 0�3). Actions 2�6 use value zero and mean
flash, repeat, stop, status and request report. Repeat carries duration
10�14400 s and interval 10�600 s. Unsupported operations get no success ACK.
The signed collar ACK references the command sequence and echoes action and
value with result zero and current state. For request report this confirms
scheduling, not a successful GNSS fix. The collar caches 16 applied commands.
The reference is 16-bit and can repeat after wrap. This is bounded duplicate
suppression, not persistent replay protection across sequence reuse.

Each source increments a 16-bit sequence. The hub accepts forward differences
1–32767 modulo 65536 during a session. A check-in can refresh contact without
replacing a known fix. Persistent replay protection and sender reboot continuity
remain open. A valid tag alone cannot establish freshness.

## Rollout and test

The [XIAO field target](../../collar/personal-esp32s3/README.md) sends V3
only. Provision matching keys before over-the-air tests. Legacy lab targets and already flashed collars retain
their formats. Supabase accepts V3 over LTE and LoRa, including offline replay.
Deploy the updated ingest-position function before the firmware.
Do not provision production keys in source control.

Run `node tools/test_home_hub_core.mjs` and build `hub/esp-idf-wio` with
ESP-IDF 5.5.4. The host fixture uses a test key beginning 01 02 03 04 followed
by 28 zero bytes. The complete signed frame in hex is

```text
03a7042000ffff0052677c6a00001101fffff532f01eca48aafe0c00090008d6
ff244d740e000402010340e20100ffff0000000000000000fd353699e3600745
```

This historical codec fixture is a report from 04A7 to 0020 with sequence 65535, altitude −42 m,
3700 mV and valid 0% SOC. The following wake check-in can use sequence zero.

## Supabase transport

POST to `ingest-position` with the existing device or gateway bearer. Send
`format: "data_payload_v3"`, `payload_b64` containing the original 64 bytes
and either `cellular_direct` / `lte` or `lora_hub` / `lora` as ingest_path
and link_type. LoRa also requires gateway_guid16 (four hex digits) and
gateway_rx_time_unix. For offline replay send the same LoRa wrapper inside
`ingest-position-batch` items with a positive local_id. The format may be
omitted when dispatching by version. Legacy v1.2 wrappers remain supported.

The existing service-only SQL functions validate the tag using Vault.
Observations retain the signed frame, message_type, payload_flags, validity
and optional measurements in the existing schema. The flags and tx_reason
columns use dashboard-compatible codes (report 0, requested 3, wake 7).
No-time packets use zero for wire time and receipt time for recorded_at.
Only timed fixes produce map positions. Positions include valid battery SOC.
A fresh directed LoRa report with command_window=true can claim one queued
command after successful authentication and ingest. Replays, duplicates and
ACKs never claim. The Wio sends only within the original receive window and
before cloud expiry. A signed applied result updates only a matching sent,
unexpired command. Legacy and cellular polling paths remain separate.
