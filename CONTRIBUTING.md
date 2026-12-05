# Development workflow

The project is independent of Vending: source, PlatformIO configuration, tests
and documentation live at this repository root. No parent include/library paths
are required. Keep the private `include/factory_local.h` and generated `.pio`
outputs out of commits. Never commit Wi-Fi passwords or credential-bearing firmware.

## Branches and pull requests

- `main`: stable, reviewed project state used by consumers.
- `develop`: integration branch for upcoming work.
- `feat/<name>` or `fix/<name>`: focused changes branched from `develop`.

Open feature/fix PRs into `develop`; run host tests and firmware builds. Promote
`develop` to `main` through a release PR once validated. Merge commits preserve
feature and promotion history. Bring main-only hotfixes back into `develop`.
Avoid direct commits to the long-lived branches after initial repository setup.
Hardware flashing and production OTA remain explicit operator actions; CI never
flashes devices or publishes firmware binaries.

The pioarduino platform is pinned in `platformio.ini`. Upgrade it in a focused PR
with CI and device evidence; do not switch back to the moving `stable` URL.

Reset journal layout and test-bit ordering are versioned persistent data. Bump
the format version or provide an explicit migration when changing their meaning;
never silently erase an existing journal to recover an incompatible format.

## Validation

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
pio run -e factory-a -e factory-b
```

Successful compilation is separate from device evidence. Describe observed
checks, the IO0 confirmation and whether complete production OTA/boot was actually
tested. Never report skipped hardware checks as passing.

## Use inside Vending

Vending keeps this project as a Git submodule pinned to an exact commit under
`examples/10-factory-check-standalone`. Clone Vending with submodules:

```bash
git clone --recurse-submodules git@github.com:alirezaborji/Vending_PlatformIO.git
```

For an existing Vending checkout, after pulling its submodule migration:

```bash
git submodule update --init --recursive -- examples/10-factory-check-standalone
```

Build within the example directory using its own platformio.ini. Normal Vending
builds do not include or build the example. For changes, use a feature branch
inside the submodule and submit a PR to this repository's `develop` branch first.
After promotion to `main`, update Vending's submodule to that reviewed commit and
submit the pointer change as a separate Vending PR. Do not use a moving branch
reference or copy files between repositories.
