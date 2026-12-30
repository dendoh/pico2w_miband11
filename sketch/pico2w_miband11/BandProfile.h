// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <stdint.h>
#include <string.h>

struct BandProfile {
  uint8_t addr[6];
  uint8_t key[16];

  static bool validAddress(const uint8_t *address) {
    const uint8_t zero[6] = {}, broadcast[6] = {255,255,255,255,255,255};
    return memcmp(address, zero, 6) && memcmp(address, broadcast, 6);
  }
  bool valid() const {
    const uint8_t zero[16] = {};
    return validAddress(addr) && memcmp(key, zero, 16);
  }
  bool operator==(const BandProfile &other) const {
    return !memcmp(addr, other.addr, sizeof(addr)) && !memcmp(key, other.key, sizeof(key));
  }

  // Accept AA:BB:CC:DD:EE:FF, AA-BB-CC-DD-EE-FF or 12 hex digits.
  // Keys are exactly 32 hex digits, with no separators.
  static bool parse(const char *s, uint8_t *dst, size_t bytes) {
    size_t n = strlen(s);
    bool separated = bytes == 6 && n == 17 && (s[2] == ':' || s[2] == '-');
    if (!separated && n != 2 * bytes) return false;
    const char *p = s;
    for (size_t i = 0; i < bytes; ++i) {
      if (i && separated && *p++ != s[2]) return false;
      int hi = digit(*p++), lo = digit(*p++);
      if (hi < 0 || lo < 0) return false;
      dst[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
  }

private:
  static int digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }
};

// The app key is stored locally in plaintext, like the compiled-in default.
bool loadProfile(BandProfile &profile);
bool storeProfile(const BandProfile &profile);
bool eraseProfile();
