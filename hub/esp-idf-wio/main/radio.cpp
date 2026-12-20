#include "radio.h"
#include "relay.h"
#include "esp_log.h"
#include <ctime>
#include "packet.h"
#include "home_hub_config.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "mbedtls/md.h"
extern "C" {
#include "mbedtls/constant_time.h"
}
#include <atomic>
#include <iterator>
#include <cstdlib>
#include <initializer_list>
#include <cstring>
#include <cstdio>
#include <algorithm>

namespace {
using namespace bluepaws;
struct CollarKey { uint16_t id; uint8_t bytes[32]; };
constexpr CollarKey keys[]={
#if __has_include("collar_keys.inc")
#include "collar_keys.inc"
#endif
    {0,{}}
};
spi_device_handle_t radio;
QueueHandle_t reports;
std::atomic<int> packets{-1};

bool command(std::initializer_list<uint8_t> tx,uint8_t *reply=nullptr,size_t count=0) {
    uint8_t buf[72]{}, rx[72]{};
    if(tx.size()+count>sizeof(buf)) return false;
    std::copy(tx.begin(),tx.end(),buf);
    for(int i=0;gpio_get_level(GPIO_NUM_8);++i) {
        if(i>=100) return false;
        vTaskDelay(1);
    }
    spi_transaction_t t{};
    t.tx_buffer=buf;
    t.rx_buffer=rx;
    t.length=(tx.size()+count)*8;
    if(spi_device_polling_transmit(radio,&t)!=ESP_OK) return false;
    if(reply) memcpy(reply,rx+tx.size(),count);
    return true;
}

bool configure() {
    spi_bus_config_t pins{};
    // SX1262 ReadBuffer needs 3 command bytes plus the 64-byte V3 frame.
    pins.max_transfer_sz=72;
    pins.sclk_io_num=4;
    pins.miso_io_num=5;
    pins.mosi_io_num=6;
    pins.quadwp_io_num=pins.quadhd_io_num=-1;
    spi_device_interface_config_t cfg{};
    cfg.clock_speed_hz=4000000;
    cfg.spics_io_num=21;
    cfg.queue_size=1;
    if(spi_bus_initialize(SPI2_HOST,&pins,SPI_DMA_CH_AUTO)!=ESP_OK ||
       spi_bus_add_device(SPI2_HOST,&cfg,&radio)!=ESP_OK) return false;
    gpio_set_direction(GPIO_NUM_8,GPIO_MODE_INPUT);
    gpio_set_direction(GPIO_NUM_7,GPIO_MODE_OUTPUT);
    gpio_set_level(GPIO_NUM_7,0);
    vTaskDelay(pdMS_TO_TICKS(5));
    gpio_set_level(GPIO_NUM_7,1);
    vTaskDelay(pdMS_TO_TICKS(30));
    // UK BluePaws receive profile. DIO3 TCXO 3 V, DIO2 RF switch.
    constexpr uint32_t freq=(869500000ULL<<25)/32000000;
    uint8_t sync[2]{};
    return command({0x80,0}) && command({0x97,6,0,2,0}) &&
        command({0x9d,1}) && command({0x98,0xd7,0xdb}) &&
        command({0x8a,1}) &&
        command({0x86,uint8_t(freq>>24),uint8_t(freq>>16),uint8_t(freq>>8),uint8_t(freq)}) &&
        command({0x8f,0,0}) && command({0x8b,10,4,2,0}) &&
        command({0x8c,0,8,0,v3::size,1,0}) && command({0x0d,7,0x40,0x14,0x24}) &&
        command({0x1d,7,0x40,0},sync,2) && sync[0]==0x14 && sync[1]==0x24 &&
        command({8,0,0x62,0,0,0,0,0,0}) && command({2,255,255}) &&
        command({0x82,255,255,255});
}

constexpr auto gateway = packet::hub_id(HOME_HUB_LORA_DESTINATION);
static_assert(gateway && gateway % 16 == 0, "Invalid Home Hub ID");

bool authenticate(uint16_t source, const uint8_t *buf, size_t body) {
    const auto *key=std::find_if(std::begin(keys),std::end(keys),
        [&](const CollarKey &k){return k.id==source;});
    if(!source || key==std::end(keys)) return false;
    uint8_t digest[32];
    return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
           key->bytes,sizeof(key->bytes),buf,body,digest)==0 &&
           mbedtls_ct_memcmp(digest,buf+body,v3::tag_size)==0;
}

static_assert(gateway == v3::wio);
uint16_t receiptSequence;

// SX1262 SPI is owned only by the radio task. Reserve a conservative
// 1 second per 64-byte SF10 transmission in a rolling hour.
bool budget(int64_t now) {
    static int64_t sent[350]{};
    static unsigned slot = 0;
    if (sent[slot] && now - sent[slot] < 3600000000LL) return false;
    sent[slot] = now;
    slot = (slot + 1) % std::size(sent);
    return true;
}

bool transmit(const v3::Payload& m) {
    const auto *key = std::find_if(std::begin(keys),std::end(keys),
        [&](const CollarKey& k){ return k.id == m.destination; });
    v3::Frame frame{};
    if (key == std::end(keys) || !v3::encode(m,key->bytes,frame) ||
        !budget(esp_timer_get_time())) return false;
    uint8_t tx[66]{0x0e,0};
    memcpy(tx+2,frame,sizeof(frame));
    spi_transaction_t t{};
    t.tx_buffer = tx;
    t.length = sizeof(tx)*8;
    bool done = false;
    if (command({0x80,0}) && command({0x95,2,2,0,1}) &&
        command({0x8e,22,4}) && command({8,2,1,0,0,0,0,0,0}) &&
        command({2,255,255}) && command({0xc0,0}) &&
        spi_device_polling_transmit(radio,&t)==ESP_OK &&
        command({0x83,1,0,0})) {
        const auto end = esp_timer_get_time()+1200000;
        while (esp_timer_get_time()<end) {
            vTaskDelay(1);
            uint8_t irq[2]{};
            if (!command({0x12,0},irq,2) || (irq[0]&2)) break;
            if (irq[1]&1) { done=true; break; }
        }
    }
    if (!command({0x80,0}) || !command({2,255,255}) ||
        !command({8,0,0x62,0,0,0,0,0,0}) || !command({0x82,255,255,255})) {
        ESP_LOGE("rf","RX restore failed");
        return false;
    }
    return done;
}

void receive() {
    uint8_t meta[2], signal[3];
    relay::Report report{};
    auto& buf=report.frame;
    if(!command({0x13,0},meta,2)||meta[0]!=sizeof(buf) ||
       !command({0x1e,meta[1],0},buf,meta[0])) return;
    report.receivedUs=esp_timer_get_time();
    CatTelemetry t{};
    v3::Payload m{};
    if (!v3::decode(buf,sizeof(buf),authenticate,m) || m.destination!=gateway || !(m.source&15)) return;
    const bool result=v3::applied(m);
    if (!result && !packet::decode_report(buf,sizeof(buf),gateway,authenticate,t)) return;
    ++packets;
    if(command({0x14,0},signal,3)) {
        report.rssi=-signal[0]/2;
        report.snr=int8_t(signal[1])/4.f;
    }
    if (!result) {
        t.received_at_ms=report.receivedUs/1000;
        t.rssi=report.rssi;
        t.snr=report.snr;
        if (xQueueSend(reports,&t,0)!=pdTRUE) ESP_LOGW("rf","Map queue full");
    }
    relay::enqueue(report);
    if (!result) {
        vTaskDelay(pdMS_TO_TICKS(100));
        if (!transmit(v3::reply(m,++receiptSequence))) ESP_LOGW("rf","Receipt TX skipped or failed");
    }
}
void listen(void *) {
    if(configure()) {
        packets=0;
        for(;;) {
            vTaskDelay(pdMS_TO_TICKS(50));
            uint8_t irq[2];
            if(!command({0x12,0},irq,2)) break;
            if (irq[0] || irq[1]) {
                if(!command({2,irq[0],irq[1]})) break;
                if((irq[1]&0x62)==2) receive();
            }
            relay::Command next{};
            if (relay::pending(next) && esp_timer_get_time()<next.deadlineUs &&
                time(nullptr)<next.expires && !transmit(next.message))
                ESP_LOGW("rf","Command TX skipped or failed");
        }
    }
    packets=-1;
    vTaskDelete(nullptr);
}
} // namespace

void radio_start() {
    relay::start();
    reports=xQueueCreate(8,sizeof(bluepaws::CatTelemetry));
    if(reports) xTaskCreate(listen,"sx1262_rx",6144,nullptr,3,nullptr);
}
void radio_drain(bluepaws::CatStore &store) {
    bluepaws::CatTelemetry t{};
    for(int i=0;reports && i<8 && xQueueReceive(reports,&t,0);++i) {
        if(store.apply(t)==bluepaws::ApplyResult::Added) {
            char name[20];
            snprintf(name,sizeof(name),"Collar %04X",t.device_id);
            store.setName(t.device_id,name);
        }
    }
}
const char *radio_status() {
    static char buf[16];
    int n=packets.load();
    if(n<0) return "off";
    snprintf(buf,sizeof(buf),"%d",n);
    return buf;
}
