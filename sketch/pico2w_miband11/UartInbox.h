// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <Arduino.h>

// Owned by loop(). BTstack callbacks only report the state of the head frame.
class UartInbox {
public:
  static constexpr size_t bodyBytes = 180;
  static constexpr size_t queueDepth = 16;
  static constexpr size_t lineBytes = 2048;
  static constexpr uint32_t silenceMs = 500;

  struct Message {
    uint8_t text[bodyBytes];
    size_t length;
  };

  size_t size() const { return count; }
  const Message &front() const { return messages[head]; }
  void pop() {
    if (!count) return;
    head = (head + 1) % queueDepth;
    --count;
  }

  void poll() {
    if (Serial1.overflow()) {
      // The missing byte could have been a delimiter. Discard buffered data
      // and wait for a fresh boundary before accepting another message.
      int buffered = Serial1.available();
      while (buffered-- > 0) Serial1.read();
      discard("UART RX overflow");
      lastByte = millis();
    }
    // Bound each pass so a continuous sender cannot starve Bluetooth.
    for (size_t i = 0; i < 128; ++i) {
      int ch = Serial1.read();
      if (ch < 0) break;
      lastByte = millis();
      if (ch == '\r' || ch == '\n') {
        finish();
      } else if (!discarding) {
        if (used == lineBytes) discard("UART message exceeds 2048 bytes");
        else line[used++] = static_cast<uint8_t>(ch);
      }
    }
    if ((used || discarding) && !Serial1.available() && millis() - lastByte >= silenceMs) {
      finish();
    }
  }

private:
  Message messages[queueDepth] = {};
  size_t head = 0, count = 0;
  uint8_t line[lineBytes];
  size_t used = 0;
  uint32_t lastByte = 0;
  bool discarding = false;

  void discard(const char *reason) {
    Serial.println(reason);
    used = 0;
    discarding = true;
  }

  // Return one complete UTF-8 scalar's byte length. Reject truncated input,
  // overlong encodings, surrogates, values above U+10FFFF and ASCII controls
  // other than TAB. A character may span any number of poll() calls.
  static size_t scalarBytes(const uint8_t *p, size_t left) {
    uint8_t b = p[0];
    if (b < 0x80) return (b == '\t' || (b >= 0x20 && b != 0x7f)) ? 1 : 0;
    if (b < 0xc2 || b > 0xf4) return 0;
    size_t width = b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4;
    if (left < width) return 0;
    for (size_t i = 1; i < width; ++i) {
      if ((p[i] & 0xc0) != 0x80) return 0;
    }
    if ((b == 0xe0 && p[1] < 0xa0) || (b == 0xed && p[1] >= 0xa0) ||
        (b == 0xf0 && p[1] < 0x90) || (b == 0xf4 && p[1] >= 0x90)) return 0;
    return width;
  }

  void finish() {
    discarding = false;
    if (!used) return;  // Empty lines and the LF after CR are harmless.
    const size_t length = used;
    used = 0;

    // Prepare chunks in unused slots. Publish the entire line atomically
    // only after every character has passed validation and fit in the FIFO.
    size_t chunks = 0;
    Message *slot = nullptr;
    for (size_t offset = 0; offset < length;) {
      const size_t width = scalarBytes(line + offset, length - offset);
      if (!width) {
        Serial.println("UART message dropped: invalid UTF-8 or control byte");
        return;
      }
      if (!slot || slot->length + width > bodyBytes) {
        if (count + chunks == queueDepth) {
          Serial.println("UART message dropped: queue full");
          return;
        }
        slot = &messages[(head + count + chunks) % queueDepth];
        slot->length = 0;
        ++chunks;
      }
      memcpy(slot->text + slot->length, line + offset, width);
      slot->length += width;
      offset += width;
    }
    count += chunks;
    Serial.printf("UART queued %u bytes in %u notification(s)\n",
                  (unsigned)length, (unsigned)chunks);
  }
};
