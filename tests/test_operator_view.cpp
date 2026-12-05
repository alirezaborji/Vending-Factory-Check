#include "operator_view.h"
#include <cassert>
#include <iostream>
#include <sstream>

using namespace OperatorView;
void portableScreen(const std::string &text) {
  std::istringstream lines(text); std::string row;
  while (std::getline(lines, row)) {
    assert(row.size() <= Width);
    if (!row.empty() && (row.front() == '|' || row.front() == '+')) assert(row.size() == Width);
    for (unsigned char c : row) assert(c >= 32 && c < 127);
  }
  for (const char *jargon : {"NVS", "PSRAM", "FreeRTOS", "CRC", "TLS", "http", "heap", "firmware", "metadata"})
    assert(text.find(jargon) == std::string::npos);
}
int main(int argc, char **) {
  uint8_t states[12] = {1,1,1,1,1,1,1,1,1,1,0,0};
  auto ready = summary(states, 12, false, true, 3720000);
  assert(ready.find("CHECKS PASSED") != std::string::npos);
  assert(ready.find("INSTALLATION COMPLETE") == std::string::npos);
  assert(ready.find("CHECKS NOT COMPLETED") == std::string::npos);
  portableScreen(ready); portableScreen(banner()); portableScreen(help());
  portableScreen(wifiNamePrompt()); portableScreen(wifiNamePrompt(true));
  portableScreen(wifiPasswordPrompt());
  auto connected = wifiConnected("192.168.1.128");
  assert(connected.find("WI-FI CONNECTED") != std::string::npos);
  assert(connected.find("Connection successful.") != std::string::npos);
  assert(connected.find("IP address: 192.168.1.128") != std::string::npos);
  portableScreen(connected);
  auto question = updateChoice(states, 12, false, true);
  assert(question.find("RUN THE SOFTWARE UPDATE?") != std::string::npos);
  assert(question.find("YES: Press and release IO0") != std::string::npos);
  assert(question.find("NO: Type skip") != std::string::npos);
  portableScreen(question);
  for (size_t i = 0; i < 10; ++i) {
    states[i] = 2;
    auto failed = summary(states, 12, true, true, 1000);
    assert(failed.find("NEEDS ATTENTION") != std::string::npos);
    assert(failed.find("CHECKS PASSED") == std::string::npos);
    portableScreen(failed);
    auto blocked = updateChoice(states, 12, true, true);
    assert(blocked.find("SOFTWARE UPDATE IS BLOCKED") != std::string::npos);
    assert(blocked.find("YES:") == std::string::npos);
    portableScreen(blocked);
    states[i] = 0;
    auto missing = summary(states, 12, false, true, 1000);
    assert(missing.find("CHECKS NOT COMPLETED") != std::string::npos);
    assert(missing.find("CHECKS PASSED") == std::string::npos);
    portableScreen(missing);
    assert(updateChoice(states, 12, false, true).find("SOFTWARE UPDATE IS BLOCKED") != std::string::npos);
    states[i] = 1;
  }
  states[5] = 99;
  assert(state(states, 12, 1u << 5) == 0);
  states[5] = 1;
  assert(summary(states, 12, true, true, 0).find("NEEDS ATTENTION") != std::string::npos);
  assert(summary(states, 12, false, false, 0).find("NEEDS ATTENTION") != std::string::npos);
  assert(updateChoice(states, 12, true, true).find("SOFTWARE UPDATE IS BLOCKED") != std::string::npos);
  assert(updateChoice(states, 12, false, false).find("SOFTWARE UPDATE IS BLOCKED") != std::string::npos);
  auto skipped = updateChoice(states, 12, false, true, true);
  assert(skipped.find("SOFTWARE UPDATE SKIPPED") != std::string::npos);
  assert(skipped.find("YES:") == std::string::npos);
  portableScreen(skipped);
  states[11] = 1;
  assert(summary(states, 12, false, true, 0).find("INSTALLATION COMPLETE") != std::string::npos);
  states[11] = 0;
  ResetJournal::Snapshot historyData{};
  historyData.count = 3;
  for (size_t i = 0; i < 3; ++i) {
    auto &r = historyData.records[i]; r.boot = i + 1; r.ended = i != 2;
    r.uptimeMs = 3600000 * (i + 1);
  }
  historyData.records[0].endedBy = 9;
  historyData.records[1].endedBy = 3;
  historyData.records[1].intent = ResetJournal::Intent::NvsCheck;
  auto restarts = history(historyData, 65000);
  assert(restarts.find("Low supply voltage") != std::string::npos);
  assert(restarts.find("Automatic check restart") != std::string::npos);
  assert(restarts.find("Running now") != std::string::npos);
  portableScreen(restarts);
  portableScreen(card("YOUR TURN", "Press the IO0 button now, then release it. You have 30 seconds."));
  if (argc > 1) {
    std::cout << "OPERATOR SCREEN PREVIEW - SAMPLE DATA\n" << banner()
      << "\n  Checking the device. Please wait...\n\n";
    for (size_t i = 0; i < 3; ++i) std::cout << result(Checks[i].name, 1);
    std::cout << card("YOUR TURN", "Press the IO0 button now, then release it. You have 30 seconds.");
    for (size_t i = 3; i < CheckCount; ++i) std::cout << result(Checks[i].name, 1);
    std::cout << ready << updateChoice(states, 12, false, true)
      << restarts;
    states[3] = 2;
    std::cout << "\nEXAMPLE: A CARD NEEDS ATTENTION\n" << summary(states, 12, true, true, 120000)
      << updateChoice(states, 12, true, true);
    std::cout << "\nEXAMPLE: WI-FI SETUP AFTER A CONNECTION PROBLEM\n"
      << wifiNamePrompt() << wifiPasswordPrompt() << connected;
  } else std::cout << "PASS: operator wording, narrow ASCII layout, ready/wait/fail decisions, historical reset explanations\n";
}
