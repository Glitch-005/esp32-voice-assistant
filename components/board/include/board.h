// SPDX-License-Identifier: MIT
// Board definition: ESP32-S3 DevKitC-1 N16R8 with INMP441 + MAX98357A.
// Microphone and speaker use separate I2S peripherals and independent clocks.
#pragma once

// I2C remains available for optional peripherals used elsewhere in the project.
#define BOARD_I2C_PORT          0
#define BOARD_I2C_SDA           11
#define BOARD_I2C_SCL           10

// INMP441 microphone: I2S0 RX, 16 kHz audio in 32-bit stereo slots.
#define BOARD_MIC_I2S_PORT      I2S_NUM_0
#define BOARD_MIC_BCLK          4
#define BOARD_MIC_WS            5
#define BOARD_MIC_DIN           6

// MAX98357A amplifier: I2S1 TX, 16 kHz, 16-bit stereo output.
#define BOARD_SPK_I2S_PORT      I2S_NUM_1
#define BOARD_SPK_BCLK          15
#define BOARD_SPK_WS            16
#define BOARD_SPK_DOUT          17

#define BOARD_I2S_SAMPLE_RATE   16000
#define BOARD_MIC_CHANNELS      1
