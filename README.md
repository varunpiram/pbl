# pbl

A minimal native macOS app for blocking distracting websites and apps. Organize them into sets, start a timed quick block, or schedule recurring weekly blocks. Blocks stay active when the app is closed.

Built with SwiftUI and C++, with light, dark, and system appearance.

## Install

Requires Apple Silicon and macOS 14 or later.

Download and open [pbl-macos-arm64.pkg](https://github.com/varunpiram/pbl/releases/latest/download/pbl-macos-arm64.pkg), follow the macOS Installer prompts, then open pbl from Applications. Quit the app before updating. Existing sets and schedules are retained.

On first launch, pbl opens a setup prompt for **pbl Blocking Service**. Follow it to add the service to **Privacy & Security → Full Disk Access**, enable access, then return to pbl and retry. The setup button opens Settings and selects the service in Finder. This permission enables background app blocking; macOS also grants access to protected data such as Mail and Messages. Your approval is required, and updates may require approval again.

The installer is unsigned and the app is ad-hoc signed, not notarized. macOS may require approval in System Settings > Privacy & Security.

## Use

- **Sets:** group websites and apps, reorder sets, and add resources during an active block.
- **Quick Block:** choose a set and a duration, then start the block.
- **Schedule:** choose weekdays and time ranges that repeat each week.

Blocking continues while the app is closed and across restarts. If a macOS update resets the
default firewall configuration, pbl restores its missing PF anchor on the next website block
or refresh. If you use custom PF rules, configure the `anchor "productivity-blocker/*"` entry
yourself.

## Build

Requires CMake and Apple's command-line developer tools.

```sh
bash scripts/package.sh
```

Produces `dist/pbl-macos-arm64.pkg` and its SHA-256 checksum.

For a local build and installation:

```sh
bash scripts/prepare-local.sh
sudo bash scripts/install-local.sh
```

Reinstall after rebuilding the app.

App selections keep their location and user across updates. New selections also retain the signing
requirement of certificate-signed apps; unsigned and ad-hoc apps use location policy. Existing
selections retain location policy until saved again. Restoration records belong to individual
installations and are never applied to a replacement. If an original installation cannot be restored,
pbl retains its record and reports the pending restoration.

New restoration records identify the volume by UUID, so a restart can change its device number
without preventing restoration. Older records keep their original checks. Finish active app
blocks before downgrading, since earlier versions cannot read the new records.

The saved state upgrades to format 2; older pbl releases cannot read the upgraded state.

To run tests:

```sh
cmake --build build
ctest --test-dir build --output-on-failure
```

The two app tests use disposable bundles and real filesystem permissions. Run them with
`sudo ctest --test-dir build -R '^app-' --output-on-failure`; they skip without sudo.
