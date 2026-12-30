// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Console.h"
#ifndef USE_TINYUSB
#error "Select USB Stack > Adafruit TinyUSB (usbstack=tinyusb)"
#endif
#include <Adafruit_TinyUSB.h>
#include <BluetoothLock.h>

static_assert(CFG_TUD_CDC >= 2, "Two USB CDC interfaces are required");

Console console;
namespace {
Adafruit_USBD_CDC commandPort;
const char *const levels[] = {"off", "error", "info", "trace"};
const char *const modes[] = {"off", "summary", "hex"};

// BTstack may call the event methods in a background IRQ. Only enqueue there.
// The foreground holds BluetoothLock when modifying these queues and limits
// USB writes to space already available, even if the host stops reading.
struct Output {
  uint8_t data[8192];
  size_t head = 0, count = 0;
  unsigned long dropped = 0;
  bool open = false;

  void put(const char *s, size_t n) {
    if (!open) return;
    if (n > sizeof(data) - count) { ++dropped; return; }
    size_t tail = (head + count) % sizeof(data);
    size_t first = min(n, sizeof(data) - tail);
    memcpy(data + tail, s, first);
    memcpy(data, s + first, n - first);
    count += n;
  }
  void put(const char *s) { put(s, strlen(s)); }
  bool update(Adafruit_USBD_CDC &port) {
    bool active = port.dtr();
    if (active == open) return false;
    open = active;
    head = count = 0;
    return true;
  }
  void flushTo(Adafruit_USBD_CDC &port) {
    if (!open || !count) return;
    int room = port.availableForWrite();
    if (room <= 0) return;
    size_t n = min((size_t)room, min(count, sizeof(data) - head));
    size_t sent = port.write(data + head, n);
    head = (head + sent) % sizeof(data);
    count -= sent;
  }
} logs, cli;
}

void Console::begin() {
  Serial.begin(115200);
  commandPort.begin(115200);
  if (TinyUSBDevice.mounted()) {
    TinyUSBDevice.detach();
    delay(10);
    TinyUSBDevice.attach();
  }
}

void Console::poll() {
  // Keep all USB input reads outside the Bluetooth critical section.
  uint8_t bytes[128];
  size_t n = commandPort.read(bytes, sizeof(bytes));
  BluetoothLock lock;
  if (logs.update(Serial) && logs.open) debug("Pico 2 W debug, level %s", levelName());
  if (cli.update(commandPort)) {
    resetLine();
    cancelCommand();
    prompt = Prompt::Command;
    afterCR = false;
    if (cli.open) { menu(); redraw(); }
  }
  if (cli.open) for (size_t i = 0; i < n; ++i) input(bytes[i]);
  logs.flushTo(Serial);
  cli.flushTo(commandPort);
}

void Console::menu() {
  cli.put("\r\nPico 2 W / Mi Band 11  |  UTF-8  |  Ctrl-C cancels\r\n"
          " 1  send [text]       Send a notification\r\n"
          " 2  pair [MAC]        Select a band and enter its app key\r\n"
          " 3  status            Link, queue and counters\r\n"
          " 4  log [level]       ACM0 off/error/info/trace\r\n"
          " 5  gpio [0-29]       Read pin status (default all)\r\n"
          " 6  reconnect         Retry the current target\r\n"
          " 7  wake              Query the screen wake setting\r\n"
          " 8  rx [mode]         ACM1 off/summary/hex\r\n"
          " 9  restore           Restore the original band\r\n"
          "    clear             Discard unsent notifications\r\n"
          "    help              Show this menu\r\n");
}

void Console::redraw() {
  switch (prompt) {
    case Prompt::Command:  cli.put("band> "); break;
    case Prompt::Text:     cli.put("UTF-8 text> "); break;
    case Prompt::Address:  cli.put("Band MAC (AA:BB:CC:DD:EE:FF)> "); break;
    case Prompt::Key:      cli.put("Xiaomi app key (32 hex, hidden)> "); break;
    case Prompt::ReuseKey: cli.put("Xiaomi app key (hidden, Enter to reuse)> "); break;
    case Prompt::Level:    cli.put("Log level (off/error/info/trace)> "); break;
    case Prompt::Replies:  cli.put("Reply mode (off/summary/hex)> "); break;
    case Prompt::Restore:  cli.put("Erase saved target and restore original? Type yes> "); break;
    case Prompt::Clear:    cli.put("Discard all unsent notifications? Type yes> "); break;
  }
  if (!secret()) cli.put(line, used);
}

void Console::resetLine() {
  // Also clear any bytes removed with Backspace, including hidden input.
  volatile char *p = line;
  for (size_t i = 0; i < sizeof(line); ++i) p[i] = 0;
  used = 0;
  overflow = false;
}

void Console::input(uint8_t byte) {
  if (byte == '\n' && afterCR) { afterCR = false; return; }
  afterCR = byte == '\r';
  if (byte == 3 || byte == 21) {
    resetLine();
    if (byte == 3) { cancelCommand(); prompt = Prompt::Command; }
    cli.put("\r\n");
    redraw();
  } else if (byte == '\r' || byte == '\n') {
    cli.put("\r\n");
    Prompt previous = prompt;
    line[used] = 0;
    used = 0;  // A synchronous event during dispatch must never echo the key.
    prompt = Prompt::Command;
    if (overflow) {
      cli.put("Invalid control byte or line too long. Input discarded.\r\n");
      cancelCommand();
    } else {
      commandLine(previous, line);
    }
    resetLine();
    redraw();
  } else if (!overflow && (byte == 8 || byte == 127)) {
    if (!used) return;
    do { --used; } while (used && ((uint8_t)line[used] & 0xc0) == 0x80);
    if (!secret()) { cli.put("\r\x1b[2K"); redraw(); }
  } else if (!overflow) {
    if (used == sizeof(line)-1 || (byte < 32 && byte != '\t')) { overflow = true; return; }
    line[used++] = (char)byte;
    if (!secret()) cli.put(line + used - 1, 1);
  }
}

const char *Console::levelName() const { return levels[(unsigned)level]; }
const char *Console::rxName() const { return modes[(unsigned)rx]; }
unsigned long Console::dropped() const { return logs.dropped + cli.dropped; }

bool Console::setLevel(const char *value) {
  for (unsigned i = 0; i < 4; ++i) {
    if (strcasecmp(value, levels[i])) continue;
    level = (LogLevel)i;
    return true;
  }
  return false;
}

bool Console::setRx(const char *value) {
  for (unsigned i = 0; i < 3; ++i) {
    if (strcasecmp(value, modes[i])) continue;
    rx = (RxMode)i;
    return true;
  }
  return false;
}

void Console::print(const char *fmt, ...) {
  char buf[224];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  cli.put(buf);
  cli.put("\r\n");
}

void Console::report(LogLevel severity, bool interactive, const char *fmt, va_list args) {
  const bool log = logs.open && severity <= level;
  if (!log && !(interactive && cli.open)) return;
  char buf[192];
  vsnprintf(buf, sizeof(buf), fmt, args);
  if (log) {
    char prefix[40];
    snprintf(prefix, sizeof(prefix), "[%lu %s] ", (unsigned long)millis(), levels[(unsigned)severity]);
    logs.put(prefix);
    logs.put(buf);
    logs.put("\r\n");
  }
  if (interactive && cli.open) {
    cli.put("\r\n");
    cli.put(buf);
    cli.put("\r\n");
    redraw();
  }
}

void Console::debug(const char *fmt, ...) {
  va_list args; va_start(args, fmt); report(LogLevel::Info, false, fmt, args); va_end(args);
}
void Console::trace(const char *fmt, ...) {
  va_list args; va_start(args, fmt); report(LogLevel::Trace, false, fmt, args); va_end(args);
}
void Console::error(const char *fmt, ...) {
  va_list args; va_start(args, fmt); report(LogLevel::Error, true, fmt, args); va_end(args);
}
void Console::event(const char *fmt, ...) {
  va_list args; va_start(args, fmt); report(LogLevel::Info, true, fmt, args); va_end(args);
}
void Console::received(const char *fmt, ...) {
  va_list args; va_start(args, fmt); report(LogLevel::Info, rx != RxMode::Off, fmt, args); va_end(args);
}

void Console::packet(const uint8_t *data, size_t length) {
  if (rx != RxMode::Hex || !cli.open) return;
  static const char digits[] = "0123456789ABCDEF";
  cli.put("\r\nRX protobuf ");
  for (size_t i = 0; i < length; ++i) {
    const char pair[] = {digits[data[i] >> 4], digits[data[i] & 15]};
    cli.put(pair, 2);
  }
  cli.put("\r\n");
  redraw();
}

void Console::replyText(const uint8_t *data, size_t length) {
  if (rx == RxMode::Off || !cli.open) return;
  cli.put("\r\nBand reply: ");
  for (size_t i = 0; i < length; ++i) {
    char ch = data[i] < 32 || data[i] == 127 ? ' ' : (char)data[i];
    cli.put(&ch, 1);
  }
  cli.put("\r\n");
  redraw();
}
