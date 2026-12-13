// Copyright 2020 Espressif Systems (Shanghai) Co. Ltd.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#ifndef __BOARD_ESP32C3_DEVKITC_H__
#define __BOARD_ESP32C3_DEVKITC_H__

/* Wukong Smart Night Light (ESP32-C3) Hardware Pinout */
#define WS2812_LED_GPIO             10
#define WS2812_LED_COUNT            60
#define LED_PIN                     WS2812_LED_GPIO
#define MAX_LED                     WS2812_LED_COUNT

#define CTRL_BTN_GPIO               1   /* Physical Control button R13-507 (Active LOW, internal pull-up) */
#define CTRL_BTN_ACTIVE_LEVEL       0

#define RESET_BTN_GPIO              3   /* Physical Reset button (Active LOW, internal pull-up) */
#define RESET_BTN_ACTIVE_LEVEL      0

#endif /**< __BOARD_ESP32C3_DEVKITC_H__ */
