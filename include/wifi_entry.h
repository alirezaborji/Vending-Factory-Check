#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

// Bounded serial input for the Wi-Fi wizard. SSID/password bytes retain their
// case and spaces; none of this class's input is ever echoed or persisted.
namespace WifiEntry {
enum class Stage { NetworkName, Password, Ready, Cancelled };
enum class Event { None, NeedPassword, Ready, InvalidName, InvalidPassword, Cancelled };
class Input {
 public:
  Input() { reset(); }
  ~Input() { clear(); }
  Input(const Input &) = delete;
  Input &operator=(const Input &) = delete;
  void reset() {
    clear(); stage_ = Stage::NetworkName;
    // Keep CR/LF pairing across retries; the next non-LF byte clears it.
  }
  void clear() {
    wipe(line_, sizeof(line_)); wipe(name_, sizeof(name_)); wipe(password_, sizeof(password_));
    used_ = 0; invalid_ = false; stage_ = Stage::Cancelled;
  }
  Stage stage() const { return stage_; }
  const char *name() const { return name_; }
  const char *password() const { return password_; }
  Event feed(uint8_t c) {
    if (ignoreLf_) { ignoreLf_ = false; if (c == '\n') return Event::None; }
    if (stage_ == Stage::Ready || stage_ == Stage::Cancelled) return Event::None;
    if (c == '\r' || c == '\n') {
      ignoreLf_ = c == '\r';
      return finish();
    }
    if (c == 8 || c == 127) {
      size_t previous = used_;
      if (used_) {
        --used_;
        while (used_ && (uint8_t(line_[used_]) & 0xC0) == 0x80) --used_;
        wipe(line_ + used_, previous - used_);
      }
      return Event::None;
    }
    if (c == 21) { resetLine(); return Event::None; } // Ctrl-U clears the current line.
    if (c < 32) { invalid_ = true; return Event::None; }
    size_t limit = stage_ == Stage::NetworkName ? 32 : 64;
    if (used_ >= limit) invalid_ = true;
    else { line_[used_++] = char(c); line_[used_] = 0; }
    return Event::None;
  }
 private:
  static void wipe(char *data, size_t count) {
    volatile char *p = data;
    while (count--) *p++ = 0;
  }
  void resetLine() { wipe(line_, sizeof(line_)); used_ = 0; invalid_ = false; }
  bool validPassword() const {
    if (!used_) return true; // Open network.
    if (used_ >= 8 && used_ <= 63) return true;
    if (used_ != 64) return false;
    for (size_t i = 0; i < used_; ++i) {
      char c = line_[i];
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
  }
  Event finish() {
    if (!invalid_ && std::strcmp(line_, "/cancel") == 0) { clear(); return Event::Cancelled; }
    if (stage_ == Stage::NetworkName) {
      if (invalid_ || !used_) { resetLine(); return Event::InvalidName; }
      std::memcpy(name_, line_, used_ + 1);
      resetLine(); stage_ = Stage::Password;
      return Event::NeedPassword;
    }
    if (invalid_ || !validPassword()) { resetLine(); return Event::InvalidPassword; }
    std::memcpy(password_, line_, used_ + 1);
    resetLine(); stage_ = Stage::Ready;
    return Event::Ready;
  }
  char line_[65]{};
  char name_[33]{};
  char password_[65]{};
  size_t used_ = 0;
  bool invalid_ = false;
  bool ignoreLf_ = false;
  Stage stage_ = Stage::NetworkName;
};
} // namespace WifiEntry
