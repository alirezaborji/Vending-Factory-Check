#pragma once
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>

namespace FactoryPolicy {
inline std::string trim(std::string s) {
  const auto begin = s.find_first_not_of(" \t\r\n");
  if (begin == std::string::npos) return {};
  return s.substr(begin, s.find_last_not_of(" \t\r\n") - begin + 1);
}
inline std::string lower(std::string s) {
  for (auto &c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
inline bool hexDigest(const std::string &s, size_t digits) {
  if (s.size() != digits) return false;
  for (auto c : s) if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
  return true;
}
inline bool mergeDigest(std::string &saved, std::string value, size_t digits) {
  value = lower(trim(value));
  if (!hexDigest(value, digits) || (!saved.empty() && saved != value)) return false;
  saved = value;
  return true;
}
struct Metadata {
  std::string version, sha256, md5;
  size_t size = 0;
};
inline bool parseSize(const std::string &value, size_t &size) {
  if (value.empty()) return false;
  size_t result = 0;
  for (auto c : value) {
    if (c < '0' || c > '9' || result > (SIZE_MAX - size_t(c - '0')) / 10) return false;
    result = result * 10 + size_t(c - '0');
  }
  if (!result || (size && size != result)) return false;
  size = result; return true;
}
inline bool parseMetadata(const std::string &body, Metadata &out) {
  out = {};
  size_t start = 0;
  while (start < body.size()) {
    size_t end = body.find('\n', start);
    if (end == std::string::npos) end = body.size();
    auto line = trim(body.substr(start, end - start));
    start = end + 1;
    auto colon = line.find(':');
    if (colon == std::string::npos) continue;
    auto key = lower(trim(line.substr(0, colon)));
    auto value = trim(line.substr(colon + 1));
    if (key == "code version") {
      if (!out.version.empty() && out.version != value) return false;
      size_t i = !value.empty() && (value[0] == 'v' || value[0] == 'V') ? 1 : 0;
      bool digit = false; unsigned dots = 0;
      for (; i < value.size(); ++i) {
        if (value[i] >= '0' && value[i] <= '9') digit = true;
        else if (value[i] == '.' && digit) { ++dots; digit = false; }
        else return false;
      }
      if (!digit || dots < 2) return false;
      out.version = value;
    } else if (key == "sha256" || key == "sha-256" || key == "firmware sha256") {
      if (!mergeDigest(out.sha256, value, 64)) return false;
    } else if (key == "md5" || key == "firmware md5") {
      if (!mergeDigest(out.md5, value, 32)) return false;
    } else if (key == "size" || key == "firmware size" || key == "content-length") {
      if (!parseSize(value, out.size)) return false;
    }
  }
  return !out.version.empty();
}
inline bool eligible(const uint8_t *states, size_t required, bool failureLatched) {
  if (failureLatched) return false;
  for (size_t i = 0; i < required; ++i) if (states[i] != 1) return false;
  return true;
}
inline bool complete(size_t received, size_t declared, size_t advertised) {
  return declared && received == declared && (!advertised || advertised == declared);
}
} // namespace FactoryPolicy
