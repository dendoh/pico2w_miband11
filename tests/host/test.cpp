// SPDX-License-Identifier: AGPL-3.0-or-later
#include <cassert>
#include <cstdio>
#include "EEPROM.h"
#include "UartInbox.h"
#include "BandProfile.h"

Console console;
void Console::debug(const char*, ...) {}
void Console::print(const char*, ...) {}
void Console::error(const char*, ...) {}

static void profiles() {
  BandProfile a{}, b{}, check{};
  assert(!loadProfile(b));
  assert(!a.valid() && !storeProfile(a));
  for (const char *s : {"aA:BB:Cc:dd:EE:ff", "aaBBccDdEEFF", "AA-bb-cc-DD-ee-ff"}) {
    assert(BandProfile::parse(s, a.addr, 6));
    assert(a.addr[0] == 0xaa && a.addr[5] == 0xff);
  }
  for (const char *s : {"AA:BB:CC:DD:EE", "xx", "aa:bB-cC:DD:EE:ff", "aaaaaabbbbcx", "AA BB CC DD EE FF"})
    assert(!BandProfile::parse(s, b.addr, 6));
  assert(!BandProfile::parse("abcd", b.key, 16));
  assert(BandProfile::parse("00000000000000000000000000000000", a.key, 16) && !a.valid());
  assert(BandProfile::parse("00112233445566778899aabbccddeeff", a.key, 16));
  assert(a.valid() && a.key[15] == 255);
  EEPROM.data[4095] = 0x37;
  assert(storeProfile(a) && loadProfile(b) && a == b && EEPROM.data[4095] == 0x37);
  ++b.addr[0];
  ++b.key[1];
  EEPROM.fail = true;
  assert(!storeProfile(b) && !loadProfile(check));
  EEPROM.fail = false;
  assert(storeProfile(b) && loadProfile(check) && check == b);
  EEPROM.data[13] ^= 0x80;
  assert(!loadProfile(check));
  assert(eraseProfile() && !loadProfile(check) && EEPROM.data[4095] == 0x37);
  puts("PASS profile format, flash readback, failed writes, CRC fallback and erase");
}

static void messages() {
  UartInbox q;
  auto send = [&](const std::string &s) {
    q.enqueue((const uint8_t*)s.data(), s.size(), true);
  };
  for (auto s : {"", "\xff", "\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe4\xbd"}) send(s);
  send(std::string(2049, 'x'));
  assert(q.size() == 0);

  Serial1.input = "\xe4\xbd";
  q.poll();
  tick = 499;
  q.poll();
  assert(q.partial() && !q.size());
  Serial1.input = "\xa0好";
  q.poll();
  tick += 499;
  q.poll();
  assert(!q.size());
  ++tick;
  q.poll();
  assert(q.size() == 1 && q.front().length == 6 && !q.front().usb && !memcmp(q.front().text, "你好", 6));

  const auto text = std::string(178, 'x') + "中🙂";
  send(text);
  assert(q.size() == 3);
  q.pop();
  assert(q.front().length == 178 && q.front().usb);
  q.pop();
  assert(q.front().length == 7 && !memcmp(q.front().text, "中🙂", 7));
  q.pop();
  send(std::string(180, 'x') + "\xe4");
  assert(q.size() == 0);
  send(std::string(2048, 'x'));
  assert(q.size() == 12);
  for (int i = 0; i < 3; ++i) send("abc");
  send(text);  // Two chunks cannot fit in the one remaining slot.
  assert(q.size() == 15);
  send("abc");
  send("x");
  assert(q.size() == 16);
  while (q.size()) q.pop();
  Serial1.input = "first\r\nsecond\n";
  q.poll();
  assert(q.size() == 2 && !q.partial());
  puts("PASS UTF-8, UART framing, 500 ms idle, chunking, FIFO wrap and atomic rejection");
}

int main() {
  profiles();
  messages();
}
