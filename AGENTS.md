# AI / Contributor Rules for `ash-iir/ReZygisk`

These rules apply to every automated agent (and human) working on this fork.

## Branching & releases
- **Work on `main` only.** Do **not** create feature/fix branches on this fork.
- Every change is committed to `main` and pushed to `main`.
- **All builds run on GitHub Actions** (workflows under `.github/workflows/`,
  e.g. `ci.yml` "Untrusted CI"). Do not rely on local NDK builds.
- **Releases are published from `main`**, produced by the workflow artifacts.
- Keep other branches deleted; if a throwaway is ever needed, delete it right
  after merging back into `main`.

## Scope of the Duck Detector work
- Goal: reduce what the **Duck Detector** scanner reports on-device.
- Honest reality (see `ai_documentation/rezygisk/`):
  - **init-ptrace (Zygisk finding)** is ReZygisk's core mechanism and is
    unsolved upstream (issue #415). Mitigation: `auto_detach_init` toggle.
  - **`ksud` in `/data/local/tmp` (Native Root finding)** is a **KernelSU**
    artifact, not produced by ReZygisk.
  - **Mount divergence** is mostly KernelSU; ReZygisk only influences the clean
    namespace. On-device verification is required for any mount change.
- Therefore a ReZygisk-only release **cannot be guaranteed** to make the scanner
  show zero detections. Do not claim otherwise in commits or UI copy.

## Stealth toggles (daemon-honoured)
- `/data/adb/rezygisk_auto_detach_init` — detach init to clear its TracerPid.
- `/data/adb/rezygisk_anon_mem` — anonymous-memory loader.
- `/data/adb/rezygisk_clean_app_mns` — clean app mount namespace.

## WebUI "Remove Duck Detections"
- Home page button (`webroot/js/pages/home/`) runs a **best-effort** root
  cleanup via the manager `exec` bridge: enables the toggles above, wipes known
  temp-root artifacts from `/data/local/tmp`, and asks the daemon to rebuild a
  clean mount view. It is cosmetic-animated but performs real actions; it is
  **not** a guarantee of a clean scan. Keep the copy honest.

## Code quality
- C sources are C11; keep `gcc -Wall -Wextra` clean and `cppcheck` green.
- Host mock tests live under `tests/` (gcc-only, no device). Run them for logic
  changes to loader/zygiskd.

## Safety
- The device has a **LOCKED bootloader** with dm-verity enforcing. Never ship
  changes that can bootloop without an explicit, reviewed on-device test path.
