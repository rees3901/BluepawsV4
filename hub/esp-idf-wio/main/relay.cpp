#include "relay.h"
#include "home_hub_cloud.h"
#if __has_include("home_hub_secrets.h")
#include "home_hub_secrets.h"
#endif
#ifndef HOME_HUB_GATEWAY_TOKEN
#define HOME_HUB_GATEWAY_TOKEN ""
#endif
#include "home_hub_config.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "mbedtls/base64.h"
#include "cJSON.h"
#include <ctime>
#include <cstdio>
#include <cstring>

namespace relay {
using namespace bluepaws;
namespace {
QueueHandle_t uplinks, downlinks;

bool online() {
    const auto s = cloud::status();
    return s.wifi_station_connected && s.effective_mode != hub::CommunicationsMode::OffGrid &&
           s.requested_mode != hub::CommunicationsMode::OffGrid && time(nullptr)>1700000000;
}

const cJSON* field(const cJSON* obj,const char* key) {
    return cJSON_GetObjectItemCaseSensitive(obj,key);
}
bool is(const cJSON* obj,const char* key,const char* text) {
    const auto* value=field(obj,key);
    return cJSON_IsString(value) && !strcmp(value->valuestring,text);
}
uint32_t number(const cJSON* obj,const char* key,uint32_t limit=UINT32_MAX) {
    const auto* v=field(obj,key);
    if (!cJSON_IsNumber(v) || !(v->valuedouble>0 && v->valuedouble<=limit)) return 0;
    const auto n=uint32_t(v->valuedouble);
    return n==v->valuedouble ? n : 0;
}

void schedule(const Report& report,const cJSON* cmd) {
    Command c{};
    c.expires=number(cmd,"expires_unix");
    c.deadlineUs=report.receivedUs+(v3::windowMs-1500)*1000LL;
    if (!online() || c.expires<=time(nullptr)+1 || esp_timer_get_time()>=c.deadlineUs) return;
    const auto* args=field(cmd,"payload");
    auto& m=c.message;
    m.source=v3::wio;
    m.destination=v3::get16(report.frame+1);
    m.sequence=number(cmd,"sequence_id",65535);
    m.type=v3::Type::Command;
    m.valid=v3::Reference;
    m.reference=v3::get16(report.frame+5);
    if (is(cmd,"type","set_profile") || is(cmd,"type","exit_lost_alert")) {
        const bool exit=is(cmd,"type","exit_lost_alert");
        const char* key=exit ? "fallback_profile" : "profile";
        m.action=v3::Profile;
        if (is(args,key,"power_save")) m.value=0;
        else if (is(args,key,"normal")) m.value=1;
        else if (is(args,key,"active") || (exit && !field(args,key))) m.value=2;
        else if (!exit && is(args,key,"lost_alert")) m.value=3;
        else return;
    } else if (is(cmd,"type","enter_lost_alert")) {
        m.action=v3::Profile;
        m.value=3;
    } else if (is(cmd,"type","led_find")) {
        if (is(args,"action","flash")) m.action=v3::Flash;
        else if (is(args,"action","stop")) m.action=v3::Stop;
        else if (is(args,"action","repeat")) {
            m.action=v3::Repeat;
            m.duration=number(args,"duration_s",14400);
            m.interval=number(args,"interval_s",600);
        }
    } else if (is(cmd,"type","request_status")) m.action=v3::Status;
    else if (is(cmd,"type","force_report")) m.action=v3::ForceReport;
    if (v3::downlink(m,m.destination,m.reference) && !xQueueSend(downlinks,&c,0))
        ESP_LOGW("relay","Command queue full");
}

struct Response { char data[3072]; size_t used; };
esp_err_t collect(esp_http_client_event_t* e) {
    if (e->event_id!=HTTP_EVENT_ON_DATA || e->data_len<=0) return ESP_OK;
    auto& r=*static_cast<Response*>(e->user_data);
    if (r.used+e->data_len>=sizeof(r.data)) { r.used=sizeof(r.data); return ESP_FAIL; }
    memcpy(r.data+r.used,e->data,e->data_len);
    r.used+=e->data_len;
    return ESP_OK;
}

bool post(const Report& r) {
    unsigned char encoded[92]{};
    size_t len=0;
    if (mbedtls_base64_encode(encoded,sizeof(encoded),&len,r.frame,sizeof(r.frame))) return false;
    const auto age=esp_timer_get_time()-r.receivedUs;
    const auto received=time(nullptr)-age/1000000;
    char body[512], auth[256];
    const int n=snprintf(body,sizeof(body),
        "{\"format\":\"data_payload_v3\",\"payload_b64\":\"%s\",\"ingest_path\":\"lora_hub\","
        "\"link_type\":\"lora\",\"gateway_guid16\":\"%s\",\"gateway_rx_time_unix\":%lld,"
        "\"link_rssi_dbm\":%d,\"link_snr_db\":%.2f,\"command_window\":%s}",
        encoded, HOME_HUB_GATEWAY_GUID, (long long)received,r.rssi,double(r.snr),
        age<5000000 && r.frame[7]!=uint8_t(v3::Type::Ack) ? "true":"false");
    if (n<=0 || n>=int(sizeof(body)) ||
        snprintf(auth,sizeof(auth),"Bearer %s",HOME_HUB_GATEWAY_TOKEN)>=int(sizeof(auth))) return false;
    Response response{};
    esp_http_client_config_t cfg{};
    cfg.url=HOME_HUB_INGEST_URL;
    cfg.crt_bundle_attach=esp_crt_bundle_attach;
    cfg.disable_auto_redirect=true;
    cfg.event_handler=collect;
    cfg.user_data=&response;
    cfg.timeout_ms=4000;
    auto http=esp_http_client_init(&cfg);
    if (!http) return false;
    esp_http_client_set_method(http,HTTP_METHOD_POST);
    esp_http_client_set_header(http,"Authorization",auth);
    esp_http_client_set_header(http,"Content-Type","application/json");
    esp_http_client_set_post_field(http,body,n);
    const int code=esp_http_client_perform(http)==ESP_OK ? esp_http_client_get_status_code(http):0;
    esp_http_client_cleanup(http);
    if ((code!=200 && code!=201) || response.used>=sizeof(response.data)) {
        ESP_LOGW("relay","Ingest failed HTTP %d",code);
        return code==400 || code==409;
    }
    auto* root=cJSON_Parse(response.data);
    const auto* seq=field(root,"message_id");
    const bool ok=cJSON_IsTrue(field(root,"accepted")) &&
        number(root,"device_id")==v3::get16(r.frame+1) && cJSON_IsNumber(seq) &&
        seq->valuedouble==v3::get16(r.frame+5);
    if (ok && r.frame[7]!=uint8_t(v3::Type::Ack) && cJSON_IsObject(field(root,"command")))
        schedule(r,field(root,"command"));
    cJSON_Delete(root);
    return ok;
}

void worker(void*) {
    Report r{};
    for (;;) {
        if (!online()) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        if (!xQueueReceive(uplinks,&r,pdMS_TO_TICKS(500))) continue;
        if (!online() || !post(r)) {
            if (!xQueueSend(uplinks,&r,0)) ESP_LOGW("relay","Retry queue full");
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }
}
} // namespace

void start() {
    if (strlen(HOME_HUB_GATEWAY_TOKEN)<16) return;
    // Keep internal RAM available for Wi-Fi and the local HTTP server.
    constexpr auto caps=MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    uplinks=xQueueCreateWithCaps(64,sizeof(Report),caps);
    downlinks=xQueueCreateWithCaps(8,sizeof(Command),caps);
    if (!uplinks || !downlinks || xTaskCreateWithCaps(worker,"rf_relay",14336,nullptr,3,nullptr,caps)!=pdPASS) {
        ESP_LOGE("relay","Relay unavailable");
        uplinks=nullptr;
    }
}
void enqueue(const Report& r) {
    if (!uplinks) return;
    if (xQueueSend(uplinks,&r,0)) return;
    Report old{};
    xQueueReceive(uplinks,&old,0);
    xQueueSend(uplinks,&r,0);
    ESP_LOGW("relay","RAM full, oldest report dropped");
}
bool pending(Command& c) {
    return downlinks && xQueueReceive(downlinks,&c,0) && online();
}
}
