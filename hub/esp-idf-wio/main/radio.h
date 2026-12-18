#pragma once
#include "bluepaws/cat_store.h"
void radio_start();
void radio_drain(bluepaws::CatStore &store);
const char *radio_status();
