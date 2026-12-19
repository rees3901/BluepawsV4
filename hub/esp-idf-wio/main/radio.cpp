#include "radio.h"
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

void receive() {
    uint8_t meta[2], buf[v3::size], signal[3];
    if(!command({0x13,0},meta,2)||meta[0]!=sizeof(buf)) return;
    CatTelemetry t{};
    if(!command({0x1e,meta[1],0},buf,meta[0]) ||
       !packet::decode_report(buf,meta[0],gateway,authenticate,t)) return;
    ++packets;
    t.received_at_ms=esp_timer_get_time()/1000;
    if(command({0x14,0},signal,3)) {
        t.rssi=-signal[0]/2;
        t.snr=int8_t(signal[1])/4.f;
    }
    xQueueSend(reports,&t,0);
}
void listen(void *) {
    if(configure()) {
        packets=0;
        for(;;) {
            vTaskDelay(pdMS_TO_TICKS(50));
            uint8_t irq[2];
            if(!command({0x12,0},irq,2)) break;
            if(!irq[1]) continue;
            if((irq[1]&0x62)==2) receive();
            if(!command({2,irq[0],irq[1]})) break;
        }
    }
    packets=-1;
    vTaskDelete(nullptr);
}
} // namespace

void radio_start() {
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
