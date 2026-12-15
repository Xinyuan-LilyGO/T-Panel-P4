#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <esp_err.h>
#include <lvgl_page_manager.h>
#include "ui/assets/fonts/app_fonts.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef FACTORY_UI_STORAGE_ROOT
#define FACTORY_UI_STORAGE_ROOT "/sdcard"
#endif

/* Background gradient and shared colors (RGB888). */
#define BG_COLOR_TOP 0x0181F1
#define BG_COLOR_MID 0x01A6AB
#define BG_COLOR_BOTTOM 0x000E18
#define BG_COLOR_WHITE 0xFFFFFF
#define BG_COLOR_RED 0xFF0004
#define TEXT_COLOR 0xF5F5F5
#define TEXT_COLOR_SEC 0xBDBDBD

/* Shared buttons, panels and list overlays. */
#define BG_COLOR_BUTTON 0x18182A
#define BG_COLOR_BUTTON_PRESSED 0x4CC9F0
#define TEXT_COLOR_BUTTON 0xEAF7FF
#define BG_COLOR_CARD 0x036B9A
#define BG_COLOR_CARD_GRADIENT 0x01404C
#define BG_COLOR_DARK_TEAL 0x063C4B
#define BG_COLOR_MINT 0xD9F6F0
#define UI_COLOR_INK 0x014854
#define UI_COLOR_NAVY 0x011724

/* HOME */
#define BG_COLOR_HOME_SURFACE 0xD9D9D9
#define BG_COLOR_CHARGING 0x50E890
#define UI_COLOR_WIFI_CONNECTED 0x50D890
#define UI_COLOR_BLE_ENABLED 0x10A8FF

/* Settings */
#define BG_COLOR_SETTINGS_ACTIVE 0x4C6EDB
#define BG_COLOR_CONNECT_PRESSED 0xD5F5F4
#define TEXT_COLOR_SUCCESS 0x7EDBA5
#define TEXT_COLOR_ERROR 0xE235AC

/* BLE radar */
#define UI_COLOR_RADAR_GRID 0xA6D8DB
#define UI_COLOR_RADAR_SIGNAL 0x91FFE0
#define TEXT_COLOR_RADAR_WARNING 0xFFEBC0
#define BG_COLOR_RADAR_EMPTY 0x035F68
#define BG_COLOR_RADAR_MARKER 0x075D64

/* File browser */
#define BG_COLOR_FOLDER 0x036B9A
#define BG_COLOR_FOLDER_PRESSED 0x0181B3
#define BG_COLOR_FILE 0x063C4B

/* Calculator, camera, LoRa and weather */
#define TEXT_COLOR_CALC_EQUAL 0x001724
#define BG_COLOR_CALC_EQUAL_PRESSED 0xCFE9EE
#define UI_COLOR_CAMERA_CONTROL 0x9ED4DF
#define TEXT_COLOR_LORA 0x06263A
#define UI_COLOR_WEATHER_SUN 0xFFF2A6
#define UI_COLOR_WEATHER_RAIN 0x9DE7FF

esp_err_t factory_ui_start(void);

#ifdef __cplusplus
}
#endif
