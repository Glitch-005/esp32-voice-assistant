// SPDX-License-Identifier: MIT
// Board definition: ESP32-S3 DevKitC-1 N16R8 + INMP441 + MAX98357A.
// Audio capture and playback use separate I2S peripherals.
#pragma once

// I2C bus retained for optional future peripherals.
#define BOARD_I2C_PORT          0
#define BOARD_I2C_SDA           11
#define BOARD_I2C_SCL           10

// INMP441: I2S0 RX, 32-bit stereo slots; connect L/R to GND for left channel.
#define BOARD_MIC_I2S_PORT      I2S_NUM_0
#define BOARD_MIC_BCLK          4
#define BOARD_MIC_WS            5
#define BOARD_MIC_DIN           6

// MAX98357A: I2S1 TX, 16-bit stereo slots; mono is duplicated to L/R.
#define BOARD_SPK_I2S_PORT      I2S_NUM_1
#define BOARD_SPK_BCLK          15
#define BOARD_SPK_WS            16
#define BOARD_SPK_DOUT          17

#define BOARD_I2S_SAMPLE_RATE   16000
#define BOARD_MIC_CHANNELS      1

// DevKitC-1 v1.1 RGB LED. If your board is v1.0, its LED is on GPIO48 instead.
#define BOARD_LED_GPIO          38
#define BOARD_LED_COUNT         1
#define BOARD_LED_COLOR_FORMAT  LED_STRIP_COLOR_COMPONENT_FMT_RGB

// Optional external SD card pins (not required for the voice assistant).
#define BOARD_SD_CLK            40
#define BOARD_SD_CMD            42
#define BOARD_SD_D0             41
