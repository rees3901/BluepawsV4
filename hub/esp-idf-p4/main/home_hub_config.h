#ifndef BLUEPAWS_HOME_HUB_CONFIG_H
#define BLUEPAWS_HOME_HUB_CONFIG_H

// Non-secret defaults for the first ESP32-P4 cloud-sync build. Override these
// in the ignored home_hub_secrets.h when moving the unit to another network.
#ifndef HOME_HUB_WIFI_SSID
#define HOME_HUB_WIFI_SSID "Reesnet Guest"
#endif
#ifndef HOME_HUB_WIFI_PASSWORD
#define HOME_HUB_WIFI_PASSWORD ""
#endif
#ifdef BLUEPAWS_WIO
#define HOME_HUB_GATEWAY_GUID "0040"
// Keep receiving the existing collar fleet while it still targets 0020.
#define HOME_HUB_LORA_DESTINATION "0020"
#else
#define HOME_HUB_GATEWAY_GUID "0020"
#endif
#define HOME_HUB_INGEST_URL \
    "https://ykcdaonkvwemedotdpdr.supabase.co/functions/v1/ingest-position"
#define HOME_HUB_SNAPSHOT_URL \
    "https://ykcdaonkvwemedotdpdr.supabase.co/functions/v1/hub-snapshot" \
    "?gateway_guid16=" HOME_HUB_GATEWAY_GUID "&limit=1"
#define HOME_HUB_SYNC_INTERVAL_MS 5000
#define HOME_HUB_SYNC_MAX_BACKOFF_MS 60000
#define HOME_HUB_WIFI_RECOVERY_MS 30000

// Temporary daughterboard substitutes. Keep this switch explicit so the
// simulated position/battery disappear in one change when real telemetry is
// connected. Mode, Wi-Fi, Bluetooth, uptime and heap are never simulated.
#define HOME_HUB_TESTBED_SIMULATED_TELEMETRY 1
#define HOME_HUB_TESTBED_LATITUDE 51.905879
#define HOME_HUB_TESTBED_LONGITUDE -2.239486
#define HOME_HUB_TESTBED_RADIUS_METRES 5.0

#endif
