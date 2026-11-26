#include "ota_policy.h"
#include <cassert>
#include <iostream>

int main() {
  using namespace FactoryPolicy;
  Metadata m;
  assert(parseMetadata("Code Version: v15.2.94\nException[matin]: 188\n", m));
  assert(m.version == "v15.2.94" && m.sha256.empty() && m.size == 0);
  assert(!parseMetadata("<html>Error</html>", m));
  assert(!parseMetadata("Code Version: v15.2.garbage\n", m));
  assert(!parseMetadata("Code Version: v15.2.94\nSHA256: bad\n", m));
  assert(!parseMetadata("Code Version: v15.2.94\nSize: 9999999999999999999999999999999\n", m));
  const std::string hash(64, 'a');
  assert(parseMetadata("Code Version: v15.2.94\nSHA256: " + hash + "\nSize: 1858016\n", m));
  assert(m.sha256 == hash && m.size == 1858016);
  assert(!mergeDigest(m.sha256, std::string(64, 'b'), 64));
  assert(!parseMetadata("Code Version: v15.2.94\nSize: 42\nSize: 43\n", m));
  assert(complete(1858016, 1858016, 1858016));
  assert(complete(1858016, 1858016, 0));
  assert(!complete(1858015, 1858016, 0));
  assert(!complete(1858016, 1858016, 1858015));
  assert(!complete(0, 0, 0));
  uint8_t states[9] = {1,1,1,1,1,1,1,1,1};
  assert(eligible(states, 9, false));
  assert(!eligible(states, 9, true));
  for (auto &state : states) {
    state = 0; assert(!eligible(states, 9, false));
    state = 2; assert(!eligible(states, 9, false));
    state = 1;
  }
  std::cout << "PASS: metadata parsing, conflicting/malformed digests, exact length, every prerequisite and failure latch\n";
}
