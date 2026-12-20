const FIXED_HEADER_BYTES = 32;
const AUTH_TAG_BYTES = 8;
const MAX_TLV_BYTES = 24;
const MIN_PACKET_BYTES = FIXED_HEADER_BYTES + AUTH_TAG_BYTES;
const MAX_PACKET_BYTES = FIXED_HEADER_BYTES + MAX_TLV_BYTES + AUTH_TAG_BYTES;
const PROTOCOL_VERSION = 2;
const CLOUD_DESTINATION_ID = 0x0000;
const BROADCAST_ID = 0xffff;

const KNOWN_TLVS = new Map<number, { name: string; length: number; read: (view: DataView, offset: number) => number }>([
  [0x04, { name: "fw_ver", length: 2, read: (view, offset) => view.getUint16(offset, true) }],
  [0x06, { name: "reset_reason", length: 1, read: (view, offset) => view.getUint8(offset) }],
  [0x10, { name: "uptime_s", length: 4, read: (view, offset) => view.getUint32(offset, true) }],
  [0x13, { name: "activity_score", length: 1, read: (view, offset) => view.getUint8(offset) }],
  [0x20, { name: "acked_msg_seq_id", length: 2, read: (view, offset) => view.getUint16(offset, true) }],
  [0xf1, { name: "profile", length: 1, read: (view, offset) => view.getUint8(offset) }],
]);

const WRAPPER_FIELDS = new Set([
  "format",
  "ingest_path",
  "link_type",
  "gateway_guid16",
  "gateway_rx_time_unix",
  "link_rssi_dbm",
  "link_snr_db",
  "cell_rsrp_dbm",
  "cell_rsrq_db",
  "cell_sinr_db",
  "payload_b64",
  "command_window",
]);

export type IngestPath = "lora_hub" | "cellular_direct";
type WrapperIngestPath = IngestPath | "lora_gateway";
export type LinkType = "lora" | "lte";

export interface TransportMetadata {
  commandWindow?: boolean;
  ingestPath: IngestPath;
  linkType: LinkType;
  gatewayGuid16: number | null;
  gatewayRxTimeUnix: number | null;
  linkRssiDbm: number | null;
  linkSnrDb: number | null;
  cellRsrpDbm: number | null;
  cellRsrqDb: number | null;
  cellSinrDb: number | null;
}

export interface ParsedTlvPacket {
  protocolVersion: 2 | 3;
  sourceId16: number;
  destinationId16: number;
  /**
   * Storage/API compatibility alias only.
   * v1.2 source_id16 is the same provisioned identity previously called device_guid16.
   */
  deviceGuid16: number;
  messageSequenceId: number;
  timeUnix: number;
  status: number;
  powerProfile: number;
  flags: number;
  txReason: number;
  latitude: number | null;
  longitude: number | null;
  gnssValid: boolean;
  batteryMillivolts: number | null;
  accuracyMetres: number | null;
  fixAgeSeconds: number | null;
  satelliteCount: number | null;
  tlvs: Record<string, unknown>;
  rawBytes: Uint8Array;
  authenticatedBytes: Uint8Array;
  authenticationTag: Uint8Array;
}

export interface ParsedTlvRequest {
  metadata: TransportMetadata;
  packet: ParsedTlvPacket;
}

export class TlvDecodeError extends Error {
  readonly code: string;

  constructor(code: string, message: string) {
    super(message);
    this.code = code;
    this.name = "TlvDecodeError";
  }
}

export function isTlvRequest(value: unknown) {
  return Boolean(value && typeof value === "object" && !Array.isArray(value) && "payload_b64" in value);
}

export function isHubId16(id: number) {
  return Number.isInteger(id) && id > 0 && id < BROADCAST_ID && (id & 0x000f) === 0;
}

export function isCollarId16(id: number) {
  return Number.isInteger(id) && id > 0 && id < BROADCAST_ID && (id & 0x000f) !== 0;
}

export function parseTlvRequest(value: unknown): ParsedTlvRequest {
  const body = objectBody(value, "body must be a JSON object");
  rejectUnknownFields(body, WRAPPER_FIELDS);

  if (body.format !== undefined && body.format !== "tlv" && body.format !== "data_payload_v3") {
    fail("invalid_format", "expected data_payload_v3 or legacy tlv");
  }

  const ingestPath = body.ingest_path as WrapperIngestPath;
  const linkType = body.link_type;
  if (ingestPath !== "lora_hub" && ingestPath !== "lora_gateway" && ingestPath !== "cellular_direct") {
    fail("invalid_ingest_path", "ingest_path must be lora_gateway, lora_hub, or cellular_direct");
  }
  const normalizedIngestPath: IngestPath = ingestPath === "lora_gateway" ? "lora_hub" : ingestPath;
  if (linkType !== "lora" && linkType !== "lte") {
    fail("invalid_link_type", "link_type must be lora or lte");
  }
  if ((normalizedIngestPath === "lora_hub" && linkType !== "lora") || (normalizedIngestPath === "cellular_direct" && linkType !== "lte")) {
    fail("transport_mismatch", "ingest_path and link_type do not describe the same transport");
  }

  let gatewayGuid16: number | null = null;
  let gatewayRxTimeUnix: number | null = null;
  if (normalizedIngestPath === "lora_hub") {
    if (typeof body.gateway_guid16 !== "string" || !/^[0-9a-fA-F]{4}$/.test(body.gateway_guid16)) {
      fail("invalid_gateway", "gateway_guid16 must be exactly four hexadecimal characters");
    }
    gatewayGuid16 = Number.parseInt(body.gateway_guid16, 16);
    if (!isHubId16(gatewayGuid16)) {
      fail("invalid_gateway", "gateway_guid16 must be a provisionable hub ID divisible by 16");
    }
    gatewayRxTimeUnix = integer(body.gateway_rx_time_unix, 0, 0xffff_ffff, "gateway_rx_time_unix");
    if (body.cell_rsrp_dbm !== undefined || body.cell_rsrq_db !== undefined || body.cell_sinr_db !== undefined) {
      fail("transport_mismatch", "cellular RF fields are not valid for a LoRa wrapper");
    }
  } else if (body.gateway_guid16 !== undefined || body.gateway_rx_time_unix !== undefined) {
    fail("transport_mismatch", "gateway fields are not valid for a cellular_direct wrapper");
  }

  if (typeof body.payload_b64 !== "string") fail("invalid_base64", "payload_b64 must be a Base64 string");
  const rawBytes = decodeBase64(body.payload_b64);

  const packet = parseTlvPacket(rawBytes);
  if (body.format !== undefined && body.format !== (packet.protocolVersion === 3 ? "data_payload_v3" : "tlv")) {
    fail("invalid_format", "format disagrees with wire version");
  }
  if (body.command_window !== undefined && (typeof body.command_window !== "boolean" ||
      normalizedIngestPath !== "lora_hub" || packet.protocolVersion !== 3)) {
    fail("invalid_window", "Command windows require a V3 LoRa report");
  }
  if (packet.protocolVersion === 3 && packet.txReason === 1 &&
      (normalizedIngestPath !== "lora_hub" || !packet.destinationId16 || body.command_window)) {
    fail("invalid_ack", "Expected a directed V3 LoRa result");
  }
  if (!isCollarId16(packet.sourceId16)) {
    fail("invalid_source_role", "ingestion accepts collar source IDs only");
  }
  if (normalizedIngestPath === "cellular_direct"
      && packet.destinationId16 !== CLOUD_DESTINATION_ID
      && !isHubId16(packet.destinationId16)) {
    fail("invalid_destination", "cellular_direct packets must target an affiliated hub or legacy cloud destination 0000");
  }
  if (normalizedIngestPath === "lora_hub"
      && packet.destinationId16 !== CLOUD_DESTINATION_ID
      && packet.destinationId16 !== gatewayGuid16) {
    fail("invalid_destination", "LoRa packets must target the cloud or the relaying gateway");
  }

  return {
    metadata: {
      ...(body.command_window === true ? { commandWindow: true } : {}),
      ingestPath: normalizedIngestPath,
      linkType,
      gatewayGuid16,
      gatewayRxTimeUnix,
      linkRssiDbm: optionalNumber(body.link_rssi_dbm, -200, 0, "link_rssi_dbm"),
      linkSnrDb: optionalNumber(body.link_snr_db, -100, 100, "link_snr_db"),
      cellRsrpDbm: optionalNumber(body.cell_rsrp_dbm, -200, 0, "cell_rsrp_dbm"),
      cellRsrqDb: optionalNumber(body.cell_rsrq_db, -100, 0, "cell_rsrq_db"),
      cellSinrDb: optionalNumber(body.cell_sinr_db, -100, 100, "cell_sinr_db"),
    },
    packet,
  };
}

export function parseTlvPacket(rawBytes: Uint8Array): ParsedTlvPacket {
  if (rawBytes.byteLength < MIN_PACKET_BYTES || rawBytes.byteLength > MAX_PACKET_BYTES) {
    fail("invalid_packet_length", `decoded packet must be ${MIN_PACKET_BYTES}..${MAX_PACKET_BYTES} bytes`);
  }

  const view = new DataView(rawBytes.buffer, rawBytes.byteOffset, rawBytes.byteLength);
  const protocolVersion = view.getUint8(0);
  if (protocolVersion === 3) return parseDataPayloadV3(rawBytes, view);
  if (protocolVersion !== PROTOCOL_VERSION) {
    fail("unsupported_protocol", `protocol version must be ${PROTOCOL_VERSION} for TLV v1.2`);
  }

  const sourceId16 = view.getUint16(1, true);
  const destinationId16 = view.getUint16(3, true);

  if (sourceId16 === CLOUD_DESTINATION_ID || sourceId16 === BROADCAST_ID) {
    fail("invalid_source", "source_id16 cannot be 0000 or FFFF");
  }
  if (!isHubId16(sourceId16) && !isCollarId16(sourceId16)) {
    fail("invalid_source", "source_id16 is outside the provisionable physical ID namespace");
  }

  const state = view.getUint8(11);
  const status = state & 0x0f;
  const powerProfile = (state >>> 4) & 0x0f;
  if (status > 3) fail("reserved_status", "status uses a reserved v1.2 value");
  if (powerProfile > 4) fail("reserved_power_profile", "power profile uses a reserved v1.2 value");

  const txReason = view.getUint8(13);
  if (txReason > 7) fail("reserved_tx_reason", "tx_reason uses a reserved v1.2 value");

  if (view.getUint8(29) !== 0 || view.getUint8(30) !== 0) {
    fail("reserved_header_nonzero", "reserved header bytes must be zero");
  }

  const tlvLength = view.getUint8(31);
  if (tlvLength > MAX_TLV_BYTES) fail("invalid_tlv_length", "tlv_len must be 0..24");
  const expectedLength = FIXED_HEADER_BYTES + tlvLength + AUTH_TAG_BYTES;
  if (rawBytes.byteLength !== expectedLength) {
    fail("packet_length_mismatch", "decoded packet length does not match tlv_len");
  }

  const latitudeE7 = view.getInt32(14, true);
  const longitudeE7 = view.getInt32(18, true);
  const flags = view.getUint8(12);
  const gnssValid = (flags & 0x01) !== 0;
  const latitude = gnssValid ? latitudeE7 / 10_000_000 : null;
  const longitude = gnssValid ? longitudeE7 / 10_000_000 : null;
  if (latitude !== null && (latitude < -90 || latitude > 90)) fail("invalid_latitude", "lat_e7 is outside the valid latitude range");
  if (longitude !== null && (longitude < -180 || longitude > 180)) fail("invalid_longitude", "lon_e7 is outside the valid longitude range");

  const authenticatedLength = FIXED_HEADER_BYTES + tlvLength;
  return {
    protocolVersion: PROTOCOL_VERSION,
    sourceId16,
    destinationId16,
    deviceGuid16: sourceId16,
    messageSequenceId: view.getUint16(5, true),
    timeUnix: view.getUint32(7, true),
    status,
    powerProfile,
    flags,
    txReason,
    latitude,
    longitude,
    gnssValid,
    batteryMillivolts: view.getUint16(22, true),
    accuracyMetres: view.getUint16(24, true),
    fixAgeSeconds: view.getUint16(26, true),
    satelliteCount: view.getUint8(28),
    tlvs: parseTlvs(view, tlvLength),
    rawBytes,
    authenticatedBytes: rawBytes.slice(0, authenticatedLength),
    authenticationTag: rawBytes.slice(authenticatedLength),
  };
}

export async function sha256Hex(bytes: Uint8Array) {
  const digest = await crypto.subtle.digest("SHA-256", Uint8Array.from(bytes).buffer);
  return bytesToHex(new Uint8Array(digest));
}

export function bytesToBase64(bytes: Uint8Array) {
  let binary = "";
  for (const byte of bytes) binary += String.fromCharCode(byte);
  return btoa(binary);
}

export function bytesToHex(bytes: Uint8Array) {
  return [...bytes].map((byte) => byte.toString(16).padStart(2, "0")).join("");
}

function parseTlvs(view: DataView, tlvLength: number) {
  const values: Record<string, unknown> = {};
  const unknown: Array<{ type: number; length: number; value_hex: string }> = [];
  const seenKnownTypes = new Set<number>();
  const end = FIXED_HEADER_BYTES + tlvLength;
  let offset = FIXED_HEADER_BYTES;

  while (offset < end) {
    if (offset + 2 > end) fail("truncated_tlv", "TLV is missing its type or length byte");
    const type = view.getUint8(offset);
    const length = view.getUint8(offset + 1);
    const valueOffset = offset + 2;
    if (valueOffset + length > end) fail("truncated_tlv", "TLV value exceeds tlv_len");

    const known = KNOWN_TLVS.get(type);
    if (known) {
      if (seenKnownTypes.has(type)) fail("duplicate_tlv", `TLV ${hexType(type)} appears more than once`);
      if (length !== known.length) fail("invalid_known_tlv_length", `TLV ${hexType(type)} must contain ${known.length} value bytes`);
      seenKnownTypes.add(type);
      values[known.name] = known.read(view, valueOffset);
    } else {
      const bytes = new Uint8Array(view.buffer, view.byteOffset + valueOffset, length);
      unknown.push({ type, length, value_hex: bytesToHex(bytes) });
    }
    offset = valueOffset + length;
  }

  if (unknown.length > 0) values.unknown = unknown;
  return values;
}

function decodeBase64(value: string) {
  if (value.length === 0 || value.length > 88 || value.length % 4 !== 0 || !/^(?:[A-Za-z0-9+/]{4})*(?:[A-Za-z0-9+/]{2}==|[A-Za-z0-9+/]{3}=)?$/.test(value)) {
    fail("invalid_base64", "payload_b64 is not canonical Base64");
  }
  try {
    const binary = atob(value);
    return Uint8Array.from(binary, (character) => character.charCodeAt(0));
  } catch {
    fail("invalid_base64", "payload_b64 cannot be decoded");
  }
}

function objectBody(value: unknown, message: string) {
  if (!value || typeof value !== "object" || Array.isArray(value)) fail("invalid_wrapper", message);
  return value as Record<string, unknown>;
}

function rejectUnknownFields(body: Record<string, unknown>, expected: Set<string>) {
  if (Object.keys(body).some((key) => !expected.has(key))) fail("unknown_wrapper_field", "body contains an unknown wrapper field");
}

function integer(value: unknown, minimum: number, maximum: number, field: string) {
  if (!Number.isInteger(value) || (value as number) < minimum || (value as number) > maximum) {
    fail("invalid_wrapper_field", `${field} must be an integer from ${minimum} to ${maximum}`);
  }
  return value as number;
}

function optionalNumber(value: unknown, minimum: number, maximum: number, field: string) {
  if (value === undefined) return null;
  if (typeof value !== "number" || !Number.isFinite(value) || value < minimum || value > maximum) {
    fail("invalid_wrapper_field", `${field} must be a number from ${minimum} to ${maximum}`);
  }
  return value;
}

function hexType(type: number) {
  return `0x${type.toString(16).padStart(2, "0").toUpperCase()}`;
}

function fail(code: string, message: string): never {
  throw new TlvDecodeError(code, message);
}

// Fixed BluePaws Data Payload v3. Keep the exact signed bytes for the Vault HMAC check.
// The existing observation RPC uses legacy names for the normalized presentation fields.
function parseDataPayloadV3(raw: Uint8Array, v: DataView): ParsedTlvPacket {
  if (raw.length !== 64) fail("invalid_packet_length", "v3 requires 64 bytes");
  const u16 = (i: number) => v.getUint16(i, true);
  const source = u16(1), destination = u16(3), kind = raw[7];
  if (!source || source === 65535 || source === destination) fail("invalid_source", "Invalid v3 address");
  if (kind !== 0 && kind !== 1 && kind !== 3 && kind !== 4) fail("invalid_message_type", "Expected v3 collar telemetry");
  const status = raw[14] & 15, powerProfile = raw[14] >> 4, flags = raw[15];
  if (status > 3 || powerProfile > 4 || flags > 15 || raw[38] > 7 || raw[37] > 100 ||
      raw.subarray(kind === 1 ? 50 : 48, 56).some(Boolean)) fail("invalid_v3_fields", "Invalid v3 state or reserved bytes");
  const valid = u16(16);
  const has = (bit: number) => Boolean(valid & (1 << bit));
  const ranges = [[8,12],[12,14],[18,26],[26,28],[28,30],[30,31],[31,33],[33,34],
    [34,35],[35,37],[37,38],[38,39],[39,41],[41,42],[42,46],[46,48]];
  ranges.forEach(([start,end], bit) => {
    if (!has(bit) && raw.subarray(start,end).some(Boolean)) fail("invalid_validity", "Unused fields must be zero");
  });
  const gnssValid = has(2);
  if (!gnssValid && (has(0) || has(3) || has(4) || has(6) || (flags & 4))) {
    fail("invalid_validity", "Fix metadata requires coordinates");
  }
  const lat = v.getInt32(18,true), lon = v.getInt32(22,true);
  if (Math.abs(lat) > 900000000 || Math.abs(lon) > 1800000000) fail("invalid_coordinates", "Coordinates out of range");
  const fields: Record<string, unknown> = {
    message_type: kind, valid_fields: valid, payload_flags: flags,
  };
  if (kind === 1) {
    if (valid !== 2 || !u16(12) || flags || raw[48] < 1 || raw[48] > 6 ||
        (raw[48] === 1 ? raw[49] !== powerProfile || raw[49] > 3 : raw[49] !== 0)) {
      fail("invalid_ack", "Invalid command result");
    }
    fields.acked_msg_seq_id = u16(12);
    fields.action_code = raw[48];
    fields.action_value = raw[49];
  }
  if (has(1)) fields.ref_message_seq_id = u16(12);
  if (has(6)) fields.altitude_m = v.getInt16(31,true);
  if (has(7)) fields.gnss_ttff_s = raw[33];
  if (has(8)) fields.activity_score = raw[34];
  if (has(10)) fields.battery_soc_pct = raw[37];
  if (has(11)) fields.power_status = raw[38];
  if (has(12)) fields.fw_ver = u16(39);
  if (has(13)) fields.reset_reason = raw[41];
  if (has(14)) fields.uptime_s = v.getUint32(42,true);
  if (has(15)) fields.boot_count = u16(46);
  // Translate only for existing dashboards. Raw flags stay in the signed payload and fields.
  const displayFlags = Number(gnssValid) | ((flags & 3) << 3) | ((flags & 12) << 4)
    | (raw[38] & 4) | ((raw[38] & 2) << 4);
  return {
    protocolVersion: 3, sourceId16: source, deviceGuid16: source, destinationId16: destination,
    messageSequenceId: u16(5), timeUnix: v.getUint32(8,true), status, powerProfile,
    flags: displayFlags, txReason: kind === 1 ? 1 : kind === 3 ? 7 : kind === 4 ? 3 : 0,
    gnssValid, latitude: gnssValid ? lat / 1e7 : null, longitude: gnssValid ? lon / 1e7 : null,
    batteryMillivolts: has(9) ? u16(35) : null, accuracyMetres: has(3) ? u16(26) : null,
    fixAgeSeconds: has(4) ? u16(28) : null, satelliteCount: has(5) ? raw[30] : null,
    tlvs: fields, rawBytes: raw, authenticatedBytes: raw.slice(0,56), authenticationTag: raw.slice(56),
  };
}
