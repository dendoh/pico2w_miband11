#pragma once
#include <stdint.h>

// Copy this file to sketch/pico2w_miband11/band11_config.h before editing.
// Enter the six Bluetooth Classic address bytes from left to right.
// For example, AA:BB:CC:DD:EE:FF starts with 0xAA, 0xBB and ends with 0xFF.
static uint8_t band_addr[] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

// Enter the Xiaomi app authentication key as sixteen hexadecimal bytes.
// Leave both arrays zero to provision a band from the ACM1 pair command.
static const uint8_t BAND11_AUTH_KEY[] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};
