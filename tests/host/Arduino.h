// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <string>

inline uint32_t tick;
inline uint32_t millis() { return tick; }

struct TestSerial {
  std::string input;
  bool overflowed = false;
  bool overflow() {
    bool old = overflowed;
    overflowed = false;
    return old;
  }
  int read() {
    if (input.empty()) return -1;
    int ch = (unsigned char)input.front();
    input.erase(0, 1);
    return ch;
  }
  int available() { return input.size(); }
};
inline TestSerial Serial1;
