#include <Arduino.h>
#include <Preferences.h>
#include <SD_MMC.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include <esp_heap_caps.h>
#include <esp_psram.h>
#include <esp_ota_ops.h>
#include <nvs.h>
#include <mbedtls/sha256.h>
#include <mbedtls/version.h>
#include <mbedtls/base64.h>
#include <MD5Builder.h>
#include "ota_policy.h"
#include "factory_config.h"
#include "reset_history.h"
#include "terminal.h"
#include "operator_view.h"
#include "ota_confirmation.h"
#include "wifi_entry.h"
#include <esp_system.h>

#if MBEDTLS_VERSION_MAJOR >= 3
#define mbedtls_sha256_starts_ret mbedtls_sha256_starts
#define mbedtls_sha256_update_ret mbedtls_sha256_update
#define mbedtls_sha256_finish_ret mbedtls_sha256_finish
#endif

// Defer Arduino's early rollback confirmation to the postboot health checks.
extern "C" bool verifyRollbackLater() { return true; }

// One FreeRTOS worker owns storage, Wi-Fi, HTTP and serial command handling.
// No application tasks, database, MQTT, web server or production namespaces.
namespace {
enum Test { Nvs, NvsReboot, ResetLog, Sd, Psram, Button, Scan, Wifi, Endpoint,
            OtaReady, OtaStorage, OtaComplete, Count };
enum State : uint8_t { NotTested, Pass, Fail };
const char *names[] = {"NVS read/write", "NVS reboot persistence", "Reset flight recorder", "SD file I/O",
  "PSRAM patterns", "IO0 press/release", "Wi-Fi scan", "Wi-Fi connection/DHCP",
  "Endpoint response", "OTA readiness", "OTA slot storage", "OTA verified handoff"};
State results[Count] = {};
String lastDetails[Count];
uint8_t displayedChecks[OperatorView::CheckCount] = {};
constexpr char Namespace[] = "factorycheck";
constexpr char TestFile[] = "/factory-check.tmp";
constexpr uint32_t SessionMagic = 0xFC102603;
uint8_t io[4096];
uint8_t readback[4096];
bool sdMounted = false;
bool pendingOta = false;
uint32_t expectedAddress = 0;
String expectedId;
String command;
String firmwareUrl = FACTORY_OTA_URL;
String versionUrl = FACTORY_VERSION_URL;
FactoryPolicy::Metadata latestMetadata;
bool failureLatched = false;
bool otaArmed = false;
OtaConfirmation otaConfirmation;
bool otaSkipped = false;

void completeOta();
void showUpdateChoice();
bool otaEligible() {
  return ResetHistory::healthy() && FactoryPolicy::eligible(reinterpret_cast<const uint8_t *>(results),
                                 OtaReady + 1, failureLatched);
}
void loadVendingOtaConfig() {
  // Same read-only overrides as Vending loadFactorySettings(); never save them.
  Preferences p;
  if (p.begin("factory", true)) {
    String primary = p.getString("otaPrimary", "https://charm-arad.ir/");
    firmwareUrl = primary + p.getString("otaBin", "wp-content/testOTA.bin");
    versionUrl = primary + p.getString("otaVersion", "wp-content/versionOTA.md");
    p.end();
  }
  Terminal::println("[i] Vending version URL: " + versionUrl);
  Terminal::println("[i] Vending firmware URL: " + firmwareUrl);
  Terminal::println(FACTORY_OTA_VERIFY_TLS ? "[i] TLS: configured CA verification" :
    "[i] TLS: Vending USE_CA_CERT=0 (certificate verification disabled)");
}

void pauseMs(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
void report(Test test, State state, const String &detail) {
  results[test] = state;
  lastDetails[test] = detail.substring(0, 256);
  if (state == Fail) { failureLatched = true; otaArmed = false; otaConfirmation.cancel(); }
  Terminal::result(names[test], state, detail);
  unsigned passed = 0, failed = 0, skipped = 0;
  uint32_t failedTests = 0;
  for (unsigned i = 0; i < Count; ++i) {
    passed += results[i] == Pass; failed += results[i] == Fail; skipped += results[i] == NotTested;
    if (results[i] == Fail) failedTests |= 1u << i;
  }
  if (!ResetHistory::results(passed, failed, skipped, names[test], failedTests)) {
    results[ResetLog] = Fail; failureLatched = true; otaArmed = false; otaConfirmation.cancel();
    Terminal::result(names[ResetLog], Fail, "could not persist the reset checkpoint; OTA locked");
  }
  if (!Terminal::diagnosticsEnabled()) {
    uint32_t changed = (1u << test) | (results[ResetLog] == Fail ? 1u << ResetLog : 0);
    for (size_t i = 0; i < OperatorView::CheckCount; ++i) {
      const auto &check = OperatorView::Checks[i];
      if (!(check.mask & changed)) continue;
      uint8_t status = OperatorView::state(reinterpret_cast<const uint8_t *>(results), Count, check.mask);
      if (status && status != displayedChecks[i]) {
        displayedChecks[i] = status;
        Terminal::operatorText(OperatorView::result(check.name, status), status);
      }
    }
    if (test == OtaComplete && state == Fail)
      Terminal::operatorText(OperatorView::card("INSTALLATION STOPPED", "The software could not be installed. Contact support."), Fail);
  }

}
void summary() {
  if (!Terminal::diagnosticsEnabled()) {
    Terminal::operatorText(OperatorView::summary(reinterpret_cast<const uint8_t *>(results), Count,
      failureLatched, ResetHistory::healthy(), ResetHistory::uptimeMs()),
      failureLatched || !ResetHistory::healthy() ? Fail : otaEligible() ? Pass : NotTested);
    return;
  }
  unsigned passed = 0, failed = 0, skipped = 0;
  Terminal::section("SESSION REPORT");
  for (int i = 0; i < Count; ++i) {
    passed += results[i] == Pass; failed += results[i] == Fail;
    skipped += results[i] == NotTested;
    Terminal::result(names[i], results[i], "");
  }
  bool accepted = !failureLatched;
  for (int i = 0; i < Count; ++i)
    if (i != OtaStorage && results[i] != Pass) accepted = false;
  Terminal::row("CHECKS", String(passed) + " PASS   /   " + failed + " FAIL   /   " + skipped + " NOT TESTED");
  Terminal::row("UPTIME", Terminal::duration(ResetHistory::uptimeMs()));
  Terminal::row("MEMORY", String(ESP.getFreeHeap()) + " B heap   /   " + ESP.getFreePsram() + " B PSRAM free");
  Terminal::row("OTA INTERLOCK", failureLatched || !ResetHistory::healthy() ? "LOCKED UNTIL REBOOT" : otaEligible() ? "READY FOR PHYSICAL IO0 CONFIRMATION" : "WAITING FOR REQUIRED CHECKS");
  Terminal::verdict(failed || failureLatched ? "! FACTORY FAILED  /  OTA BLOCKED" : accepted ? "FACTORY CHECKS + OTA HANDOFF COMPLETE" : "FACTORY SESSION INCOMPLETE", failed || failureLatched ? Fail : accepted ? Pass : NotTested);
  ResetHistory::print();
}

uint8_t pattern(size_t offset, unsigned pass) {
  switch (pass) {
    case 0: return 0x00;
    case 1: return 0xFF;
    case 2: return (offset & 1) ? 0xAA : 0x55;
    default: return uint8_t((offset * 131u) ^ (offset >> 8) ^ (offset >> 16));
  }
}

// Stage 1 commits a marker, stage 2 reads it after a real restart. No NVS erase.
bool nvsTestAndResume() {
  Preferences p;
  if (!p.begin(Namespace, false)) {
    report(Nvs, Fail, "namespace open failed; no erase attempted"); return false;
  }
  uint8_t stage = p.getUChar("stage", 0);
  if (stage == 1) {
    bool ok = p.getUInt("magic", 0) == SessionMagic;
    report(NvsReboot, ok ? Pass : Fail, "read committed marker after restart");
    report(Nvs, ok ? Pass : Fail, "preceding boot wrote the test marker");
    if (!p.remove("stage") || !p.remove("magic"))
      report(Nvs, Fail, "marker cleanup failed");
  } else if (stage == 2) {
    size_t got = p.getBytes("results", results, sizeof(results));
    pendingOta = got == sizeof(results);
    expectedAddress = p.getUInt("target", 0);
    expectedId = p.getString("image", "");
    if (!pendingOta) report(OtaComplete, Fail, "invalid persisted OTA report");
    // Clear before running anything else: interrupted verification cannot loop.
    if (!p.remove("stage")) {
      pendingOta = false; report(OtaComplete, Fail, "cannot clear OTA pending marker");
    }
  } else {
    uint32_t value = esp_random();
    bool ok = p.putUInt("probe", value) == sizeof(value);
    p.end();
    ok = p.begin(Namespace, false) && ok;
    ok = ok && p.getUInt("probe", ~value) == value;
    ok = p.remove("probe") && ok;
    report(Nvs, ok ? Pass : Fail, "write, close, reopen, compare, remove");
    if (ok) {
      ok = p.putUInt("magic", SessionMagic) == sizeof(uint32_t) &&
           p.putUChar("stage", 1) == 1;
      p.end();
      if (ok && ResetHistory::plannedRestart(ResetJournal::Intent::NvsCheck)) {
        Terminal::operatorText(OperatorView::card("QUICK RESTART", "The device is checking its saved settings. It will restart once. Please keep the power connected."));
        Terminal::println("[i] Restarting once to verify NVS persistence...");
        Serial.flush(); pauseMs(200); ESP.restart();
      }
      report(NvsReboot, Fail, "could not commit NVS or reset-history restart marker");
      return false;
    }
  }
  p.end();
  nvs_stats_t stats = {};
  if (nvs_get_stats(nullptr, &stats) == ESP_OK)
    Terminal::printf("[i] NVS entries used=%u free=%u total=%u\n",
      unsigned(stats.used_entries), unsigned(stats.free_entries), unsigned(stats.total_entries));
  return true;
}

void testPsram() {
  if (!psramFound() || esp_psram_get_size() < MinimumPsramBytes) {
    report(Psram, Fail, "missing PSRAM or capacity below configured minimum"); return;
  }
  size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  size_t bytes = largest > PsramReserveBytes ? largest - PsramReserveBytes : 0;
  bytes &= ~size_t(4095);
  if (!bytes) { report(Psram, Fail, "no testable PSRAM block after reserve"); return; }
  auto *memory = static_cast<volatile uint8_t *>(heap_caps_malloc(bytes,
      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!memory) { report(Psram, Fail, "PSRAM allocation failed"); return; }
  bool ok = true;
  for (unsigned pass = 0; pass < 4 && ok; ++pass) {
    for (size_t base = 0; base < bytes; base += sizeof(io)) {
      for (size_t i = base; i < base + sizeof(io); ++i) memory[i] = pattern(i, pass);
      pauseMs(1);
    }
    for (size_t base = 0; base < bytes && ok; base += sizeof(io)) {
      for (size_t i = base; i < base + sizeof(io); ++i) {
        if (memory[i] != pattern(i, pass)) {
          Terminal::printf("[!] PSRAM mismatch offset=%u pass=%u\n", unsigned(i), pass);
          ok = false; break;
        }
      }
      pauseMs(1);
    }
  }
  heap_caps_free(const_cast<uint8_t *>(memory));
  report(Psram, ok ? Pass : Fail, String("tested bytes=") + bytes +
    ", four patterns; physical=" + esp_psram_get_size() + ", heap=" + ESP.getPsramSize());
}

void testSd() {
  sdMounted = SD_MMC.begin("/sdcard", true); // Vending's one-bit SD bus.
  if (!sdMounted || SD_MMC.cardType() == CARD_NONE) {
    report(Sd, Fail, "mount/card detection failed; no formatting"); return;
  }
  if (SD_MMC.exists(TestFile)) {
    report(Sd, Fail, "test filename already exists; remove it manually before retry"); return;
  }
  bool ok = true;
  uint32_t start = millis();
  for (unsigned pass = 0; pass < 4 && ok; ++pass) {
    File f = SD_MMC.open(TestFile, FILE_WRITE);
    ok = bool(f);
    for (size_t base = 0; base < SdTestBytes && ok; base += sizeof(io)) {
      size_t n = min(sizeof(io), SdTestBytes - base);
      for (size_t i = 0; i < n; ++i) io[i] = pattern(base + i, pass);
      ok = f.write(io, n) == n; pauseMs(1);
    }
    if (f) { f.flush(); f.close(); }
    f = SD_MMC.open(TestFile, FILE_READ);
    ok = bool(f) && f.size() == SdTestBytes && ok;
    for (size_t base = 0; base < SdTestBytes && ok; base += sizeof(io)) {
      size_t n = min(sizeof(io), SdTestBytes - base);
      ok = f.read(io, n) == n;
      for (size_t i = 0; i < n && ok; ++i) {
        ok = io[i] == pattern(base + i, pass);
        if (!ok) Terminal::printf("[!] SD mismatch offset=%u pass=%u\n", unsigned(base + i), pass);
      }
      pauseMs(1);
    }
    if (f) f.close();
    bool removed = SD_MMC.remove(TestFile);
    ok = removed && ok;
  }
  Terminal::printf("[i] SD capacity=%llu MB, elapsed=%lu ms\n",
    static_cast<unsigned long long>(SD_MMC.cardSize() / (1024 * 1024)),
    static_cast<unsigned long>(millis() - start));
  report(Sd, ok ? Pass : Fail, "four file patterns, close/reopen/readback/delete");
  SD_MMC.end(); sdMounted = false;
}

bool stableLevel(int level, uint32_t timeout) {
  uint32_t start = millis(), stableSince = millis();
  while (millis() - start < timeout) {
    if (digitalRead(ButtonPin) != level) stableSince = millis();
    else if (millis() - stableSince >= 50) return true;
    pauseMs(10);
  }
  return false;
}
void testButton() {
  pinMode(ButtonPin, INPUT_PULLUP);
  Terminal::operatorText("\n  Button check: release the button marked IO0.\n");
  Terminal::println("[i] IO0: release the button, then PRESS and RELEASE when prompted.");
  bool ok = stableLevel(HIGH, ButtonTimeoutMs);
  if (ok) {
    Terminal::operatorText(OperatorView::card("YOUR TURN", "Press the IO0 button now, then release it. You have 30 seconds."));
    ok = stableLevel(LOW, ButtonTimeoutMs);
  }
  if (ok) {
    Terminal::operatorText("  Button pressed. Please release it.\n");
    ok = stableLevel(HIGH, ButtonTimeoutMs);
  }
  report(Button, ok ? Pass : Fail, ok ? "released -> pressed -> released, debounced" : "transition timed out");
}

// Shared library stack with Vending network.cpp; deliberately no app globals.
bool beginHttp(HTTPClient &http, WiFiClient &plain, WiFiClientSecure &tls, const char *url) {
  http.setConnectTimeout(NetworkTimeoutMs);
  http.setTimeout(NetworkTimeoutMs);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  http.useHTTP10(true); // Known Content-Length, no chunked firmware transfers.
  if (String(url).startsWith("https://")) {
#if !FACTORY_OTA_VERIFY_TLS
    tls.setInsecure();
    tls.setTimeout(60);
    tls.setHandshakeTimeout(15);
    return http.begin(tls, url);
#else
    if (!strlen(FACTORY_ROOT_CA)) return false;
    // Certificate validity needs a real clock. No insecure TLS fallback.
    if (time(nullptr) < 1704067200) {
      configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");
      uint32_t start = millis();
      while (time(nullptr) < 1704067200 && millis() - start < NetworkTimeoutMs) pauseMs(100);
      if (time(nullptr) < 1704067200) return false;
    }
    tls.setCACert(FACTORY_ROOT_CA);
    tls.setHandshakeTimeout(NetworkTimeoutMs / 1000);
    return http.begin(tls, url);
#endif
  }
  return String(url).startsWith("http://") && http.begin(plain, url);
}

bool readMetadata(FactoryPolicy::Metadata &metadata) {
  WiFiClient plain; WiFiClientSecure tls; HTTPClient http;
  if (!beginHttp(http, plain, tls, versionUrl.c_str())) return false;
  int code = http.GET(), size = http.getSize();
  if (code != 200 || size <= 0 || size > 16384) { http.end(); return false; }
  String body; body.reserve(size);
  auto *stream = http.getStreamPtr();
  uint32_t started = millis();
  while (body.length() < size_t(size) && millis() - started < NetworkTimeoutMs) {
    if (stream->available()) {
      int c = stream->read();
      if (c < 0) break;
      body += char(c);
    } else {
      if (!stream->connected()) break;
      pauseMs(10);
    }
  }
  bool ok = body.length() == size_t(size) && FactoryPolicy::parseMetadata(body.c_str(), metadata);
  http.end();
  return ok;
}

bool wifiConnected() {
  return WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0,0,0,0);
}
bool connectWifi(const char *ssid, const char *password) {
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false, false); // Keep NVS and the driver; replace only this connection.
  pauseMs(100);
  WiFi.begin(ssid, password);
  uint32_t start = millis();
  while (!wifiConnected() && millis() - start < NetworkTimeoutMs) pauseMs(100);
  bool connected = wifiConnected();
  if (connected) WiFi.setAutoReconnect(true);
  return connected;
}
bool askForWifi() {
  WifiEntry::Input input;
  command = "";
  Terminal::operatorText(OperatorView::wifiNamePrompt());
  ResetHistory::phase("waiting for Wi-Fi name");
  uint32_t lastInput = millis();
  for (;;) {
    if (millis() - lastInput >= WifiEntryIdleTimeoutMs) {
      input.clear();
      Terminal::operatorText(OperatorView::card("WI-FI SETUP PAUSED", "No entry was received in time. Wi-Fi is not connected. Type wifi later to enter the network details."), Fail);
      return false;
    }
    for (unsigned n = 0; n < 64 && Serial.available(); ++n) {
      int byte = Serial.read();
      if (byte < 0) break;
      lastInput = millis();
      auto event = input.feed(static_cast<uint8_t>(byte));
      if (event == WifiEntry::Event::NeedPassword) {
        Terminal::operatorText(OperatorView::wifiPasswordPrompt());
        ResetHistory::phase("waiting for Wi-Fi password");
      } else if (event == WifiEntry::Event::InvalidName) {
        Terminal::operatorText(OperatorView::card("CHECK THE NETWORK NAME", "The network name is missing or too long. Enter the Wi-Fi name again, then send it."));
      } else if (event == WifiEntry::Event::InvalidPassword) {
        Terminal::operatorText(OperatorView::card("CHECK THE PASSWORD", "Enter the password again. Use 8 to 63 characters, or send an empty line for an open network."));
      } else if (event == WifiEntry::Event::Cancelled) {
        Terminal::operatorText(OperatorView::card("WI-FI SETUP CANCELLED", "No connection was made. You can still view the device results. Software installation stays blocked."));
        return false;
      } else if (event == WifiEntry::Event::Ready) {
        Terminal::operatorText(OperatorView::card("CONNECTING TO WI-FI", "Password received. Please wait while the device connects."));
        ResetHistory::phase("connecting to entered Wi-Fi");
        bool connected = connectWifi(input.name(), input.password());
        input.clear(); // Erase all input buffers after the driver has consumed the credentials.
        if (connected) return true;
        input.reset();
        lastInput = millis();
        Terminal::operatorText(OperatorView::wifiNamePrompt(true));
        ResetHistory::phase("waiting for Wi-Fi name");
      }
    }
    pauseMs(10); // The independent reset-journal task continues while input is pending.
  }
}
void testNetwork(bool askFirst = false) {
  otaArmed = false; otaConfirmation.cancel();
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  int found = WiFi.scanNetworks(false, false, false, 300);
  bool benchSeen = false;
  for (int i = 0; i < found; ++i) if (WiFi.SSID(i) == FACTORY_WIFI_SSID) benchSeen = true;
  report(Scan, found >= 0 ? Pass : Fail, String("networks=") + found + ", bench AP seen=" + benchSeen);
  WiFi.scanDelete();
  if (askFirst) {
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false, false);
    pauseMs(100);
  }
  bool connected = !askFirst && wifiConnected();
  if (!connected && !askFirst && strlen(FACTORY_WIFI_SSID)) {
    Terminal::operatorText("\n  Connecting to the configured Wi-Fi network...\n");
    connected = connectWifi(FACTORY_WIFI_SSID, FACTORY_WIFI_PASSWORD);
  }
  // Credential entry is part of this still-pending check. Do not clear any
  // latched hardware/test failure when an operator corrects the network details.
  if (!connected) connected = askForWifi();
  report(Wifi, connected ? Pass : Fail, connected ? WiFi.localIP().toString() +
    ", RSSI=" + WiFi.RSSI() : "operator cancelled Wi-Fi setup or input timed out");
  if (!connected) {
    report(Endpoint, NotTested, "requires connected Wi-Fi"); return;
  }
  Terminal::operatorText(OperatorView::wifiConnected(WiFi.localIP().toString().c_str()), Pass);
  bool ok = readMetadata(latestMetadata);
  report(Endpoint, ok ? Pass : Fail, ok ? String("Vending metadata complete; latest=") +
    latestMetadata.version.c_str() : "Vending version response incomplete/invalid/unreachable");
}

const esp_partition_t *otaTarget() {
  const auto *running = esp_ota_get_running_partition();
  const auto *boot = esp_ota_get_boot_partition();
  const auto *target = esp_ota_get_next_update_partition(nullptr);
  // Never overwrite a selected-but-not-yet-booted update.
  if (!running || !boot || !target || boot->address != running->address ||
      target->address == running->address) return nullptr;
  return target;
}
void testOtaReady() {
  const auto *p = otaTarget();
  report(OtaReady, p && p->size >= ESP.getSketchSize() ? Pass : Fail,
    p ? String("inactive slot=") + p->label + ", bytes=" + p->size : "no safe inactive OTA slot");
}

void testOtaStorage() {
  otaArmed = false;
  const auto *p = otaTarget();
  if (!p) { report(OtaStorage, Fail, "no safe inactive slot"); return; }
  Terminal::printf("[i] Erasing/writing entire inactive %s; its old image will be lost.\n", p->label);
  bool ok = true;
  // Alternating and address-derived patterns exercise every byte sector by sector.
  for (unsigned pass = 2; pass < 4 && ok; ++pass) {
    for (size_t base = 0; base < p->size && ok; base += sizeof(io)) {
      for (size_t i = 0; i < sizeof(io); ++i) io[i] = pattern(base + i, pass);
      ok = esp_partition_erase_range(p, base, sizeof(io)) == ESP_OK &&
        esp_partition_write(p, base, io, sizeof(io)) == ESP_OK &&
        esp_partition_read(p, base, readback, sizeof(readback)) == ESP_OK &&
        memcmp(io, readback, sizeof(io)) == 0;
      if (!ok) Terminal::printf("[!] OTA flash mismatch/error at offset=%u\n", unsigned(base));
      pauseMs(1);
    }
  }
  // Leave a deliberately nonbootable slot; a later complete OTA replaces it.
  bool erased = esp_partition_erase_range(p, 0, sizeof(io)) == ESP_OK;
  report(OtaStorage, ok && erased ? Pass : Fail, "entire inactive slot, two patterns; boot selection unchanged");
}

bool saveOtaMarker(uint32_t address) {
  Preferences p;
  if (!p.begin(Namespace, false)) return false;
  bool ok = p.putBytes("results", results, sizeof(results)) == sizeof(results) &&
    p.putUInt("target", address) == sizeof(address) &&
    p.putString("image", latestMetadata.version.c_str()) == latestMetadata.version.size() &&
    p.putUChar("stage", 2) == 1;
  p.end(); return ok;
}
void clearOtaMarker() {
  Preferences p;
  if (p.begin(Namespace, false)) { p.remove("stage"); p.end(); }
}

// Merge every advertised digest. Malformed/conflicting/unsupported values block OTA.
bool mergeBase64Digest(std::string &dest, String value, size_t bytes) {
  value.trim();
  uint8_t decoded[64] = {}; size_t n = 0;
  if (mbedtls_base64_decode(decoded, sizeof(decoded), &n,
      reinterpret_cast<const unsigned char *>(value.c_str()), value.length()) != 0 || n != bytes) return false;
  char hex[129] = {};
  for (size_t i = 0; i < n; ++i) snprintf(hex + i * 2, 3, "%02x", decoded[i]);
  return FactoryPolicy::mergeDigest(dest, hex, bytes * 2);
}
bool mergeDigestHeader(String text, FactoryPolicy::Metadata &m) {
  int start = 0;
  while (start < int(text.length())) {
    int end = text.indexOf(',', start); if (end < 0) end = text.length();
    String part = text.substring(start, end); part.trim();
    int equal = part.indexOf('='); if (equal < 0) return false;
    String key = part.substring(0, equal); key.trim(); key.toLowerCase();
    String value = part.substring(equal + 1); value.trim();
    if ((value.startsWith(":") && value.endsWith(":")) ||
        (value.startsWith("\"") && value.endsWith("\""))) value = value.substring(1, value.length() - 1);
    if (key == "sha-256" || key == "sha256") {
      if (!mergeBase64Digest(m.sha256, value, 32)) return false;
    } else if (key == "md5") {
      if (!mergeBase64Digest(m.md5, value, 16)) return false;
    } else return false;
    start = end + 1;
  }
  return true;
}
void completeOta() {
  otaArmed = false; otaConfirmation.cancel();
  if (!otaEligible()) {
    Terminal::operatorText(OperatorView::card("INSTALLATION NOT AVAILABLE", "A check needs attention. See the report before trying again."), Fail); return;
  }
  Terminal::operatorText(OperatorView::card("INSTALLING SOFTWARE", "Keep the power connected. Please wait until the device restarts."));
  // Refresh at the operator's press so the current advertised version is used.
  if (!readMetadata(latestMetadata)) {
    report(OtaComplete, Fail, "could not refresh complete Vending version metadata"); return;
  }
  const auto *target = otaTarget();
  if (!target || WiFi.status() != WL_CONNECTED) {
    report(OtaComplete, Fail, "requires safe inactive slot and connected Wi-Fi"); return;
  }
  WiFiClient plain; WiFiClientSecure tls; HTTPClient http;
  if (!beginHttp(http, plain, tls, firmwareUrl.c_str())) {
    report(OtaComplete, Fail, "URL/TLS configuration invalid"); return;
  }
  const char *headers[] = {"X-SHA256", "X-Checksum-SHA256", "X-Firmware-SHA256",
    "X-MD5", "Content-MD5", "Digest", "Content-Digest", "Content-Encoding", "Transfer-Encoding"};
  http.collectHeaders(headers, sizeof(headers) / sizeof(headers[0]));
  int code = http.GET();
  int size = http.getSize();
  auto metadata = latestMetadata;
  bool valid = code == 200 && size > 0 && size_t(size) <= target->size &&
    (!metadata.size || metadata.size == size_t(size)) &&
    (!http.hasHeader("Content-Encoding") || http.header("Content-Encoding") == "identity") &&
    (!http.hasHeader("Transfer-Encoding") || http.header("Transfer-Encoding") == "identity");
  for (int i = 0; i < 3 && valid; ++i)
    if (http.hasHeader(headers[i])) valid = FactoryPolicy::mergeDigest(metadata.sha256, http.header(headers[i]).c_str(), 64);
  if (valid && http.hasHeader("X-MD5")) valid = FactoryPolicy::mergeDigest(metadata.md5, http.header("X-MD5").c_str(), 32);
  if (valid && http.hasHeader("Content-MD5")) valid = mergeBase64Digest(metadata.md5, http.header("Content-MD5"), 16);
  if (valid && http.hasHeader("Digest")) valid = mergeDigestHeader(http.header("Digest"), metadata);
  if (valid && http.hasHeader("Content-Digest")) valid = mergeDigestHeader(http.header("Content-Digest"), metadata);
  if (valid && strlen(FACTORY_OTA_SHA256)) valid = FactoryPolicy::mergeDigest(metadata.sha256, FACTORY_OTA_SHA256, 64);
  if (!valid) {
    http.end(); report(OtaComplete, Fail, "HTTP/size/encoding/digest metadata invalid or conflicting; no flash writes"); return;
  }
  Terminal::printf("[i] Latest Vending %s, bytes=%d, target=%s\n", metadata.version.c_str(), size, target->label);
  Terminal::printf("[i] Advertised SHA256=%s MD5=%s\n", metadata.sha256.empty() ? "absent" : "present", metadata.md5.empty() ? "absent" : "present");
  if (!Update.begin(size, U_FLASH)) {
    http.end(); report(OtaComplete, Fail, "Update.begin failed"); return;
  }
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  bool ok = mbedtls_sha256_starts_ret(&sha, 0) == 0;
  MD5Builder md5; md5.begin();
  auto *stream = http.getStreamPtr();
  size_t received = 0;
  uint32_t progress = millis(), started = millis();
  while (ok && received < size_t(size)) {
    if (millis() - progress > NetworkTimeoutMs || millis() - started > 300000) { ok = false; break; }
    int available = stream->available();
    if (available > 0) {
      size_t n = min(sizeof(io), min(size_t(available), size_t(size) - received));
      int got = stream->read(io, n);
      if (got <= 0) { ok = false; break; }
      md5.add(io, got);
      ok = mbedtls_sha256_update_ret(&sha, io, got) == 0 && Update.write(io, got) == size_t(got);
      received += got; progress = millis();
    } else if (!stream->connected()) { ok = false; break; }
    pauseMs(1);
  }
  uint8_t digest[32] = {}; char hex[65] = {};
  ok = mbedtls_sha256_finish_ret(&sha, digest) == 0 && ok;
  mbedtls_sha256_free(&sha);
  for (unsigned i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
  md5.calculate();
  ok = ok && FactoryPolicy::complete(received, size_t(size), metadata.size) &&
    (metadata.sha256.empty() || metadata.sha256 == hex) &&
    (metadata.md5.empty() || metadata.md5 == md5.toString().c_str());
  http.end();
  Terminal::printf("[i] Download received=%u expected=%d; SHA256=%s\n", unsigned(received), size, hex);
  if (!ok || !otaEligible() || !saveOtaMarker(target->address) ||
      !ResetHistory::plannedRestart(ResetJournal::Intent::OtaHandoff)) {
    Update.abort(); clearOtaMarker(); ResetHistory::cancelRestart();
    report(OtaComplete, Fail, "transfer/hash/write/prerequisite/session failure; boot unchanged"); return;
  }
  if (metadata.sha256.empty() && metadata.md5.empty())
    Terminal::println("[i] No external hash supplied; calculated SHA256 is informational. ESP image validation remains required.");
  // Update.end validates the complete ESP image and selects the boot partition.
  if (!Update.end() || !Update.isFinished()) {
    clearOtaMarker(); ResetHistory::cancelRestart(); report(OtaComplete, Fail, "ESP image validation/finalization failed"); return;
  }
  report(OtaComplete, Pass, "complete file, available digests and ESP image verified; Vending selected for boot");
  summary();
  Terminal::println("[i] Restarting into Vending. Factory checker ends here; production boot is not yet verified.");
  Serial.flush(); pauseMs(200); ESP.restart();
}

void showUpdateChoice() {
  // Whenever YES is offered, the physical listener must actually be active.
  // Skip stays cancelled until the operator explicitly asks with install.
  if (!otaSkipped && otaEligible() && !otaArmed) {
    otaConfirmation.arm(true, digitalRead(ButtonPin) == LOW, millis());
    otaArmed = otaConfirmation.active();
  }
  Terminal::operatorText(OperatorView::updateChoice(reinterpret_cast<const uint8_t *>(results), Count,
    failureLatched, ResetHistory::healthy(), otaSkipped), otaSkipped ? NotTested : otaEligible() ? Pass : Fail);
}
void armOta() {
  otaSkipped = false;
  bool eligible = otaEligible();
  otaConfirmation.arm(eligible, digitalRead(ButtonPin) == LOW, millis());
  otaArmed = otaConfirmation.active();
  showUpdateChoice();
  ResetHistory::phase(otaArmed ? "waiting for OTA confirmation" : "idle / OTA locked");
}
void skipOta() {
  otaConfirmation.cancel(); otaArmed = false; otaSkipped = true;
  ResetHistory::phase("software update skipped");
  showUpdateChoice();
}
void pollOtaButton() {
  if (!otaArmed) return;
  bool eligible = otaEligible();
  bool accepted = otaConfirmation.poll(eligible, digitalRead(ButtonPin) == LOW, millis());
  otaArmed = otaConfirmation.active();
  if (!eligible) { showUpdateChoice(); return; }
  if (accepted) completeOta();
}

void verifyOtaBoot() {
  report(OtaComplete, Fail, "factory checker booted again after Vending handoff; production boot not verified");
  clearOtaMarker();
}

void suite() {
  otaArmed = false; otaSkipped = false; otaConfirmation.cancel();
  for (auto &status : displayedChecks) status = 0;
  Terminal::operatorText("\n  Checking the device. Please wait...\n\n");
  Terminal::section("AUTOMATIC HARDWARE CHECKS");
  ResetHistory::phase("PSRAM pattern test"); testPsram();
  ResetHistory::phase("SD file patterns"); testSd();
  ResetHistory::phase("waiting for IO0 test"); testButton();
  ResetHistory::phase("Wi-Fi + metadata test"); testNetwork();
  ResetHistory::phase("OTA readiness"); testOtaReady();
  ResetHistory::phase("session report"); summary();
  armOta();
  ResetHistory::phase(otaArmed ? "waiting for OTA confirmation" : "idle / OTA locked");
}
void help() {
  if (!Terminal::diagnosticsEnabled()) { Terminal::operatorText(OperatorView::help()); return; }
  Terminal::section("OPERATOR CONSOLE");
  Terminal::row("report / history", "Current checks / last 10 boots");
  Terminal::row("run / storage / ota", "Retest / destructive slot test / arm IO0 confirmation");
  Terminal::row("color on / color off", "ANSI colors / plain ASCII for simple serial monitors");
  Terminal::row("help", "Show this command card");
  Terminal::println("[i] storage overwrites the inactive OTA slot. ota asks for physical IO0 confirmation after every prerequisite passes.");
  Terminal::println("[i] A failure locks OTA until reboot. No NVS erase, SD format or production settings writes.");
}
void showDetails() {
  bool previous = Terminal::diagnosticsEnabled();
  Terminal::diagnostics(true);
  Terminal::section("SUPPORT DETAILS");
  for (unsigned i = 0; i < Count; ++i) Terminal::result(names[i], results[i], lastDetails[i]);
  Terminal::row("UPTIME", Terminal::duration(ResetHistory::uptimeMs()));
  Terminal::row("FREE HEAP", String(ESP.getFreeHeap()));
  Terminal::row("FREE PSRAM", String(ESP.getFreePsram()));
  Terminal::row("VERSION URL", versionUrl);
  Terminal::row("FIRMWARE URL", firmwareUrl);
  ResetHistory::print();
  Terminal::diagnostics(previous);
}

void worker(void *) {
  pauseMs(1500);
  report(ResetLog, ResetHistory::healthy() ? Pass : Fail,
    ResetHistory::healthy() ? "10-boot NVS journal verified; 60 s checkpoints + 1 s warm heartbeat" : "reset history unavailable; OTA locked");
  loadVendingOtaConfig();
  Terminal::operatorText("  Checking saved settings. Please wait...\n");
  nvsTestAndResume();
  ResetHistory::print();
  if (pendingOta) { verifyOtaBoot(); summary(); armOta(); }
  else suite();
  Terminal::operatorText("\n  Type report for results, history for restarts, or help.\n");
  for (;;) {
    while (Serial.available()) {
      char c = Serial.read();
      if (c == '\r' || c == '\n') {
        command.trim();
        command.toLowerCase();
        if (command == "report") { summary(); showUpdateChoice(); }
        else if (command == "history") ResetHistory::print();
        else if (command == "color on") { Terminal::colors(true); summary(); }
        else if (command == "color off") { Terminal::colors(false); summary(); }
        else if (command == "run") suite();
        else if (command == "wifi") { testNetwork(true); summary(); armOta(); }
        else if (command == "storage") {
          if (Terminal::diagnosticsEnabled()) { testOtaStorage(); summary(); }
          else Terminal::operatorText(OperatorView::card("SUPPORT COMMAND", "This check is for service staff. Contact support for help."));
        }
        else if (command == "ota" || command == "install") armOta();
        else if (command == "skip" || command == "no" || command == "n") skipOta();
        else if (command == "details") showDetails();
        else if (command == "details on") { Terminal::diagnostics(true); showDetails(); }
        else if (command == "details off") { Terminal::diagnostics(false); summary(); }
        else if (command.length()) help();
        command = "";
      } else if (command.length() < 40) command += c;
    }
    if (!ResetHistory::healthy() && results[ResetLog] != Fail) {
      report(ResetLog, Fail, "background checkpoint failed; OTA locked");
      showUpdateChoice();
    }
    pollOtaButton();
    pauseMs(20);
  }
}
} // namespace

void setup() {
  Serial.begin(115200);
  Terminal::begin();
  Terminal::banner(FACTORY_IMAGE_ID);
  ResetHistory::begin(static_cast<uint32_t>(esp_reset_reason()), FACTORY_IMAGE_ID, names, Count);
  ResetHistory::results(0, 0, Count, "startup");
  if (xTaskCreate(worker, "factory-check", 12288, nullptr, 1, nullptr) != pdPASS) {
    ResetHistory::results(0, 1, Count - 1, "factory task allocation failed");
    Terminal::operatorText(OperatorView::card("CHECKS COULD NOT START", "Switch the power off and contact support."), Fail);
    Terminal::println("[!] FAIL | RTOS | factory task allocation failed");
  }
}
void loop() { vTaskDelay(pdMS_TO_TICKS(1000)); }
