#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include "reset_journal.h"
#include "ota_policy.h"

// Text-only presentation shared by firmware and the native terminal preview.
// Numeric test IDs match the existing journal format; never reorder them here.
namespace OperatorView {
constexpr size_t Width = 62;
struct Check { const char *name; uint32_t mask; const char *action; };
constexpr Check Checks[] = {
  {"Saved settings", 0x007, "Saved settings need attention. Ask support to check this device."},
  {"Memory", 0x010, "The memory check failed. Ask support to check this device."},
  {"SD card", 0x008, "The SD card needs attention. Ask support to check the card."},
  {"Button", 0x020, "The button was not confirmed. Restart and follow the button prompt."},
  {"Wi-Fi", 0x0C0, "Check that the Wi-Fi router is on and within range."},
  {"Software update", 0x300, "The software update is unavailable. Check the internet or contact support."}
};
constexpr size_t CheckCount = sizeof(Checks) / sizeof(Checks[0]);
inline uint8_t state(const uint8_t *states, size_t count, uint32_t mask) {
  bool waiting = false;
  for (unsigned i = 0; i < 32; ++i) if (mask & (1u << i)) {
    if (i < count && states[i] == 2) return 2;
    if (i >= count || states[i] != 1) waiting = true;
  }
  return waiting ? 0 : 1;
}
inline std::string rule() { return "+" + std::string(Width - 2, '-') + "+\n"; }
inline std::string line(const std::string &text = "") {
  constexpr size_t content = Width - 6;
  std::string out;
  size_t start = 0;
  do {
    size_t n = text.size() - start;
    if (n > content) {
      n = content;
      auto space = text.rfind(' ', start + n);
      if (space != std::string::npos && space > start) n = space - start;
    }
    auto part = text.substr(start, n);
    out += "|  " + part + std::string(content - part.size(), ' ') + "  |\n";
    start += n;
    while (start < text.size() && text[start] == ' ') ++start;
  } while (start < text.size());
  return out;
}
inline std::string card(const std::string &title, const std::string &message = "") {
  return "\n" + rule() + line(title) + (message.empty() ? "" : line() + line(message)) + rule();
}
inline std::string duration(uint64_t ms) {
  uint64_t seconds = ms / 1000;
  char text[64];
  if (seconds >= 86400) std::snprintf(text, sizeof(text), "%llu d %llu h",
    static_cast<unsigned long long>(seconds / 86400), static_cast<unsigned long long>((seconds / 3600) % 24));
  else if (seconds >= 3600) std::snprintf(text, sizeof(text), "%llu h %02llu min",
    static_cast<unsigned long long>(seconds / 3600), static_cast<unsigned long long>((seconds / 60) % 60));
  else if (seconds >= 60) std::snprintf(text, sizeof(text), "%llu min %02llu sec",
    static_cast<unsigned long long>(seconds / 60), static_cast<unsigned long long>(seconds % 60));
  else std::snprintf(text, sizeof(text), "%llu sec", static_cast<unsigned long long>(seconds));
  return text;
}
inline std::string banner() {
  return card("ROBOT MARKET  /  DEVICE CHECK", "Keep the power connected. Follow the button prompts.");
}
inline std::string result(const char *name, uint8_t status) {
  char text[96];
  std::snprintf(text, sizeof(text), "  %-22s  %s\n", name, status == 1 ? "[ OK ]" : status == 2 ? "[ CHECK ]" : "[ WAIT ]");
  return text;
}
inline std::string summary(const uint8_t *states, size_t count, bool failureLatched,
                           bool historyHealthy, uint64_t uptime) {
  std::string out = "\n" + rule() + line("DEVICE CHECK RESULTS") + rule();
  bool failed = failureLatched || !historyHealthy;
  bool waiting = false;
  for (const auto &check : Checks) {
    uint8_t status = state(states, count, check.mask);
    failed |= status == 2;
    waiting |= status == 0;
    auto row = result(check.name, status);
    row.pop_back();
    out += line(row.substr(2));
  }
  out += rule();
  if (failed) {
    out += line("NEEDS ATTENTION") + line("Software will not be installed.");
    bool explained = false;
    for (const auto &check : Checks) if (state(states, count, check.mask) == 2) {
      out += line() + line(check.action); explained = true;
    }
    if (!historyHealthy) { out += line("Restart history could not be saved. Contact support."); explained = true; }
    if (count > 11 && states[11] == 2) { out += line("Software installation did not finish. Contact support."); explained = true; }
    if (!explained) out += line("An earlier check failed. Restart the device and try again.");
  } else if (waiting) {
    out += line("CHECKS NOT COMPLETED") + line("Software will not be installed.") +
      line("Ask support to complete the waiting checks.");
  } else if (count > 11 && states[11] == 1) {
    out += line("INSTALLATION COMPLETE") + line("Restarting into the vending software.");
  } else {
    out += line("CHECKS PASSED") + line("Ready to install the vending software.");
  }
  out += line() + line("Running for: " + duration(uptime)) + rule();
  return out;
}
inline const char *reason(uint32_t value) {
  switch (value) {
    case 1: return "Power-on restart";
    case 2: return "Restart button used";
    case 3: return "Program restarted";
    case 4: case 15: return "Program stopped unexpectedly";
    case 5: case 6: case 7: return "Device stopped responding";
    case 8: return "Device woke from sleep";
    case 9: return "Low supply voltage";
    case 14: return "Power interruption detected";
    default: return "Restart reason unavailable";
  }
}
inline const char *ending(const ResetJournal::Record &record) {
  if (!record.ended) return "Running now";
  if (record.endedBy == 3 && record.intent == ResetJournal::Intent::NvsCheck) return "Automatic check restart";
  if (record.endedBy == 3 && record.intent == ResetJournal::Intent::OtaHandoff) return "Software installation restart";
  return reason(record.endedBy);
}
inline std::string history(const ResetJournal::Snapshot &s, uint64_t uptime) {
  std::string out = "\n" + rule() + line("RECENT RESTARTS") + line("Newest first. Up to 10 runs are saved.") + rule();
  if (!s.count) out += line("Restart history is not available. Contact support.");
  for (size_t n = s.count; n > 0; --n) {
    const auto &r = s.records[n - 1];
    auto running = duration(n == s.count ? uptime : r.uptimeMs);
    char row[128];
    std::snprintf(row, sizeof(row), "#%-3llu %-29s %s",
      static_cast<unsigned long long>(r.boot), OperatorView::ending(r), running.c_str());
    out += line(row);
  }
  out += rule() + line("Running times are the last saved times.") +
    line("A sudden power cut can lose the final minute.") + rule();
  return out;
}
inline std::string updateChoice(const uint8_t *states, size_t count, bool failureLatched,
                                bool historyHealthy, bool skipped = false) {
  if (skipped) return card("SOFTWARE UPDATE SKIPPED",
    "No update will start. The checker will keep running. Type install if you want to ask again.");
  bool eligible = count >= 10 && historyHealthy && FactoryPolicy::eligible(states, 10, failureLatched);
  if (eligible) return "\n" + rule() + line("RUN THE SOFTWARE UPDATE?") + line() +
    line("YES: Press and release IO0 to install the vending software.") +
    line("NO: Type skip, then send it.") + line() +
    line("Use a new button press after this question appears.") +
    line("Keep the power connected during installation.") + rule();
  std::string out = "\n" + rule() + line("SOFTWARE UPDATE IS BLOCKED") +
    line("No update will start. These checks need attention:") + line();
  bool explained = false;
  for (const auto &check : Checks) {
    uint8_t status = state(states, count, check.mask);
    if (status != 1) {
      out += line(std::string("- ") + check.name + (status == 2 ? ": needs attention" : ": not completed"));
      explained = true;
    }
  }
  if (!historyHealthy) { out += line("- Restart history could not be saved."); explained = true; }
  if (count > 11 && states[11] == 2) { out += line("- The last software installation did not finish."); explained = true; }
  if (!explained) out += line("- An earlier check failed during this run.");
  out += line() + line("Resolve the issue, then restart and complete the checks.") + rule();
  return out;
}
inline std::string wifiNamePrompt(bool retry = false) {
  return card(retry ? "WI-FI DID NOT CONNECT" : "CONNECT TO WI-FI",
    "Enter the Wi-Fi network name (SSID), then send it. Type /cancel to finish without Wi-Fi. Each entry has a 3-minute time limit.");
}
inline std::string wifiPasswordPrompt() {
  return card("WI-FI PASSWORD",
    "Enter the password, then send it. The device will not print the password. For an open network, send an empty line. Type /cancel to stop.");
}
inline std::string wifiConnected(const std::string &ip) {
  return "\n" + rule() + line("WI-FI CONNECTED") + line("Connection successful.") +
    line("IP address: " + ip) + rule();
}
inline std::string help() {
  return card("HELP", "Type report to see the results.") +
    "  history    Show earlier restarts\n  run        Repeat the checks\n  wifi       Change or retry the Wi-Fi connection\n  install    Ask to install the vending software\n  skip       Continue without installing software\n  help       Show these instructions\n";
}
} // namespace OperatorView
