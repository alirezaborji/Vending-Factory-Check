#include "ota_confirmation.h"
#include <cassert>
#include <iostream>

int main() {
  OtaConfirmation button;
  button.arm(true, false, 0);
  assert(button.active());
  assert(!button.poll(true, false, 50));
  assert(!button.poll(true, true, 100));
  assert(!button.poll(true, true, 149));
  assert(!button.poll(true, true, 150));
  assert(!button.poll(true, false, 200));
  assert(!button.poll(true, false, 249));
  assert(button.poll(true, false, 250));
  assert(!button.active());
  assert(!button.poll(true, false, 1000)); // Exactly one acceptance.

  // A button already held before the final question cannot count as acceptance.
  button.arm(true, true, 1000);
  assert(!button.poll(true, true, 2000));
  assert(!button.poll(true, false, 2100));
  assert(!button.poll(true, false, 2150));
  assert(!button.poll(true, true, 2200));
  assert(!button.poll(true, true, 2250));
  assert(!button.poll(true, false, 2300));
  assert(button.poll(true, false, 2350));

  // Bouncing contacts do not complete a press or release.
  button.arm(true, false, 3000);
  button.poll(true, false, 3050);
  button.poll(true, true, 3100);
  button.poll(true, false, 3120);
  button.poll(true, true, 3140);
  assert(!button.poll(true, true, 3189));
  assert(!button.poll(true, false, 3190));
  assert(!button.poll(true, false, 3300));

  // A failure while waiting immediately revokes acceptance.
  button.arm(true, false, 4000);
  button.poll(true, false, 4050);
  button.poll(true, true, 4100);
  button.poll(true, true, 4150);
  assert(!button.poll(false, false, 4200));
  assert(!button.active());
  assert(!button.poll(true, false, 4300));
  button.arm(false, false, 4400);
  assert(!button.active());

  // Skip cancels the physical confirmation. Only an explicit re-arm can restore it.
  button.arm(true, false, 5000);
  button.poll(true, false, 5050);
  button.cancel();
  for (uint32_t t = 5100; t < 6000; t += 50) assert(!button.poll(true, (t / 50) & 1, t));
  assert(!button.active());

  // Debounce works across the millis() rollover.
  button.arm(true, false, UINT32_MAX - 25);
  assert(!button.poll(true, false, 30));
  assert(!button.poll(true, true, 40));
  assert(!button.poll(true, true, 90));
  assert(!button.poll(true, false, 100));
  assert(button.poll(true, false, 150));
  std::cout << "PASS: fresh IO0 press/release, debounce, held button, cancellation, failure lock and timer rollover\n";
}
