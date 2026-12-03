#pragma once
#include <Arduino.h>
#include "reset_journal.h"

namespace Terminal {
void begin();
void colors(bool enabled);
void banner(const char *image);
void section(const char *title);
void println(const String &text = "");
void printf(const char *format, ...) __attribute__((format(printf, 1, 2)));
void result(const char *test, uint8_t state, const String &detail);
void row(const char *label, const String &value);
void verdict(const char *title, uint8_t state);
void history(const ResetJournal::Snapshot &snapshot, uint64_t currentUptimeMs,
             const char *const *testNames, size_t testCount);
String duration(uint64_t ms);
} // namespace Terminal
