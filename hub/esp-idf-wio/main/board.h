#pragma once
#include "bluepaws/cat_store.h"
#include "bluepaws/map_engine.h"
#include "esp_err.h"
#include "lvgl.h"

struct hub_board_sd_info_t { bool mounted; };
lv_display_t *hub_board_display_start();
esp_err_t hub_board_backlight_set(int percent);
esp_err_t hub_board_sd_mount(hub_board_sd_info_t *);
int hub_board_touch_count();
int hub_board_take_pinch_steps();
bool wio_update(bluepaws::CatStore &, bluepaws::map::Viewport &);
const char *wio_status();
