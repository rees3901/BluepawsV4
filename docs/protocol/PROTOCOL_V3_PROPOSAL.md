# BluePaws Data Payload v3 Proposal

Status: consolidated discussion draft; not yet an implementation-ready specification
Updated: 2026-10-08
Scope: one fixed layout for collar and hub reports, ACKs, commands, wake check-ins and user-requested reports

## 1. Agreed design direction

Every data payload is exactly 64 bytes:

```text
bytes  0–55: 56-byte fixed application body
bytes 56–63: 8-byte truncated HMAC-SHA256 authentication tag
total:      64 bytes
```

There is no type-length-value section. Named sections are documentation labels, not transmitted strings or section identifiers. Every field has a predetermined position and length.

The production format does not require backward compatibility with v1.2. Existing concepts are retained only where useful; old offsets are not a constraint. One universal field map is proposed for every message type, rather than separate layouts for telemetry and commands.

The design preserves the previous 64-byte ceiling, not the length or airtime of every existing report. Current shorter packets will become 64 bytes. Radio airtime and energy must be measured against actual traffic and PHY settings.

## 2. Consolidated byte map

All multibyte integers are little-endian. Signed integers use two's-complement representation. Allocations below are the current draft, not a claim that all semantics are settled.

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
| | 15 | 1 | `flags` | u8 | Operational conditions; proposed assignments below |
| | 16–17 | 2 | `valid_fields` | u16 | Sixteen validity bits; mapping remains open |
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
| | 38 | 1 | `power_status` | u8 | Power, charging and low-battery conditions; mapping remains open |
| Device health | 39–40 | 2 | `firmware_version` | u16 | Major/minor encoding remains to be formalised |
| | 41 | 1 | `reset_reason` | u8 | Cause of the most recent reset |
| | 42–45 | 4 | `uptime_s` | u32 | Seconds since the current boot |
| | 46–47 | 2 | `boot_count` | u16 | Persisted boot counter |
| Commands/results | 48 | 1 | `action_code` | u8 | Proposed requested-action identifier |
| | 49 | 1 | `action_value` | u8 | Proposed small action parameter |
| | 50 | 1 | `result_code` | u8 | Proposed receipt or command outcome |
| Unallocated | 51–55 | 5 | — | u8[5] | Unallocated; zero in draft reference packets |
| Authentication | 56–63 | 8 | `auth_tag` | u8[8] | First eight bytes of HMAC-SHA256 over bytes 0–55 |

Budget: 51 allocated data bytes + 5 unallocated data bytes + 8 authentication bytes = 64 bytes.

## 3. Message types

These are proposed numeric codes, not independent flag bits. One byte supports 256 values; each payload has one message type.

| Value | Name | Meaning |
|---:|---|---|
| 0 | Report | Normal telemetry report |
| 1 | ACK | Receipt or command acknowledgement |
| 2 | Command | Requested action or configuration change |
| 3 | Wake Check-in | Collar check-in without necessarily acquiring a new GNSS fix |
| 4 | User-Requested Report | Telemetry cycle triggered by a user, such as pressing the collar button |
| 5–255 | Reserved | Future message types |

A user-requested report describes the trigger even when GNSS acquisition fails. A wake check-in may carry state, battery and health while leaving unavailable GNSS fields invalid.

Boot and alert classification remains open. Do not silently assign codes or add an extra report-reason field.

## 4. Identity and correlation

The source and destination identify the participants. A message sequence identifies this message. The reference sequence identifies a different message being acknowledged or answered.

An ACK has its own sequence and references the original message's sequence. Sequence zero must remain representable; reference validity, rather than a zero sentinel, indicates whether a reference exists.

The existing physical-ID role rule and routing policy are useful baseline candidates: nonzero/non-broadcast multiples of 16 identify hubs, other physical IDs identify collars, 0x0000 is the logical cloud destination and 0xFFFF is broadcast. Formal v3 addressing and provisioning rules still need confirmation.

Sequence rollover, reboot continuity, delayed traffic, deduplication and replay acceptance remain to be specified.

## 5. GPS time and fix age

There is one transmitted absolute time: the UTC timestamp of the GNSS fix represented in the payload. It is stored as Unix seconds, not raw GPS-week/time-of-week encoding. There is no separate message-creation timestamp.

- A retained fix retains its original GPS-derived UTC timestamp.
- Fix age describes how old that fix was when the sender prepared the payload.
- Receiver and cloud receipt times remain separate transport/storage metadata.
- Commands and ACKs without an applicable GNSS fix may leave GPS time and GNSS fields invalid.
- Timestamp and fix-age validity rules, clock availability and overflow behaviour remain open.

Do not derive fix time by subtracting fix age from this timestamp: the timestamp already is the fix time.

## 6. State, flags and validity

### Packed state

`state = (power_profile << 4) | status`

| Value | Status: bits 0–3 | Active power profile: bits 4–7 |
|---:|---|---|
| 0 | Home | Power Save |
| 1 | Out and About | Normal |
| 2 | Lost | Active |
| 3 | Error | Lost Alert |
| 4 | Reserved | Debug, development only |
| 5–15 | Reserved | Reserved |

Status and profile are independent; an Out and About collar may use Power Save, Normal or Active.

### Operational flags — provisional

| Bit | Meaning when set |
|---:|---|
| 0 | Affiliated Home beacon seen within a defined freshness window |
| 1 | Geofence breached |
| 2 | Included position exceeds the defined freshness threshold |
| 3 | Active fault present |
| 4–7 | Reserved; transmit zero |

Home beacon seen is not automatically Home status. Charging and low battery belong in `power_status`, avoiding duplicate representations. Exact power-status bits remain open.

### Validity bitmap

Two bytes provide 16 independent validity bits. A set bit authorises interpretation of its field or defined group; a clear bit means unavailable or not applicable.

Examples:
- Valid SOC of zero means 0%; invalid SOC does not mean an empty battery.
- Latitude/longitude can share a validity bit.
- An ACK can reference sequence zero when reference validity is set.
- An unavailable GPS clock must not be presented as a real timestamp.
- A real but old position can be valid and separately marked stale.

The recommended encoding is to zero unused/invalid values, while receivers use validity bits rather than value zero. This rule and the complete bit map must be formalised, including the requirements of all message types. Sixteen bits must be checked against the final field/group list before freezing the allocation.

Validity does not guarantee freshness, accuracy or successful authentication.

## 7. Measurement and device-health notes

### Horizontal accuracy

Horizontal accuracy in metres is distinct from HDOP (Horizontal Dilution of Precision), a unitless satellite-geometry factor. HDOP 1.2 does not mean 1.2 metres of accuracy.

The current older collar implementation uses an approximate HDOP × 5 metres conversion. Walter uses the modem's reported confidence estimate, rounded up. Before locking v3, verify the vendor meaning and confidence level of that estimate; do not silently equate it with HDOP or a guaranteed error radius.

### Activity

Keep one byte provisionally. The accelerometer's product value, score scale and sampling window remain open. If the accelerometer is removed from the hardware, revisit this allocation.

### Battery and Nordic nPM1300

The selected direction is nPM1300-based power management:
- Retain battery millivolts and estimated state of charge.
- Retain one power-status byte.
- Exclude battery temperature from the transmitted payload.
- Temperature may still be used internally by fuel-gauge software.
- Current, runtime estimates, state of health and charge cycles are not allocated in this draft.

The PMIC supplies measurements; Nordic's host-side fuel-gauge library uses measurements and a battery model to calculate SOC. Define model selection, sleep/reset state continuity and estimate availability before treating SOC as valid.

### Health

Firmware version, reset reason, uptime and boot count remain allocated. Reset enumeration, exact major/minor byte encoding, overflow rules and boot-count persistence must be defined. Configuration revision has been removed.

## 8. Commands and ACKs — proposed allocation

The last three allocated data bytes propose a common action/result representation:
- Command: action code and small action value.
- Command ACK: reference sequence and result; reporting the action is subject to final rules.
- Receipt ACK: reference sequence and receipt outcome.
- Ordinary report: action/result fields unused under rules still to define.

A radio receipt confirms receipt only, not cloud storage or command application. Distinguish these outcomes explicitly.

The five unallocated bytes are available for requirements such as LED repeat duration and interval. No action/result enumeration or parameter layout has been locked. Validate all required commands before declaring the universal layout sufficient.

## 9. Authentication and transport

```text
auth_tag = HMAC-SHA256(key, serialized_body_bytes_0_through_55)[0:8]
```

Authenticate the exact serialized bytes, including unused zero bytes. Verify authentication before accepting data or acting on commands/ACKs. Key ownership, hub downlink authentication and replay protection remain required design work.

Keep radio PHY CRC and coding-rate error correction separate; no additional application CRC or FEC is proposed.

Preserve a signed observation byte-for-byte across LoRa relay and LTE paths. HTTPS may carry it in base64. Receiver RSSI/SNR, ingress path, gateway identity and receive timestamps remain outside the fixed body.

Collar-measured beacon or previous ACK signal readings would need a separately defined reporting path to appear in the HTTPS wrapper; the hub cannot infer measurements made by the collar. No such signal fields are allocated in this draft.

## 10. Removed fields and remaining decisions

Removed from the original proposal:
- Speed and heading: instantaneous values were judged insufficiently useful for the intended breadcrumb map and reporting intervals.
- Configuration revision: removed to conserve bytes.
- Battery temperature: excluded from transmission.
- Home beacon RSSI and hub ACK RSSI/SNR: no fixed-payload allocation.

Still open before implementation:
1. Complete validity mapping and power-status bits; confirm operational flags.
2. Action codes, values, results and parameter use of the five spare bytes.
3. Boot/alert message classification.
4. GNSS units/availability, altitude reference, satellite-count definition, TTFF failure/overflow and fix-age saturation.
5. Accuracy confidence semantics and freshness thresholds.
6. Firmware/reset encodings, uptime/boot-counter rollover and persistence.
7. Addressing, authentication keys, replay protection and sequence continuity.
8. Per-message validity and required-field rules; zero handling for unused values.
9. Radio airtime, fuel-gauge integration and product power-budget validation.

## 11. Implementation and verification requirements

After the open decisions are settled:
- Serialize explicitly; do not authenticate compiler padding or rely on untested struct packing.
- Enforce an exact 64-byte length and version dispatch before interpreting fields.
- Produce independent matching reference packets in collar, hub and backend.
- Test endianness, signed coordinates/altitude, validity, unavailable data and numeric boundaries.
- Test HMAC rejection for modifications to body and tag.
- Test commands, reference sequence zero, duplicate/replayed ACKs and sequence rollover.
- Ensure unavailable fields do not appear as genuine zero measurements in the UI.
- Preserve raw payload and separate transport metadata.
- Coordinate updates of firmware, hub, cloud and tools. Legacy production compatibility is not required; existing test devices and stored records need an explicit transition decision.

## 12. References

- [Nordic nPM1300 measurement results](https://docs.nordicsemi.com/r/bundle/ps_npm1300/page/chapters/core_components/saadc/doc/frontpage.html-results)
- [Nordic nPM1300 charger specification](https://docs.nordicsemi.com/r/bundle/ps_npm1300/page/chapters/charger.html)
- [Nordic fuel-gauge application note](https://www.nordicsemi.com/-/media/Images/Products/PMICs/nPM1300/nan_045.pdf)
- [Nordic fuel-gauge sample](https://nrfconnectdocs.nordicsemi.com/ncs/latest/nrf/samples/pmic/native/npm13xx_fuel_gauge/README.html)
- [USGS GPS best-practices explanation of HDOP](https://hydroacoustics.usgs.gov/training/webinars/GPSBestPractices2013.pdf)
