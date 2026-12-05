# Vending Factory Check

Standalone ESP32-CAM PlatformIO project: 4 MB flash, PSRAM, one-bit SD_MMC,
and an active-low IO0 button. Build/upload only from this directory. The Vending application is not compiled or modified. No camera initialization; check that
IO0 is actually wired to the button and release it during reset.

This is the canonical repository for the factory checker. It can be cloned and
built by itself, or used as the pinned submodule at
`Vending_PlatformIO/examples/10-factory-check-standalone`.

```bash
git clone git@github.com:alirezaborji/Vending-Factory-Check.git
cd Vending-Factory-Check
cp include/factory_local.h.example include/factory_local.h
# Set the local Wi-Fi password, then build.
pio run -e factory-a
```

`main` is the stable branch; `develop` is the integration branch. Feature PRs go
into `develop`, then a release PR promotes `develop` to `main`. See
[CONTRIBUTING.md](CONTRIBUTING.md) for the workflow and Vending submodule updates.
GitHub Actions runs host tests and both firmware builds without Wi-Fi secrets.

## Persistent reset flight recorder

The last **10 boots** are retained in a dedicated `factoryreset` NVS namespace,
independent of the temporary `factorycheck` self-test markers. The newest entry
appears first at startup and in `report` / `history`. Older entries are evicted
only when an eleventh boot is recorded. History survives normal firmware reboots
and power cycles while NVS is preserved; erasing/repartitioning/replacing NVS can
remove it. Two CRC-checked snapshot keys alternate on each write, with readback
verification. A torn/corrupt copy falls back to the other valid copy. If neither
existing copy is valid, the firmware leaves the data intact and locks OTA.

Each entry stores its boot number, hardware-reported startup reason, last known
uptime, pass/fail/not-tested totals, failed check names, image ID, last phase, and
how that session ended. Brownout, power glitch, panic and watchdog resets are
labelled separately. The next boot closes the preceding entry with the newly
observed reset reason. Intentional software restarts for the NVS self-test and
OTA handoff are labelled explicitly; they also count toward the 10 entries.

A small independent FreeRTOS task maintains a CRC-checked retained-RAM heartbeat
once per second and checkpoints NVS once per minute, including while the test
worker waits on IO0 or network operations. Test results and planned restarts also
checkpoint immediately. Failed journal writes latch a health failure and block
OTA; no background flash writes are started after preparing an OTA restart.

**Uptime is a lower bound, not an exact reset time.** Following cold power loss,
brownout or power glitch, the last minute of uncheckpointed progress can be lost.
A same-image warm reset may recover the more recent one-second RTC heartbeat if
its CRC and boot identity match. Invalid/stale RTC data is ignored. Hardware can
report a complete voltage collapse as `POWER ON`; the firmware cannot claim a
brownout diagnosis or measure the power-off duration from that alone. There is
no wall-clock timestamp requirement or dependency on internet time. Uptime uses
64 bits, so it remains correct beyond the 32-bit `millis()` rollover.

## Operator terminal

The default screen is for an operator. It uses a compact 62-column ASCII layout
that works in ordinary serial monitors, without ANSI escapes or Unicode borders.
It shows six plain-language checks: Saved settings, Memory, SD card, Button,
Wi-Fi, and Software update. A result is OK, CHECK, or WAIT. A missed or failed
check includes a practical next action in the final report.

The final verdict separates **CHECKS PASSED / ready to install** from
**INSTALLATION COMPLETE**. The requested software update is not counted as a
failed or unfinished hardware check while awaiting the operator's confirmation.
All existing prerequisites and the sticky failure lock still control the updater.
A fresh physical IO0 press/release is still required; typing `install` only arms it.

Button instructions and the single planned settings-check restart are explained
in plain language. The restart table uses descriptions such as Low supply voltage,
Device stopped responding, and Automatic check restart. Detailed byte counts,
image IDs, raw reset names, phase strings, network addresses and update URLs are
not included in the normal operator screen. The NVS journal still stores that
information for service diagnosis. History appears once after the settings check,
then remains available through `history`, without repeating the full table after
every report.

Operator commands: `report`, `history`, `run`, `install`, `skip`, `help`.
Service commands: `details` prints the last check details and technical history;
`details on` enables live diagnostic messages, and `details off` restores the
operator screen. The destructive `storage` check requires service mode. Optional
`color on` / `color off` are supported, but colors are off by default. Even with
colors enabled, the application uses only ASCII characters. Boot ROM messages
printed before the application starts are controlled by the chip, not this UI.

A [sample operator transcript](docs/operator-preview.txt) is generated by the same
presentation code used in the firmware. It is labelled sample data and is not a
claim about a device test result.

## Final software update choice

Every completed check run ends with a visible software-update section. When all
required checks pass, it asks **RUN THE SOFTWARE UPDATE?**:

- **YES:** make a fresh press and release of IO0 after the question appears.
- **NO:** type `skip` and send it (`no` and `n` are aliases).

The first IO0 press in the button test is not update acceptance. A held button
or bouncing contact cannot confirm the update. Skip cancels the button listener;
the checker keeps running and recording restart history. Type `install` later
to ask again. `report` reprints the current final choice. Commands ignore case.

If a check failed, the final section instead says **SOFTWARE UPDATE IS BLOCKED**
and lists the checks needing attention. A missing check, a failed journal, a
prior latched failure or a failure while waiting prevents installation. IO0 does
not override this. No update starts automatically, including after a reset.

Acceptance calls the existing Vending downloader: it refreshes the version
metadata, checks the complete declared file length and available hashes,
validates the image, and only then selects it for boot. Actual production OTA
still requires an operator's physical confirmation; host tests do not claim a
successful device-to-server update or production boot.

## Operator flow

1. Boot: NVS write/reopen/read/delete, then one deliberate restart to verify persistence.
2. PSRAM: four patterns through an explicitly allocated external-memory region;
   report physical capacity, heap capacity and actual tested bytes.
3. SD: four 256 KB file pattern passes with flush/close/reopen/readback/delete.
   Existing test file is a failure; no formatting or production-file access.
4. IO0: release, press, release with 50 ms debounce and 30 s per-phase timeouts.
5. Wi-Fi: scan, connect to RobotMarket2, obtain an IP and read/validate the complete
   Vending version document. The supplied password is in gitignored
   `include/factory_local.h`; it is not printed in terminal.
6. Check the inactive OTA slot and print the terminal summary.
7. **Only if all ten prerequisites PASS**, the terminal asks whether to install
   the latest Vending firmware. Release IO0, then make a **new press and release**
   to confirm. An earlier button-test press or a held-low input cannot confirm OTA.
8. Refresh Vending's version document, download its configured binary, require the
   exact Content-Length, verify every supported advertised digest, validate the
   ESP image, select it for boot and restart into Vending.

Operator reports use OK, CHECK and WAIT with a clear final instruction. One FreeRTOS
worker owns tests, serial commands and the final button state machine. An independent
RTOS task maintains the reset journal; waits yield to RTOS.
There is no web report, MQTT, database, permanent report file or application task.

**A failure latches the OTA lock until reboot.** Retesting does not silently clear
it. Missing checks also block OTA. The terminal `ota` command only rearms the
physical confirmation; it cannot bypass the same prerequisite checks. The
prerequisites are NVS read/write, NVS reboot persistence, healthy reset journal, SD, PSRAM, IO0, Wi-Fi
scan, Wi-Fi/DHCP, valid version endpoint response and OTA readiness. The optional
raw slot test is not required, but if attempted and failed it also locks OTA.

## Exact Vending OTA configuration

Defaults copied from Vending `include/const.h`:

- Primary and secondary: `https://charm-arad.ir/`.
- Version path: `wp-content/versionOTA.md`.
- Firmware path: `wp-content/testOTA.bin`.
- TLS: current `USE_CA_CERT=0`; Vending `createSecureClient()` uses `setInsecure()`.
  The example uses this same policy and prints it. This does not authenticate the server.

Like Vending's `loadFactorySettings()`, the example reads existing `factory`
namespace `otaPrimary`, `otaVersion` and `otaBin` overrides **read-only**. It never
saves production settings. Vending's current downloader uses the primary endpoint;
this example likewise does not invent secondary failover or manifest URLs.
The configured version/firmware URLs are printed at startup.

`Code Version: v15.2.94` is an example of the supported live version-document
format. `Exception[...]` lines are not hashes or firmware targets. This factory
installer installs the version currently advertised by that endpoint: its own
`factory-a` identity is not compared as though it were a production version.
It does not implement the application's operational exception/access logic.

The latest update **replaces the factory checker with the Vending application**.
After restart Vending owns serial output. Factory output proves download,
integrity checks, image validation and boot selection; it does not claim a
successful production boot or rollback test. If the factory image runs again
with a pending handoff marker, it reports a failed/unverified handoff and blocks
another update. No main-project changes are needed for this handoff.

## File completion and hashes

- Version documents must be complete, at most 16 KB, HTTP 200, with valid
  `Code Version` syntax. Malformed recognized metadata fails closed.
- Firmware must be HTTP 200, have positive Content-Length and fit the inactive
  partition. Read/write bytes must exactly match Content-Length; a metadata size,
  if supplied, must agree. Encoded/chunked transfers and redirects are rejected.
- Optional version-document fields: `SHA256` / `SHA-256` / `Firmware SHA256`,
  `MD5` / `Firmware MD5`, `Size` / `Firmware Size` / `Content-Length`.
- Optional firmware response headers: hexadecimal `X-SHA256`, `X-Checksum-SHA256`,
  `X-Firmware-SHA256`, `X-MD5`; Base64 `Content-MD5`; `Digest` or `Content-Digest`
  with `sha-256` or `md5`. Conflicting, malformed or unsupported advertised digest
  values block installation. ETag is not assumed to be a firmware hash.
- Optional `FACTORY_OTA_SHA256` pins a known digest in the private header.
- SHA-256 is always computed and printed. If no external hash is supplied, this
  is clearly reported as informational, not a verified published checksum.
- Available SHA-256/MD5 values must match **before** `Update.end()` can select the
  image for boot. A truncated response, timeout, write failure or hash mismatch
  calls `Update.abort()`. ESP image validation/finalization must also succeed.
- The ESP32 Update/OTA library checks the image before selecting the boot slot;
  this includes the format's image checksum/appended hash where present.

The live endpoint inspected on 2026-11-26 advertised v15.2.94 and firmware length
1,858,016 bytes; neither the version document nor firmware HEAD response supplied
an external hash. These are observations, not pinned release settings: GET
headers and version metadata are checked again on every update.

## Build, upload and terminal

Private Wi-Fi settings are local and are not included in this repository. Copy
`include/factory_local.h.example` to `include/factory_local.h` and set the password.
This example has its own platformio.ini, partition table, dependencies and .pio.
It pins pioarduino 55.03.311 (Arduino-ESP32 3.3.11), the toolchain used for the
validated factory image, instead of following a moving stable URL. It uses the
same Arduino/ESP32 library stack as Vending without importing its database, globals
or application tasks.

```bash
cd Vending-Factory-Check
pio run -e factory-a
pio run -e factory-a -t upload --upload-port /dev/ttyUSB0
pio device monitor -p /dev/ttyUSB0 -b 115200
```

If the global PlatformIO directory is read-only, use a writable toolchain cache
through PLATFORMIO_CORE_DIR as appropriate for your host. Upload replaces current
firmware; different existing partition layouts may conflict with existing data.

Terminal commands (Enter): `report`, `history`, `run`, `storage`, `ota`,
`install`, `details`, `details on`, `details off`, `color on`, `color off`, `help`.
`storage` is a service-mode command and destructively tests every sector of the inactive OTA slot with two
patterns, destroying its old fallback image while preserving boot selection.
It disarms any pending button confirmation; use `ota` to rearm after success.
NVS testing uses only `factorycheck`; the test does not erase the NVS partition.
An interrupted SD test can leave `/factory-check.tmp`, requiring manual inspection.
PSRAM testing covers the reported allocated region, not the whole physical chip.
These are functional tests, not flash/SD lifetime or power-loss guarantees.

## Host verification

```bash
g++ -std=c++17 -Wall -Wextra -Werror -I include tests/test_ota_policy.cpp -o /tmp/factory-ota-policy
/tmp/factory-ota-policy
g++ -std=c++17 -Wall -Wextra -Werror -I include tests/test_reset_journal.cpp -o /tmp/factory-reset-journal
/tmp/factory-reset-journal
g++ -std=c++17 -Wall -Wextra -Werror -I include tests/test_operator_view.cpp -o /tmp/factory-operator-view
/tmp/factory-operator-view
g++ -std=c++17 -Wall -Wextra -Werror -I include tests/test_ota_confirmation.cpp -o /tmp/factory-ota-confirmation
/tmp/factory-ota-confirmation
python3 -m unittest discover -s tests -v
```

The C++ checks cover metadata, malformed/conflicting digests, truncation, size
mismatch, each individual prerequisite and the sticky failure lock. The optional
HTTP fixture helper and its Python tests remain available for local development;
they are not the default OTA configuration. Host tests/builds do not prove device behavior.

Reset-journal tests simulate 25 boots, 10-entry rollover, cold and warm reset
recovery, corrupt and interrupted writes, failed readback, mismatched RTC boot
identity/image, intentional restarts, saved failures and 100-day uptime. These
are host tests, not evidence from a physical brownout or watchdog event.
