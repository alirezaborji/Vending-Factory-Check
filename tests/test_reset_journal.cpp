#include "reset_journal.h"
#include <cassert>
#include <iostream>

using namespace ResetJournal;
struct MemoryStorage : Storage {
  Snapshot slots[2]{};
  bool present[2]{};
  bool failBeforeWrite = false;
  bool tearWrite = false;
  bool failReadback = false;
  bool exists(unsigned i) override { return present[i]; }
  bool read(unsigned i, Snapshot &out) override {
    if (!present[i] || failReadback) return false;
    out = slots[i]; return true;
  }
  bool write(unsigned i, const Snapshot &in) override {
    if (failBeforeWrite) return false;
    slots[i] = in; present[i] = true;
    if (tearWrite) { slots[i].crc ^= 1; return false; }
    return true;
  }
};

void rolloverAndPowerLoss() {
  MemoryStorage storage;
  for (unsigned boot = 1; boot <= 25; ++boot) {
    Journal journal;
    assert(journal.load(storage) != Load::Corrupt);
    journal.start(boot == 1 ? 1 : 9, "factory-a");
    assert(journal.current().boot == boot);
    journal.current().uptimeMs = uint64_t(boot) * 3600000;
    journal.current().passed = 8; journal.current().failed = 1; journal.current().skipped = 3;
    journal.current().failedTests = 1u << 5;
    assert(journal.save(storage));
  }
  Journal after;
  assert(after.load(storage) == Load::Ready);
  const auto &s = after.snapshot();
  assert(s.count == 10 && s.records[0].boot == 16 && s.records[9].boot == 25);
  assert(s.records[8].ended && s.records[8].endedBy == 9);
  assert(s.records[8].uptimeMs == 24ULL * 3600000);
  assert(s.records[8].passed == 8 && s.records[8].failed == 1);
  assert(s.records[8].failedTests == (1u << 5));
}
void interruptedWrite() {
  MemoryStorage storage;
  Journal a; assert(a.load(storage) == Load::Empty);
  a.start(1, "factory-a"); a.current().uptimeMs = 60000;
  assert(a.save(storage));
  storage.tearWrite = true;
  a.current().uptimeMs = 120000;
  assert(!a.save(storage));
  storage.tearWrite = false;
  Journal b; assert(b.load(storage) == Load::Recovered);
  assert(b.current().uptimeMs == 60000);
  b.start(9, "factory-a"); assert(b.save(storage));
  assert(b.snapshot().records[0].endedBy == 9);
  storage.failBeforeWrite = true;
  b.current().uptimeMs = 180000;
  assert(!b.save(storage));
  storage.failBeforeWrite = false;
  Journal c; assert(c.load(storage) == Load::Ready);
  assert(c.current().uptimeMs == 0);
}
void corruptCopiesAndReadback() {
  MemoryStorage storage;
  Journal a; a.start(1, "factory-a"); assert(a.save(storage));
  storage.failReadback = true;
  a.current().uptimeMs = 60000;
  assert(!a.save(storage));
  storage.failReadback = false;
  // The write may have completed even if readback was unavailable. Recovery
  // accepts the newest *validated* snapshot on the next boot.
  Journal b; assert(b.load(storage) == Load::Ready);
  assert(b.current().uptimeMs == 60000);
  for (auto &slot : storage.slots) slot.version = 999;
  Journal c; assert(c.load(storage) == Load::Corrupt);
}
void retainedWarmCheckpoint() {
  MemoryStorage storage;
  Journal a; a.start(1, "factory-a"); a.current().uptimeMs = 60000;
  assert(a.save(storage));
  Record alive = a.current(); alive.uptimeMs = 119000; alive.failed = 1;
  auto rtc = warm(alive);
  Journal warmBoot; warmBoot.load(storage); warmBoot.start(4, "factory-a", &rtc);
  assert(warmBoot.snapshot().records[0].uptimeMs == 119000);
  assert(warmBoot.snapshot().records[0].failed == 1);
  for (uint32_t coldReason : {0u, 1u, 9u, 14u}) {
    Journal cold; cold.load(storage); cold.start(coldReason, "factory-a", &rtc);
    assert(cold.snapshot().records[0].uptimeMs == 60000);
  }
  rtc.record.boot++; rtc.crc = checksum(&rtc, offsetof(WarmCheckpoint, crc));
  Journal wrongBoot; wrongBoot.load(storage); wrongBoot.start(3, "factory-a", &rtc);
  assert(wrongBoot.snapshot().records[0].uptimeMs == 60000);
  rtc = warm(alive); rtc.crc ^= 1;
  Journal corrupt; corrupt.load(storage); corrupt.start(3, "factory-a", &rtc);
  assert(corrupt.snapshot().records[0].uptimeMs == 60000);
  rtc = warm(alive);
  Journal otherImage; otherImage.load(storage); otherImage.start(3, "factory-b", &rtc);
  assert(otherImage.snapshot().records[0].uptimeMs == 60000);
}
void intentionalResetsAndLongUptime() {
  MemoryStorage storage;
  Journal a; a.start(1, "factory-a");
  a.current().intent = Intent::NvsCheck;
  a.current().uptimeMs = 100ULL * 86400000; // Beyond millis()' 32-bit rollover.
  assert(a.save(storage));
  Journal b; b.load(storage); b.start(3, "factory-a");
  assert(std::strcmp(ending(b.snapshot().records[0]), "NVS SELF-TEST") == 0);
  assert(b.snapshot().records[0].uptimeMs == 100ULL * 86400000);
  Journal brownout; brownout.load(storage); brownout.start(9, "factory-a");
  assert(std::strcmp(ending(brownout.snapshot().records[0]), "BROWNOUT") == 0);
  assert(std::strcmp(reasonName(123456), "UNKNOWN") == 0);
  assert(std::strcmp(ending(b.current()), "RUNNING") == 0);
}
int main() {
  rolloverAndPowerLoss(); interruptedWrite(); corruptCopiesAndReadback();
  retainedWarmCheckpoint(); intentionalResetsAndLongUptime();
  std::cout << "PASS: 10-boot retention, cold/warm resets, torn writes, corrupt copies, readback failures, planned resets and 64-bit uptime\n";
}
