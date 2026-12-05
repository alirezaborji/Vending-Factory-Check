#pragma once
#include <Arduino.h>
#include "reset_journal.h"
#include <string>

namespace Terminal {
void begin();
void colors(bool enabled);
void diagnostics(bool enabled);
bool diagnosticsEnabled();
void operatorText(const std::string &text, uint8_t mood = 0);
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
