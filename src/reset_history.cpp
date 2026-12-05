#include "reset_history.h"
#include <Arduino.h>
#include <Preferences.h>
#include <esp_attr.h>
#include <esp_timer.h>
#include "terminal.h"

namespace ResetHistory {
namespace {
RTC_NOINIT_ATTR ResetJournal::WarmCheckpoint retained;
ResetJournal::Journal journal;
SemaphoreHandle_t dataMutex = nullptr;
bool ready = false;
bool storageHealthy = false;
bool errorPrinted = false;
bool closing = false;
const char *const *labels = nullptr;
size_t labelCount = 0;

class NvsStorage : public ResetJournal::Storage {
 public:
  Preferences prefs;
  bool exists(unsigned slot) override { return prefs.isKey(slot ? "slot1" : "slot0"); }
  bool read(unsigned slot, ResetJournal::Snapshot &out) override {
    const char *key = slot ? "slot1" : "slot0";
    return prefs.getBytesLength(key) == sizeof(out) && prefs.getBytes(key, &out, sizeof(out)) == sizeof(out);
  }
  bool write(unsigned slot, const ResetJournal::Snapshot &value) override {
    return prefs.putBytes(slot ? "slot1" : "slot0", &value, sizeof(value)) == sizeof(value);
  }
} storage;

void updateWarm() {
  journal.current().uptimeMs = uptimeMs();
  retained = ResetJournal::warm(journal.current());
}
bool checkpoint() {
  updateWarm();
  bool ok = journal.save(storage);
  if (!ok) storageHealthy = false; // Sticky failure, including if a later retry succeeds.
  return ok;
}
void task(void *) {
  uint64_t lastSave = uptimeMs();
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    xSemaphoreTake(dataMutex, portMAX_DELAY);
    updateWarm();
    if (!closing && uptimeMs() - lastSave >= 60000) {
      checkpoint();
      lastSave = uptimeMs();
    }
    bool warn = !storageHealthy && !errorPrinted;
    errorPrinted |= warn;
    xSemaphoreGive(dataMutex);
    if (warn) Terminal::println("[!] Reset journal checkpoint failed. OTA is locked; history may be incomplete.");
  }
}
} // namespace

uint64_t uptimeMs() { return static_cast<uint64_t>(esp_timer_get_time()) / 1000; }
bool begin(uint32_t reason, const char *image, const char *const *testNames, size_t testCount) {
  labels = testNames; labelCount = testCount;
  dataMutex = xSemaphoreCreateMutex();
  if (!dataMutex || !storage.prefs.begin("factoryreset", false)) return false;
  auto loaded = journal.load(storage);
  if (loaded == ResetJournal::Load::Corrupt) {
    Terminal::println("[!] Neither reset journal copy is valid. Stored data was left intact; OTA is locked.");
    return false;
  }
  if (loaded == ResetJournal::Load::Recovered)
    Terminal::println("[!] Recovered reset history from the other valid NVS journal copy.");
  auto priorWarm = retained;
  journal.start(reason, image, &priorWarm);
  storageHealthy = true;
  ready = true;
  if (!checkpoint()) return false;
  if (xTaskCreate(task, "reset-history", 6144, nullptr, 1, nullptr) != pdPASS) {
    storageHealthy = false; return false;
  }
  return true;
}
void phase(const char *name) {
  if (!ready) return;
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  snprintf(journal.current().phase, sizeof(journal.current().phase), "%s", name);
  updateWarm();
  xSemaphoreGive(dataMutex);
}
bool results(unsigned passed, unsigned failed, unsigned skipped, const char *name, uint32_t failedTests) {
  if (!ready) return false;
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  auto &r = journal.current();
  r.passed = passed; r.failed = failed; r.skipped = skipped;
  r.failedTests = failedTests;
  snprintf(r.phase, sizeof(r.phase), "%s", name);
  bool ok = closing ? true : checkpoint();
  if (closing) updateWarm();
  xSemaphoreGive(dataMutex);
  return ok;
}
bool plannedRestart(ResetJournal::Intent intent) {
  if (!ready) return false;
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  journal.current().intent = intent;
  bool ok = checkpoint();
  if (ok) closing = true; // No NVS writes after OTA boot selection or restart preparation.
  xSemaphoreGive(dataMutex);
  return ok;
}
void cancelRestart() {
  if (!ready) return;
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  closing = false;
  journal.current().intent = ResetJournal::Intent::None;
  checkpoint();
  xSemaphoreGive(dataMutex);
}
bool healthy() {
  if (!dataMutex) return false;
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  bool ok = ready && storageHealthy;
  xSemaphoreGive(dataMutex);
  return ok;
}
void print() {
  ResetJournal::Snapshot copy{};
  if (dataMutex) xSemaphoreTake(dataMutex, portMAX_DELAY);
  if (ready) copy = journal.snapshot();
  if (dataMutex) xSemaphoreGive(dataMutex);
  Terminal::history(copy, uptimeMs(), labels, labelCount);
}
} // namespace ResetHistory
