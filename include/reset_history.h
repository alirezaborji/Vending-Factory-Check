#pragma once
#include <cstdint>
#include "reset_journal.h"

namespace ResetHistory {
bool begin(uint32_t resetReason, const char *image, const char *const *testNames, size_t testCount);
void phase(const char *name);
bool results(unsigned passed, unsigned failed, unsigned skipped, const char *phase,
             uint32_t failedTests = 0);
bool plannedRestart(ResetJournal::Intent intent);
void cancelRestart();
void print();
bool healthy();
uint64_t uptimeMs();
} // namespace ResetHistory
