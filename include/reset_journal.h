#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Device-independent journal format and recovery policy. No Arduino or NVS dependency.
namespace ResetJournal {
constexpr size_t Capacity = 10;
constexpr uint32_t Magic = 0x46435248; // FCRH
constexpr uint32_t Version = 1;
enum class Intent : uint32_t { None, NvsCheck, OtaHandoff };

#pragma pack(push, 1)
struct Record {
  uint64_t boot;
  uint64_t uptimeMs; // Last confirmed alive time, never an inferred reset timestamp.
  uint32_t startedBy;
  uint32_t endedBy;
  uint32_t ended;
  uint32_t passed;
  uint32_t failed;
  uint32_t skipped;
  uint32_t failedTests;
  Intent intent;
  char image[24];
  char phase[32];
};
struct Snapshot {
  uint32_t magic;
  uint32_t version;
  uint64_t generation;
  uint32_t count;
  Record records[Capacity]; // Oldest -> newest.
  uint32_t crc;
};
struct WarmCheckpoint {
  uint32_t magic;
  uint32_t version;
  Record record;
  uint32_t crc;
};
#pragma pack(pop)

inline uint32_t checksum(const void *data, size_t size) {
  auto *bytes = static_cast<const uint8_t *>(data);
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; ++i) {
    crc ^= bytes[i];
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
inline void seal(Snapshot &s) { s.crc = checksum(&s, offsetof(Snapshot, crc)); }
inline bool valid(const Snapshot &s) {
  if (s.magic != Magic || s.version != Version || !s.count || s.count > Capacity ||
      s.crc != checksum(&s, offsetof(Snapshot, crc))) return false;
  for (size_t i = 0; i < s.count; ++i) {
    const auto &r = s.records[i];
    if (!r.boot || (i && r.boot != s.records[i - 1].boot + 1) ||
        r.image[sizeof(r.image) - 1] || r.phase[sizeof(r.phase) - 1] ||
        r.ended > 1 || r.passed + uint64_t(r.failed) + r.skipped > 64 ||
        uint32_t(r.intent) > uint32_t(Intent::OtaHandoff)) return false;
  }
  return true;
}
inline WarmCheckpoint warm(const Record &record) {
  WarmCheckpoint w{};
  w.magic = Magic;
  w.version = Version;
  w.record = record;
  w.crc = checksum(&w, offsetof(WarmCheckpoint, crc));
  return w;
}
inline bool valid(const WarmCheckpoint &w) {
  return w.magic == Magic && w.version == Version &&
         w.crc == checksum(&w, offsetof(WarmCheckpoint, crc));
}
// esp_reset_reason_t values. Deliberately do not trust retained RAM after
// power-on, brownout, power glitch, unknown reset, or a firmware image change.
inline bool canUseWarm(uint32_t reason) {
  return reason >= 2 && reason <= 8;
}
inline const char *reasonName(uint32_t reason) {
  switch (reason) {
    case 1: return "POWER ON";
    case 2: return "EXTERNAL";
    case 3: return "SOFTWARE";
    case 4: return "PANIC";
    case 5: return "IRQ WATCHDOG";
    case 6: return "TASK WATCHDOG";
    case 7: return "WATCHDOG";
    case 8: return "DEEP SLEEP";
    case 9: return "BROWNOUT";
    case 10: return "SDIO";
    case 11: return "USB";
    case 12: return "JTAG";
    case 13: return "EFUSE";
    case 14: return "POWER GLITCH";
    case 15: return "CPU LOCKUP";
    default: return "UNKNOWN";
  }
}
inline const char *ending(const Record &r) {
  if (!r.ended) return "RUNNING";
  if (r.endedBy == 3 && r.intent == Intent::NvsCheck) return "NVS SELF-TEST";
  if (r.endedBy == 3 && r.intent == Intent::OtaHandoff) return "OTA HANDOFF";
  return reasonName(r.endedBy);
}

struct Storage {
  virtual ~Storage() = default;
  virtual bool exists(unsigned slot) = 0;
  virtual bool read(unsigned slot, Snapshot &out) = 0;
  virtual bool write(unsigned slot, const Snapshot &value) = 0;
};
enum class Load { Empty, Ready, Recovered, Corrupt };

class Journal {
 public:
  Load load(Storage &storage) {
    Snapshot a{}, b{};
    bool presentA = storage.exists(0), presentB = storage.exists(1);
    bool goodA = storage.read(0, a) && valid(a);
    bool goodB = storage.read(1, b) && valid(b);
    if (!goodA && !goodB) {
      state_ = {}; active_ = -1;
      return presentA || presentB ? Load::Corrupt : Load::Empty;
    }
    active_ = goodB && (!goodA || b.generation > a.generation) ? 1 : 0;
    state_ = active_ == 0 ? a : b;
    return (presentA && !goodA) || (presentB && !goodB) ? Load::Recovered : Load::Ready;
  }
  void start(uint32_t reason, const char *image, const WarmCheckpoint *retained = nullptr) {
    if (state_.count) {
      auto &previous = state_.records[state_.count - 1];
      if (retained && canUseWarm(reason) && valid(*retained) &&
          retained->record.boot == previous.boot &&
          !std::strncmp(previous.image, image, sizeof(previous.image)) &&
          !std::memcmp(previous.image, retained->record.image, sizeof(previous.image)) &&
          retained->record.uptimeMs >= previous.uptimeMs) previous = retained->record;
      previous.ended = 1;
      previous.endedBy = reason;
    }
    uint64_t nextBoot = state_.count ? state_.records[state_.count - 1].boot + 1 : 1;
    if (state_.count == Capacity) {
      std::memmove(state_.records, state_.records + 1, sizeof(Record) * (Capacity - 1));
      --state_.count;
    }
    Record current{};
    current.boot = nextBoot;
    current.startedBy = reason;
    std::snprintf(current.image, sizeof(current.image), "%s", image);
    std::snprintf(current.phase, sizeof(current.phase), "boot");
    state_.records[state_.count++] = current;
    state_.magic = Magic; state_.version = Version;
  }
  Record &current() { return state_.records[state_.count - 1]; }
  const Snapshot &snapshot() const { return state_; }
  bool save(Storage &storage) {
    Snapshot next = state_;
    next.generation++;
    seal(next);
    unsigned slot = active_ == 0 ? 1 : 0;
    if (!storage.write(slot, next)) return false;
    Snapshot verify{};
    if (!storage.read(slot, verify) || !valid(verify) ||
        std::memcmp(&next, &verify, sizeof(next))) return false;
    state_ = next;
    active_ = slot;
    return true;
  }
 private:
  Snapshot state_{};
  int active_ = -1;
};
} // namespace ResetJournal
