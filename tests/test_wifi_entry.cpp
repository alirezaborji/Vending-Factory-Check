#include "wifi_entry.h"
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

using namespace WifiEntry;
std::vector<Event> send(Input &input, const std::string &text) {
  std::vector<Event> events;
  for (unsigned char c : text) {
    auto event = input.feed(c);
    if (event != Event::None) events.push_back(event);
  }
  return events;
}
int main() {
  Input input;
  auto events = send(input, "  Mixed Case Network  \r\n  Case Sensitive Password  \r\n");
  assert((events == std::vector<Event>{Event::NeedPassword, Event::Ready}));
  assert(std::string(input.name()) == "  Mixed Case Network  ");
  assert(std::string(input.password()) == "  Case Sensitive Password  ");
  assert(input.stage() == Stage::Ready);
  input.clear();
  assert(!*input.name() && !*input.password());

  // CR/LF must not become an accidental empty password; an explicit second
  // empty line does intentionally select an open network.
  input.reset();
  assert((send(input, "Open network\r\n") == std::vector<Event>{Event::NeedPassword}));
  assert(input.stage() == Stage::Password);
  assert((send(input, "\r\n") == std::vector<Event>{Event::Ready}));
  assert(!*input.password());
  input.reset();
  assert((send(input, "Open network\n\n") == std::vector<Event>{Event::NeedPassword, Event::Ready}));

  input.reset();
  assert((send(input, "\n") == std::vector<Event>{Event::InvalidName}));
  assert((send(input, std::string(33, 'N') + "\n") == std::vector<Event>{Event::InvalidName}));
  assert((send(input, std::string(32, 'N') + "\n") == std::vector<Event>{Event::NeedPassword}));
  assert((send(input, "short\n") == std::vector<Event>{Event::InvalidPassword}));
  assert((send(input, std::string(65, 'A') + "\n") == std::vector<Event>{Event::InvalidPassword}));
  assert((send(input, std::string(64, 'G') + "\n") == std::vector<Event>{Event::InvalidPassword}));
  assert((send(input, std::string(64, 'a') + "\n") == std::vector<Event>{Event::Ready}));
  assert(std::string(input.password()) == std::string(64, 'a'));

  // Editing stays local to the current field; control characters cannot leak
  // terminal commands into a network name.
  input.reset();
  assert((send(input, "Mistak\bke\n") == std::vector<Event>{Event::NeedPassword}));
  assert(std::string(input.name()) == "Mistake");
  assert((send(input, "wrong\x15" "goodpass\n") == std::vector<Event>{Event::Ready}));
  assert(std::string(input.password()) == "goodpass");
  input.reset();
  assert((send(input, std::string("bad\0name\n", 9)) == std::vector<Event>{Event::InvalidName}));
  assert((send(input, "name\x1b[31m\n") == std::vector<Event>{Event::InvalidName}));
  input.reset();
  assert((send(input, "Net\xc3\xa9\b\n") == std::vector<Event>{Event::NeedPassword}));
  assert(std::string(input.name()) == "Net");

  input.reset();
  assert((send(input, "/cancel\r\n") == std::vector<Event>{Event::Cancelled}));
  assert(input.stage() == Stage::Cancelled && !*input.password() && !*input.name());
  input.reset();
  send(input, "Network\r\n");
  assert((send(input, "/cancel\r\n") == std::vector<Event>{Event::Cancelled}));
  assert(!*input.name() && !*input.password());
  input.reset();
  assert((send(input, "Network\r\npassword\r\n") == std::vector<Event>{Event::NeedPassword, Event::Ready}));
  assert(std::string(input.password()) == "password");
  input.reset();
  assert(!*input.name() && !*input.password());
  std::cout << "PASS: SSID/password entry, spaces/case, CRLF, open networks, length limits, editing, cancellation and credential clearing\n";
}
