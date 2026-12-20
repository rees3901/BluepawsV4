// Execute the actual request handler with in-memory database/SDK stubs.
// No live endpoint, credentials or production database is used.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { stripTypeScriptTypes } from "node:module";
import { runInNewContext } from "node:vm";
import { createHmac, createHash } from "node:crypto";
import test from "node:test";
import { commandEnvelope } from "./device-commands.ts";
import * as tlv from "./tlv.ts";

const TOKEN = "synthetic-collar-bearer-".repeat(2);
const HUB_TOKEN = "synthetic-hub-bearer-".repeat(2);
const KEY = new Uint8Array(32).fill(42);
const hash = (value: string) => createHash("sha256").update(value).digest("hex");
const code = stripTypeScriptTypes(
  readFileSync(new URL("./index.ts", import.meta.url), "utf8")
    .replace(/^import[\s\S]*?;\r?\n/gm, ""),
);

function packet(destination: number) {
  const raw = new Uint8Array(40);
  const view = new DataView(raw.buffer);
  raw[0] = 2;
  view.setUint16(1, 1001, true);
  view.setUint16(3, destination, true);
  view.setUint16(5, 1192, true);
  view.setUint32(7, 1_786_537_810, true);
  raw[11] = 0x10; raw[12] = 0x08; raw[13] = 7;
  raw.set(createHmac("sha256", KEY).update(raw.subarray(0, 32)).digest().subarray(0, 8), 32);
  return raw;
}

function harness(options: { family?: string | null; enabled?: boolean; lookupError?: boolean } = {}) {
  let handler: (request: Request) => Promise<Response>;
  let ingestions = 0;
  let claims = 0;
  const queued = { id: "cmd", device_id: 1001, command_sequence_id: 19, status: "pending",
    command_type: "set_profile", command_payload: { profile: "active" },
    expires_at: new Date(Date.now() + 60000).toISOString() };
  let gatewayLookups = 0;
  const seen = new Set<string>();
  const db = {
    from(table: string) {
      let update: object | undefined;
      const filters: Record<string, unknown> = {};
      return {
        select() { return this; },
        update(patch: object) { update = patch; return this; },
        gt(key: string, at: string) { assert.equal(key, "expires_at"); assert(queued.expires_at > at); return this; },
        eq(key: string, value: unknown) { filters[key] = value; return this; },
        async maybeSingle() {
          let row: Record<string, unknown> | null = null;
          if (table === "device_commands") row = queued;
          if (table === "devices") row = { device_id: 1001, enabled: true, household_id: "family-a" };
          if (table === "device_ingest_credentials") row = { device_id: 1001, enabled: true, token_hash: hash(TOKEN) };
          if (table === "gateway_ingest_credentials") row = { gateway_guid16: 16, enabled: true, token_hash: hash(HUB_TOKEN) };
          if (table === "gateways") {
            gatewayLookups++;
            if (options.lookupError) return { data: null, error: { code: "PGRST303" } };
            row = { gateway_guid16: 16, enabled: options.enabled ?? true,
              household_id: options.family === undefined ? "family-a" : options.family };
          }
          if (!row || Object.entries(filters).some(([key, value]) => row![key] !== value)) row = null;
          if (row && update) Object.assign(row, update);
          return { data: row, error: null };
        },
      };
    },
    async rpc(name: string, args: Record<string, unknown>) {
      if (name === "bluepaws_claim_next_device_command" && args.requested_transport === "lora_hub") {
        claims++;
        queued.status = "sent";
        return { data: [queued], error: null };
      }
      if (name !== "ingest_tlv_observation") return { data: [], error: null };
      ingestions++;
      // Stand-in for the existing SQL HMAC/dedup checks: assert the handler
      // passes the original authenticated bytes, tag and hash unchanged.
      const raw = Buffer.from(args.p_payload_b64 as string, "base64");
      assert.equal(args.p_hmac_body_b64, raw.subarray(0, -8).toString("base64"));
      assert.equal(args.p_payload_hash, createHash("sha256").update(raw).digest("hex"));
      const expected = createHmac("sha256", KEY).update(raw.subarray(0, -8)).digest().subarray(0, 8).toString("hex");
      const valid = expected === args.p_hmac_tag_hex;
      const duplicate = seen.has(args.p_payload_hash as string);
      if (valid) seen.add(args.p_payload_hash as string);
      return { data: [{ accepted: valid, duplicate, observation_id: 1, position_id: null,
        received_at: new Date().toISOString(), error_code: valid ? null : "invalid_hmac" }], error: null };
    },
  };
  runInNewContext(code, {
    ...tlv, commandEnvelope, crypto, TextEncoder, Response, console: { error() {}, warn() {} },
    createClient: () => db,
    Deno: { env: { get: () => "synthetic-only" }, serve: (fn: typeof handler) => { handler = fn; } },
  });
  return {
    get claims() { return claims; },
    queued,
    get ingestions() { return ingestions; },
    get gatewayLookups() { return gatewayLookups; },
    async send(destination = 16, route = "cellular_direct", token = TOKEN, corrupt = false, v3 = false, window = false, ack = 0, age = 0) {
      const raw = v3 ? new Uint8Array(64) : packet(destination);
      if (v3) {
        raw.set([3, 233, 3, destination, 0, 42, 0, 3]);
        if (ack) {
          raw[7] = 1; raw[12] = ack; raw[14] = 0x21; raw[16] = 2;
          raw[48] = 1; raw[49] = 2;
        }
        raw.set(createHmac("sha256", KEY).update(raw.subarray(0, 56)).digest().subarray(0, 8), 56);
      }
      if (corrupt) raw[raw.length - 1] ^= 1;
      const wrapper = route === "cellular_direct" ? { link_type: "lte" } :
        { link_type: "lora", gateway_guid16: "0010", gateway_rx_time_unix: Math.floor(Date.now()/1000) - age, ...(window ? { command_window: true } : {}) };
      return handler!(new Request("https://local.invalid/ingest-position", {
        method: "POST", headers: { "Content-Type": "application/json", Authorization: `Bearer ${token}` },
        body: JSON.stringify({ format: v3 ? "data_payload_v3" : "tlv", ingest_path: route, ...wrapper, payload_b64: tlv.bytesToBase64(raw) }),
      }));
    },
  };
}

test("actual handler accepts affiliated hub destination over LTE and LoRa; duplicates stay identical", async () => {
  const h = harness();
  assert.equal((await h.send()).status, 201);
  const second = await h.send(16, "lora_hub", HUB_TOKEN);
  assert.equal(second.status, 200);
  assert.equal((await second.json()).duplicate, true);
  assert.equal(h.ingestions, 2);
});

test("LTE destination authorization rejects other Family, disabled, missing and unassigned hubs", async () => {
  for (const options of [{ family: "family-b" }, { family: null }, { enabled: false }]) {
    const h = harness(options);
    assert.equal((await h.send()).status, 401);
    assert.equal(h.ingestions, 0);
  }
  const missing = harness();
  assert.equal((await missing.send(32)).status, 401);
  assert.equal(missing.ingestions, 0);
});

test("lookup failure is retryable, not an authorization bypass", async () => {
  const h = harness({ lookupError: true });
  assert.equal((await h.send()).status, 503);
  assert.equal(h.ingestions, 0);
});

test("legacy cloud destination still works without a hub lookup", async () => {
  const h = harness({ lookupError: true });
  assert.equal((await h.send(0)).status, 201);
  assert.equal(h.gatewayLookups, 0);
});

test("routing does not bypass bearer/HMAC checks or permit another relay", async () => {
  const h = harness();
  assert.equal((await h.send(16, "cellular_direct", "wrong".repeat(8))).status, 401);
  assert.equal((await h.send(32, "lora_hub", HUB_TOKEN)).status, 400);
  assert.equal(h.ingestions, 0);
  assert.equal((await h.send(16, "cellular_direct", TOKEN, true)).status, 401);
});

test("v3 check-in deduplicates across transports and rejects an incorrect tag", async () => {
  const h = harness();
  const first = await h.send(16, "cellular_direct", TOKEN, false, true);
  assert.equal(first.status, 201);
  assert.equal((await first.json()).format, "data_payload_v3");
  assert.equal((await h.send(16, "lora_hub", HUB_TOKEN, false, true)).status, 200);
  assert.equal((await h.send(16, "cellular_direct", TOKEN, true, true)).status, 401);
});

test("Wio reference packet, fixed length, optional fields and control separation", () => {
  const raw = Buffer.from("03a7042000ffff0052677c6a00001101fffff532f01eca48aafe0c00090008d6ff244d740e000402010340e20100ffff0000000000000000fd353699e3600745","hex");
  const p = tlv.parseTlvPacket(raw);
  assert.equal(p.longitude, -2.2394678);
  assert.equal(p.latitude, 51.9058165);
  assert.equal(p.tlvs.altitude_m, -42);
  assert.equal(p.tlvs.battery_soc_pct, 0);
  assert.equal(p.timeUnix, 1786537810);
  assert.equal(p.flags, 13);
  assert.equal(p.messageSequenceId, 65535);
  assert.throws(() => tlv.parseTlvPacket(raw.subarray(0,63)));
  for (const [offset,value] of [[7,1],[7,2],[7,5],[15,16],[37,101],[48,1],[55,1],[16,0]]) {
    const bad = Buffer.from(raw);
    bad[offset] = value;
    assert.throws(() => tlv.parseTlvPacket(bad));
  }
  raw.fill(0,8,56);
  raw[7] = 3;
  const wake = tlv.parseTlvPacket(raw);
  assert.equal(wake.batteryMillivolts, null);
  assert.equal(wake.latitude, null);
  assert.equal(wake.txReason, 7);
});

test("only a fresh authenticated V3 window claims a command, only its signed result completes it", async () => {
  const h = harness();
  const send = (ack = 0, corrupt = false) => h.send(16, "lora_hub", HUB_TOKEN, corrupt, true, !ack, ack);
  assert.equal((await send(0,true)).status, 401);
  assert.equal(h.claims, 0);
  assert.equal((await (await send()).json()).command.sequence_id, 19);
  assert.equal((await send()).status, 200);
  assert.equal(h.claims, 1);
  assert.equal((await send(19,true)).status, 401);
  assert.equal((await (await send(18)).json()).acked_command, null);
  assert.equal(h.queued.status, "sent");
  assert.equal((await (await send(19)).json()).acked_command.status, "acked");
  assert.equal(h.claims, 1);
});

test("offline replay, omitted window and cancelled commands cannot dispatch or complete", async () => {
  const h = harness();
  await h.send(16,"lora_hub",HUB_TOKEN,false,true,true,0,60);
  assert.equal(h.claims,0);
  const other = harness();
  await other.send(16,"lora_hub",HUB_TOKEN,false,true);
  assert.equal(other.claims,0);
  h.queued.status="cancelled";
  await h.send(16,"lora_hub",HUB_TOKEN,false,true,false,19);
  assert.equal(h.queued.status,"cancelled");
});
