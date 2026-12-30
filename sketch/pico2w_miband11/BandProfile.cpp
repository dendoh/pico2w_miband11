// SPDX-License-Identifier: AGPL-3.0-or-later
#include <EEPROM.h>
#include "BandProfile.h"

namespace {
struct Record {
  uint8_t magic[4];
  BandProfile band;
  uint16_t checksum;
};

constexpr uint8_t marker[] = {'M', 'B', '1', '1'};

uint16_t checksum(const BandProfile &band) {
  // Detect torn writes. A partial record must never select a new target.
  const uint8_t *data = reinterpret_cast<const uint8_t *>(&band);
  uint16_t crc = 0xffff;
  for (size_t i = 0; i < sizeof(band); ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (crc & 1 ? 0xa001 : 0);
  }
  return crc;
}

bool writeRecord(const Record &record) {
  // The emulated EEPROM erases a whole sector on commit. Preserve its tail.
  EEPROM.begin(4096);
  for (size_t i = 0; i < sizeof(record); ++i)
    EEPROM.write(i, reinterpret_cast<const uint8_t *>(&record)[i]);
  if (!EEPROM.end()) return false;
  EEPROM.begin(sizeof(record));
  Record check;
  EEPROM.get(0, check);
  EEPROM.end();
  return !memcmp(&record, &check, sizeof(record));
}
}

bool loadProfile(BandProfile &profile) {
  EEPROM.begin(sizeof(Record));
  Record record;
  EEPROM.get(0, record);
  EEPROM.end();
  if (memcmp(record.magic, marker, sizeof(marker)) || !record.band.valid() ||
      record.checksum != checksum(record.band)) return false;
  profile = record.band;
  return true;
}

bool storeProfile(const BandProfile &profile) {
  if (!profile.valid()) return false;
  Record record = {};
  memcpy(record.magic, marker, sizeof(marker));
  record.band = profile;
  record.checksum = checksum(profile);
  return writeRecord(record);
}

bool eraseProfile() {
  Record blank;
  memset(&blank, 0xff, sizeof(blank));
  return writeRecord(blank);
}
