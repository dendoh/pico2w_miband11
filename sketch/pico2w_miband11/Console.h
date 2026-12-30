// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <Arduino.h>

enum class Prompt { Command, Text, Address, Key, ReuseKey, Level, Replies, Restore, Clear };
enum class LogLevel { Off, Error, Info, Trace };
enum class RxMode { Off, Summary, Hex };

class Console {
public:
  void begin();
  void poll();
  void menu();
  void print(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
  void debug(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
  void trace(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
  void error(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
  void event(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
  void received(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
  void packet(const uint8_t *data, size_t length);
  void replyText(const uint8_t *data, size_t length);
  void ask(Prompt next) { prompt = next; }
  bool setLevel(const char *value);
  bool setRx(const char *value);
  const char *levelName() const;
  const char *rxName() const;
  unsigned long dropped() const;
  static constexpr size_t maxText = 2048;

private:
  Prompt prompt = Prompt::Command;
  LogLevel level = LogLevel::Info;
  RxMode rx = RxMode::Summary;
  char line[maxText + 8] = {};
  size_t used = 0;
  bool overflow = false, afterCR = false;
  bool secret() const { return prompt == Prompt::Key || prompt == Prompt::ReuseKey; }
  void resetLine();
  void redraw();
  void input(uint8_t byte);
  void report(LogLevel severity, bool interactive, const char *fmt, va_list args);
};

extern Console console;

// Run synchronously in loop() under the same Bluetooth lock as service_band().
void commandLine(Prompt prompt, char *line);
void cancelCommand();
