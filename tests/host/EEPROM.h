// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cassert>
#include <cstdint>
#include <cstring>

// Simulate Arduino-Pico's buffered sector and a commit that silently stops
// after eight bytes. Firmware must check what it reads back from storage.
struct TestFlash {
  uint8_t data[4096], cache[4096];
  size_t size;
  bool dirty = false, fail = false;
  TestFlash() { memset(data, 0xff, sizeof(data)); }
  void begin(size_t n) {
    assert(n <= sizeof(data));
    size = n;
    memcpy(cache, data, size);
    dirty = false;
  }
  void write(size_t i, uint8_t b) {
    assert(i < size);
    cache[i] = b;
    dirty = true;
  }
  bool end() {
    if (dirty) memcpy(data, cache, fail ? 8 : size);
    return true;
  }
  template<class T> void get(size_t offset, T &value) {
    assert(offset + sizeof(T) <= size);
    memcpy(&value, cache + offset, sizeof(T));
  }
};
inline TestFlash EEPROM;
