#include "terminal.h"
#include <cstdarg>
#include <cstdio>
#include "factory_config.h"
#include "operator_view.h"

namespace Terminal {
namespace {
SemaphoreHandle_t outputMutex = nullptr;
bool useColors = FACTORY_TERMINAL_COLOR != 0;
bool showDiagnostics = false;
constexpr size_t Width = 60;
const char *Reset = "\033[0m";
struct Guard {
  Guard() { if (outputMutex) xSemaphoreTake(outputMutex, portMAX_DELAY); }
  ~Guard() { if (outputMutex) xSemaphoreGive(outputMutex); }
};
const char *color(const char *value) { return useColors ? value : ""; }
void border(char kind = 'T') {
  Serial.print(color("\033[36m"));
  (void)kind;
  Serial.print('+');
  for (size_t i = 0; i < Width; ++i) Serial.print('-');
  Serial.print('+');
  Serial.println(color(Reset));
}
// Text emitted by the panels is ASCII except explicit status icons, which are
// outside the padded fields. Wrapping keeps long URLs/details inside the box.
void body(const String &value, const char *style = "") {
  size_t start = 0;
  do {
    size_t n = min(size_t(Width - 4), size_t(value.length() - start));
    size_t newline = value.indexOf('\n', start);
    if (newline < start + n) n = newline - start;
    String part = value.substring(start, start + n);
    Serial.print(color("\033[36m")); Serial.print("|  ");
    Serial.print(color(style)); Serial.print(part); Serial.print(color(Reset));
    for (size_t i = part.length(); i < Width - 2; ++i) Serial.print(' ');
    Serial.print(color("\033[36m")); Serial.print('|'); Serial.println(color(Reset));
    start += n;
    if (start < value.length() && value[start] == '\n') ++start;
  } while (start < value.length());
}
void message(const String &text) {
  const char *style = text.startsWith("[!]") ? "\033[31;1m" : "\033[2m";
  Serial.print(color(style)); Serial.print(text); Serial.println(color(Reset));
}
} // namespace

void begin() { outputMutex = xSemaphoreCreateMutex(); }
void colors(bool enabled) { Guard guard; useColors = enabled; }
void diagnostics(bool enabled) { Guard guard; showDiagnostics = enabled; }
bool diagnosticsEnabled() { Guard guard; return showDiagnostics; }
void operatorText(const std::string &text, uint8_t mood) {
  Guard guard;
  Serial.print(color(mood == 1 ? "\033[32m" : mood == 2 ? "\033[31m" : "\033[36m"));
  Serial.print(text.c_str()); Serial.print(color(Reset));
}
String duration(uint64_t ms) {
  uint64_t seconds = ms / 1000;
  char out[40];
  snprintf(out, sizeof(out), "%llud %02u:%02u:%02u",
    static_cast<unsigned long long>(seconds / 86400), unsigned((seconds / 3600) % 24),
    unsigned((seconds / 60) % 60), unsigned(seconds % 60));
  return String(out);
}
void banner(const char *image) {
  Guard guard;
  if (!showDiagnostics) { Serial.print(OperatorView::banner().c_str()); return; }
  Serial.println(); border();
  body("F A C T O R Y   /   C H E C K", "\033[1;37m");
  body("ESP32-CAM     FreeRTOS     Hardware diagnostics + reset flight recorder");
  body(String("IMAGE  ") + image + "      SERIAL 115200      HISTORY 10 BOOTS");
  border('B');
}
void section(const char *title) {
  Guard guard;
  if (!showDiagnostics) return;
  Serial.println(); Serial.print(color("\033[36;1m"));
  Serial.print("  -- "); Serial.print(title); Serial.print(" --"); Serial.println(color(Reset));
}
void println(const String &text) { Guard guard; if (showDiagnostics) message(text); }
void printf(const char *format, ...) {
  if (!diagnosticsEnabled()) return;
  char text[768];
  va_list args; va_start(args, format); vsnprintf(text, sizeof(text), format, args); va_end(args);
  size_t len = strlen(text);
  if (len && text[len - 1] == '\n') text[len - 1] = 0;
  Guard guard; message(String(text));
}
void result(const char *test, uint8_t state, const String &detail) {
  Guard guard;
  if (!showDiagnostics) return;
  const char *style = state == 1 ? "\033[32;1m" : state == 2 ? "\033[31;1m" : "\033[33m";
  Serial.print(color(style));
  Serial.printf("  %s %-11s %s", state == 1 ? "[OK]" : state == 2 ? "!" : "-",
    state == 1 ? "PASS" : state == 2 ? "FAIL" : "NOT TESTED", test);
  Serial.println(color(Reset));
  if (detail.length()) {
    Serial.print(color("\033[2m")); Serial.print("      "); Serial.print(detail); Serial.println(color(Reset));
  }
}
void row(const char *label, const String &value) {
  Guard guard;
  if (!showDiagnostics) return;
  char key[28]; snprintf(key, sizeof(key), "%-23.23s", label);
  Serial.print("  "); Serial.print(color("\033[2m")); Serial.print(key);
  Serial.print(color(Reset)); Serial.println(value);
}
void verdict(const char *title, uint8_t state) {
  Guard guard;
  if (!showDiagnostics) return;
  border(); body(title, state == 1 ? "\033[32;1m" : state == 2 ? "\033[31;1m" : "\033[33;1m"); border('B');
}
void history(const ResetJournal::Snapshot &s, uint64_t uptime, const char *const *testNames, size_t testCount) {
  Guard guard;
  if (!showDiagnostics) { Serial.print(OperatorView::history(s, uptime).c_str()); return; }
  Serial.println(); border();
  body("RESET FLIGHT RECORDER  /  newest first  /  persistent NVS", "\033[1;37m");
  body("BOOT   STARTED BY       LAST ALIVE          P/F/-       END / ACTION", "\033[2m");
  border('M');
  if (!s.count) body("No saved reset history is available.");
  for (size_t n = s.count; n > 0; --n) {
    const auto &r = s.records[n - 1];
    bool current = n == s.count;
    String alive = duration(current ? uptime : r.uptimeMs);
    char line[180];
    snprintf(line, sizeof(line), "#%-5llu %-15.15s %s%-17s %2u/%2u/%2u    %s",
      static_cast<unsigned long long>(r.boot), ResetJournal::reasonName(r.startedBy),
      current ? " " : ">", alive.c_str(), unsigned(r.passed), unsigned(r.failed), unsigned(r.skipped),
      ResetJournal::ending(r));
    body(line, r.failed || r.endedBy == 9 || r.endedBy == 14 ? "\033[33m" : "");
    body(String("       ") + r.image + "  /  last phase: " + r.phase, "\033[2m");
    if (r.failedTests && testNames) {
      String failed = "       Failed checks: ";
      for (size_t i = 0; i < testCount && i < 32; ++i) {
        if (r.failedTests & (1u << i)) {
          if (!failed.endsWith(": ")) failed += ", ";
          failed += testNames[i];
        }
      }
      body(failed, "\033[31m");
    }
  }
  border('M');
  body("> = at least this much uptime; the exact interruption time is unknown.");
  body("Cold power loss may appear as POWER ON. A BROWNOUT reason is hardware evidence.");
  body("NVS checkpoints: 60 s + test results + intentional restarts. Warm RAM: 1 s.");
  border('B');
}
} // namespace Terminal
