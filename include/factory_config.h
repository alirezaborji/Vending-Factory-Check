#pragma once
#include <stddef.h>
#include <stdint.h>
// Copy factory_local.h.example to factory_local.h for private bench settings.
#if __has_include("factory_local.h")
#include "factory_local.h"
#endif
#ifndef FACTORY_TERMINAL_COLOR
#define FACTORY_TERMINAL_COLOR 0
#endif
#ifndef FACTORY_WIFI_SSID
#define FACTORY_WIFI_SSID ""
#endif
#ifndef FACTORY_WIFI_PASSWORD
#define FACTORY_WIFI_PASSWORD ""
#endif
#ifndef FACTORY_PROBE_URL
#define FACTORY_PROBE_URL ""
#endif
#ifndef FACTORY_OTA_URL
#define FACTORY_OTA_URL "https://charm-arad.ir/wp-content/testOTA.bin"
#endif
#ifndef FACTORY_OTA_SHA256
#define FACTORY_OTA_SHA256 ""
#endif
#ifndef FACTORY_VERSION_URL
#define FACTORY_VERSION_URL "https://charm-arad.ir/wp-content/versionOTA.md"
#endif
#ifndef FACTORY_OTA_VERIFY_TLS
// Exact current Vending USE_CA_CERT=0 / createSecureClient() behavior.
#define FACTORY_OTA_VERIFY_TLS 0
#endif
#ifndef FACTORY_ROOT_CA
#define FACTORY_ROOT_CA ""
#endif
// Matches Vending endpoints/TLS policy; no application sources are imported.
constexpr uint32_t NetworkTimeoutMs = 15000;
constexpr uint32_t WifiEntryIdleTimeoutMs = 180000;
constexpr uint32_t ButtonTimeoutMs = 30000;
constexpr size_t MinimumPsramBytes = 4 * 1024 * 1024;
constexpr size_t PsramReserveBytes = 256 * 1024;
constexpr size_t SdTestBytes = 256 * 1024;
constexpr int ButtonPin = 0;
constexpr char ProbeReply[] = "factory-ok";
