// Seeed Studio Wio Tracker L2 Pro
#include "board.h"
#include "battery.h"
#include "radio.h"
#include "esp_lvgl_port.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "driver/sdmmc_host.h"
#include "esp_vfs_fat.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "home_hub_testbed_telemetry.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr char tag[] = "wio";
i2c_master_bus_handle_t bus;
i2c_master_dev_handle_t expander, leds, touch;
spi_device_handle_t lcd;
int fingers, pinch, separation;

bool attach(int address, i2c_master_dev_handle_t &dev) {
    i2c_device_config_t cfg{};
    cfg.device_address = address;
    cfg.scl_speed_hz = 100000;
    // A warm USB reset can leave the peripheral bus busy during boot.
    for (int attempt=0; attempt<4; ++attempt) {
        const auto result=i2c_master_probe(bus,address,75);
        if (result==ESP_OK) return i2c_master_bus_add_device(bus,&cfg,&dev)==ESP_OK;
        if (result==ESP_ERR_TIMEOUT) i2c_master_bus_reset(bus);
        vTaskDelay(pdMS_TO_TICKS(60));
    }
    ESP_LOGW(tag,"I2C device 0x%02x unavailable",address);
    return false;

}
bool reg(i2c_master_dev_handle_t dev, uint8_t addr, uint8_t value) {
    uint8_t data[]{addr,value};
    return dev && i2c_master_transmit(dev,data,2,50)==ESP_OK;
}
void delay_ms(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

bool power() {
    i2c_master_bus_config_t cfg{};
    cfg.i2c_port = I2C_NUM_0;
    cfg.sda_io_num = GPIO_NUM_47;
    cfg.scl_io_num = GPIO_NUM_48;
    cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    cfg.flags.enable_internal_pullup = true;
    if (i2c_new_master_bus(&cfg,&bus)!=ESP_OK) return false;
    delay_ms(150);
    if (!attach(0x21,expander)) return false;
    // P0.0-2 inputs, GT911 INT low selects 0x5d. Keep USB OTG and audio off.
    // P1.7 enables the battery divider. Keep it high across GNSS reset.
    if (!reg(expander,2,0x30) || !reg(expander,3,0xe2) ||
        !reg(expander,6,7) || !reg(expander,7,0)) return false;
    delay_ms(60);
    if (!reg(expander,2,0x70) || !reg(expander,3,0xe1)) return false;
    delay_ms(150);
    if (!attach(0x5d,touch)) ESP_LOGW(tag,"GT911 unavailable");
    if (!attach(0x2c,leds) || !reg(leds,0,1) || !reg(leds,1,1) ||
        !reg(leds,2,0) || !reg(leds,4,0x4e) || !reg(leds,5,0xf0)) return false;
    for(int i=0;i<4;++i) if(!reg(leds,0x14+i,180)) return false;
    return reg(leds,2,15) && reg(leds,15,0x55);
}

bool send(uint8_t cmd, const void *data=nullptr, size_t len=0, bool pixels=false) {
    spi_transaction_t t{};
    t.cmd = pixels ? 0x32 : 2;
    t.addr = cmd << 8;
    t.length = len*8;
    // Command-only rows (e.g. sleep out) must omit the SPI data phase.
    t.tx_buffer = len ? data : nullptr;
    if (pixels) t.flags = SPI_TRANS_MODE_QIO;
    return spi_device_polling_transmit(lcd,&t)==ESP_OK;
}
bool panel() {
    spi_bus_config_t pins{};
    pins.sclk_io_num=42;
    pins.data0_io_num=41;
    pins.data1_io_num=40;
    pins.data2_io_num=39;
    pins.data3_io_num=38;
    pins.max_transfer_sz=320*12*2;
    spi_device_interface_config_t cfg{};
    cfg.command_bits=8;
    cfg.address_bits=24;
    cfg.clock_speed_hz=40000000;
    cfg.spics_io_num=46;
    cfg.flags=SPI_DEVICE_HALFDUPLEX;
    cfg.queue_size=1;
    if(spi_bus_initialize(SPI3_HOST,&pins,SPI_DMA_CH_AUTO)!=ESP_OK ||
       spi_bus_add_device(SPI3_HOST,&cfg,&lcd)!=ESP_OK || !send(1)) return false;
    delay_ms(120);
    // NV3031B factory timing, bias and gamma registers. Landscape RGB565.
    static constexpr uint8_t init[][10]={
        {0xfd,2,6,8},{0x60,1,12},{0x61,2,7,4},{0xb4,1,1},{0xb1,3,15,2,3},
        {0xb5,4,2,2,10,20},{0xb6,5,0x44,1,0x9f,0,2},{0xdf,1,17},{0x67,1,33},
        {0x68,4,0x90,0x4f,0x27,0x21},{0xe1,2,32,105},{0xe4,2,105,32},
        {0xe2,6,16,18,18,48,57,63},{0xe5,6,63,51,45,18,18,16},
        {0xe0,8,6,6,11,18,17,17,14,25},{0xe3,8,25,19,20,20,20,18,8,5},
        {0xe6,2,0,255},{0xe7,6,1,4,3,3,0,18},{0xe8,3,0,112,0},
        {0xec,1,84},{0xfd,2,250,252},{0x3a,1,0x55},{0x11,0}};
    for(auto &row:init) if(!send(row[0],row+2,row[1])) return false;
    delay_ms(120);
    uint8_t orientation=0xa0, zero=0;
    return send(0x36,&orientation,1) && send(0x20) && send(0x29,&zero,1);
}

// Keep the shared 480x320 UI in PSRAM. Sample to the 320x240 glass in strips.
void flush(lv_display_t *display,const lv_area_t *,uint8_t *buf) {
    static DMA_ATTR uint16_t strip[12][320];
    auto *src=reinterpret_cast<uint16_t *>(buf);
    for(int y=0;y<240;y+=12) {
        for(int j=0;j<12;++j)
            for(int x=0;x<320;++x)
                strip[j][x]=__builtin_bswap16(src[((y+j)*4/3)*480+x*3/2]);
        const uint8_t cols[]={0,0,1,63}, rows[]={0,uint8_t(y),0,uint8_t(y+11)};
        if(!send(0x2a,cols,4)||!send(0x2b,rows,4)||!send(0x2c)||
           !send(0x2c,strip,sizeof(strip),true)) {
            ESP_LOGE(tag,"LCD write failed");
            break;
        }
    }
    lv_display_flush_ready(display);
}

lv_point_t point;
void read_touch(lv_indev_t *,lv_indev_data_t *out) {
    uint8_t addr[]={0x81,0x4e}, data[17]{};
    if(i2c_master_transmit_receive(touch,addr,2,data,sizeof(data),30)!=ESP_OK) {
        fingers=0;
    } else if(data[0]&0x80) {
        uint8_t ack[]={0x81,0x4e,0};
        i2c_master_transmit(touch,ack,3,30);
        fingers=data[0]&15;
        const auto coord=[&](int i){return data[i]+256*data[i+1];};
        if(fingers) {
            point.x=(319-std::min(319,coord(4)))*3/2;
            point.y=std::min(239,coord(2))*4/3;
        }
        if(fingers==2) {
            int d=std::hypot(coord(2)-coord(10),coord(4)-coord(12));
            if(separation && std::abs(d-separation)>22) {
                pinch=d>separation?1:-1;
                separation=d;
            } else if(!separation) separation=d;
        } else separation=pinch=0;
    }
    out->point=point;
    out->state=fingers?LV_INDEV_STATE_PRESSED:LV_INDEV_STATE_RELEASED;
}

using Sample=bluepaws::testbed::TelemetrySample;
Sample latest;
int64_t fix_time;
portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;

// Independent of GNSS updates. Never wait for I2C from LVGL or HTTP.
unsigned battery_mv;
int64_t battery_time;

unsigned read_cell(i2c_master_dev_handle_t adc) {
    // ADS1115 single shot, AIN0, +/-4.096 V, 128 SPS, comparator disabled.
    const uint8_t start[]{1,0xc3,0x83};
    if (i2c_master_transmit(adc,start,sizeof(start),30)!=ESP_OK) return 0;
    uint8_t bytes[2], reg_id=1;
    delay_ms(10);
    for (int retry=0; retry<5; ++retry) {
        if (i2c_master_transmit_receive(adc,&reg_id,1,bytes,2,30)!=ESP_OK) return 0;
        if (bytes[0]&0x80) {
            if (bytes[0]!=start[1] || bytes[1]!=start[2]) return 0;
            reg_id=0;
            if (i2c_master_transmit_receive(adc,&reg_id,1,bytes,2,30)!=ESP_OK) return 0;
            return wio_battery::millivolts((bytes[0]<<8)|bytes[1]);
        }
        delay_ms(3);
    }
    return 0;
}

void battery_task(void *) {
    i2c_master_dev_handle_t adc=nullptr;
    for (;;) {
        if (adc || attach(0x48,adc)) {
            unsigned samples[5];
            int n=0;
            for (int i=0; i<5; ++i) {
                unsigned mv=read_cell(adc);
                if (!mv) continue;
                int pos=n++;
                while (pos>0 && samples[pos-1]>mv) {
                    samples[pos]=samples[pos-1];
                    --pos;
                }
                samples[pos]=mv;
            }
            if (n>=3) {
                const auto now=esp_timer_get_time();
                portENTER_CRITICAL(&mux);
                const unsigned mv=samples[n/2];
                battery_mv=battery_mv && wio_battery::fresh(now-battery_time)
                    ? (3*battery_mv+mv+2)/4 : mv;
                battery_time=now;
                portEXIT_CRITICAL(&mux);
            }
        }
        delay_ms(5000);
    }
}

bool coordinate(const char *s,const char *dir,bool latitude,double &v) {
    char *end;
    double raw=strtod(s,&end);
    if(end==s||*end||!std::isfinite(raw)||raw<0||raw>18000||
       !dir[0]||dir[1]||!strchr(latitude?"NS":"EW",dir[0])) return false;
    double degrees=floor(raw/100), minutes=raw-degrees*100;
    v=degrees+minutes/60;
    if(*dir=='S'||*dir=='W') v=-v;
    return minutes<60 && std::abs(v)<=(latitude?90:180);
}
void parse(char *line) {
    char *star=strchr(line,'*');
    if(*line!='$'||!star||strlen(star)!=3) return;
    unsigned sum=0;
    for(char *p=line+1;p<star;++p) sum^=*p;
    char *end;
    if(strtoul(star+1,&end,16)!=sum||*end) return;
    *star=0;
    char *fields[7];
    for(auto &field:fields) if(!(field=strsep(&line,","))) return;
    if(strlen(fields[0])!=6||strcmp(fields[0]+3,"RMC")) return;
    Sample sample{};
    sample.has_position=!strcmp(fields[2],"A") &&
        coordinate(fields[3],fields[4],true,sample.latitude) &&
        coordinate(fields[5],fields[6],false,sample.longitude);
    const auto now=esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    latest=sample;
    fix_time=now;
    portEXIT_CRITICAL(&mux);
}
void gps(void *) {
    char buf[128]{};
    size_t n=0;
    for(;;) {
        uint8_t c;
        if(uart_read_bytes(UART_NUM_1,&c,1,pdMS_TO_TICKS(100))!=1) continue;
        if(c=='$') n=0;
        if(c=='\n'||c=='\r') {
            buf[n]=0;
            if(n) parse(buf);
            n=0;
        } else if(n<sizeof(buf)-1) buf[n++]=c;
    }
}
void start_gps() {
    uart_config_t cfg{};
    cfg.baud_rate=9600;
    cfg.data_bits=UART_DATA_8_BITS;
    cfg.stop_bits=UART_STOP_BITS_1;
    cfg.source_clk=UART_SCLK_DEFAULT;
    if(uart_param_config(UART_NUM_1,&cfg)!=ESP_OK ||
       uart_set_pin(UART_NUM_1,17,18,-1,-1)!=ESP_OK ||
       uart_driver_install(UART_NUM_1,2048,0,0,nullptr,0)!=ESP_OK ||
       xTaskCreate(gps,"l76k",4096,nullptr,3,nullptr)!=pdPASS)
        ESP_LOGE(tag,"GNSS UART unavailable");
}
} // namespace

Sample bluepaws::testbed::telemetrySample(uint32_t) {
    portENTER_CRITICAL(&mux);
    Sample s=latest;
    auto stamp=fix_time;
    unsigned mv=battery_mv;
    auto measured=battery_time;
    portEXIT_CRITICAL(&mux);
    if (mv && wio_battery::fresh(esp_timer_get_time()-measured)) {
        s.has_battery=true;
        s.battery_mv=mv;
        s.battery_percent=wio_battery::percent(mv);
    }
    if(esp_timer_get_time()-stamp>10000000) s.has_position=false;
    return s;
}

lv_display_t *hub_board_display_start() {
    if(!power()||!panel()) return nullptr;
    auto *frame=heap_caps_malloc(480*320*2,MALLOC_CAP_SPIRAM);
    lvgl_port_cfg_t cfg=ESP_LVGL_PORT_INIT_CONFIG();
    cfg.task_stack=12288;
    if(!frame||lvgl_port_init(&cfg)!=ESP_OK||!lvgl_port_lock(0)) return nullptr;
    auto *display=lv_display_create(480,320);
    if(display) {
        lv_display_set_color_format(display,LV_COLOR_FORMAT_RGB565);
        lv_display_set_buffers(display,frame,nullptr,480*320*2,LV_DISPLAY_RENDER_MODE_FULL);
        lv_display_set_flush_cb(display,flush);
        if(touch) {
            auto *input=lv_indev_create();
            lv_indev_set_type(input,LV_INDEV_TYPE_POINTER);
            lv_indev_set_read_cb(input,read_touch);
        }
    }
    lvgl_port_unlock();
    start_gps();
    if (xTaskCreate(battery_task,"ads1115",4096,nullptr,2,nullptr)!=pdPASS)
        ESP_LOGE(tag,"Battery sampling unavailable");
    radio_start();
    return display;
}

int hub_board_touch_count(){return fingers;}
int hub_board_take_pinch_steps(){int delta=pinch; pinch=0; return delta;}
esp_err_t hub_board_backlight_set(int percent) {
    for(int i=0;i<4;++i)
        if(!reg(leds,0x18+i,std::clamp(percent,0,100)*255/100)) return ESP_FAIL;
    return ESP_OK;
}
esp_err_t hub_board_sd_mount(hub_board_sd_info_t *info) {
    sdmmc_host_t host=SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot=SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width=1;
    slot.clk=GPIO_NUM_2;
    slot.cmd=GPIO_NUM_3;
    slot.d0=GPIO_NUM_1;
    slot.flags|=SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_vfs_fat_sdmmc_mount_config_t cfg{};
    cfg.max_files=8;
    sdmmc_card_t *card=nullptr;
    auto result=esp_vfs_fat_sdmmc_mount("/sdcard",&host,&slot,&cfg,&card);
    info->mounted=result==ESP_OK;
    return result;
}

bool wio_update(bluepaws::CatStore &store, bluepaws::map::Viewport &view) {
    radio_drain(store);
    static bool centered=false;
    auto sample=bluepaws::testbed::telemetrySample(0);
    if(centered||!sample.has_position) return false;
    view.setCenter({sample.latitude,sample.longitude});
    centered=true;
    return true;
}

const char *wio_status() {
    static char status[48];
    snprintf(status,sizeof(status),"GPS %s | RF %s",
        bluepaws::testbed::telemetrySample(0).has_position?"fix":"waiting",radio_status());
    return status;
}
