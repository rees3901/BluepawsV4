# Home Hub

The canonical hardware for new Home Hub work is the [Seeed Studio Wio
Tracker L2 Pro](esp-idf-wio/README.md). The GUITION S3 and P4 remain
separate builds. The Wio target shares their application and services.

This directory contains every Home Hub implementation and its shared supporting
material:

- `platformio/` — the Heltec Wireless Tracker V2 ESP32-S3 prototype. Its embedded
  LittleFS dashboard is in `platformio/data/`.
- `esp-idf-p4/` — the ESP-IDF implementation for the Guition ESP32-P4 testbed.
- `maps/` — tooling inputs and documentation for offline map packs.
- `tests/esp-idf-p4/` — host-side tests for the ESP-IDF core component.

The PlatformIO environment retains the name `hub` for command-line and CI
compatibility.

## Offline browser access

Join `BluePaws.local_IP:192.168.4.1`, stay connected if your phone reports no internet,
and open `http://192.168.4.1/` in Chrome, Safari or your usual browser.
Both hub firmware variants serve the dashboard directly without a captive
portal, wildcard DNS or portal redirects. `http://bluepaws.local/` remains an
optional local hostname. Updating existing hardware requires flashing the
firmware and bundled web filesystem.
