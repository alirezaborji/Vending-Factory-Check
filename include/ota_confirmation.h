#pragma once
#include <cstdint>

// Physical acceptance only: released -> fresh press -> released, all debounced.
// This controller cannot authorize anything if prerequisites fail or skip cancels it.
class OtaConfirmation {
 public:
  void arm(bool eligible, bool pressed, uint32_t now) {
    armed_ = eligible; phase_ = 0; lastPressed_ = pressed; changedAt_ = now;
  }
  void cancel() { armed_ = false; phase_ = 0; }
  bool active() const { return armed_; }
  bool poll(bool eligible, bool pressed, uint32_t now) {
    if (!eligible) cancel();
    if (!armed_) return false;
    if (pressed != lastPressed_) { lastPressed_ = pressed; changedAt_ = now; }
    if (uint32_t(now - changedAt_) < 50) return false;
    if (phase_ == 0 && !pressed) phase_ = 1;
    else if (phase_ == 1 && pressed) phase_ = 2;
    else if (phase_ == 2 && !pressed) { cancel(); return true; }
    return false;
  }
 private:
  bool armed_ = false;
  bool lastPressed_ = false;
  uint8_t phase_ = 0;
  uint32_t changedAt_ = 0;
};
