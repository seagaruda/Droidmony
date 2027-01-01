// Wi-Fi: what HarmonyOS' Wi-Fi HAL and wpa shim (drivers/wifi) and Android (native/screen.cc -> Main.java -> Net.java) exchange over MSHDISP after a D_WIFI header.
#pragma once
#include "disp.h"
enum { WIFI_MAX_APS=64 };
enum { WIFI_OP_SCAN=1, WIFI_OP_CONNECT=2, WIFI_OP_AP_ON=3, WIFI_OP_AP_OFF=4 };
enum { WIFI_RES_OK=0, WIFI_RES_FAIL=-1, WIFI_RES_UNSUPPORTED=-2 };
struct WifiCmd { u32 id,op; int sec; char ssid[33]; char bssid[18]; char psk[65]; char pad[4]; };
static_assert(sizeof(WifiCmd)==132);
