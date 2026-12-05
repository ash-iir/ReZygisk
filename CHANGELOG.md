# Changelog

## v1.0.0 (16-696aa87-release)

## ReZygisk Custom Release (`arm64-v8a`)

- **Anonymous memory mode** (`/data/adb/rezygisk_anon_mem`): anonymous `MAP_PRIVATE | MAP_ANONYMOUS` mappings with randomized LP64 mmap hints, private `__cxa_atexit` isolation, `SCM_RIGHTS` FD loading, and neutralized companion process names.
- **Clean mount namespace hardening**: `/adb/*` + overlayfs `/data/adb` unmounting, stock `MS_SLAVE` root propagation, `POLLPRI` + FNV-1a root-mount refresh, Android 17 `zygote_next` cleanup (`/data/adb/rezygisk_clean_zygote_next`), and optional **Clean mounts for all apps** (`/data/adb/rezygisk_clean_app_mns` covering non-root apps + `webview_zygote`, with `/data/adb/rezygisk_mns_keep.list` allowlist).
- **Auto-detach from `init` & soft-reboot recovery** (`/data/adb/rezygisk_auto_detach_init`): detaches `ptrace` from PID 1 after injection, watches Zygote via `pidfd_open` for automatic soft-reboot recovery, and preserves active sockets across soft reboots.
- **Per-boot randomized sockets** (`.sid`) and **WebUI upgrades** (Settings toggles, Actions 32-bit/detached status, Home Stealth & Diagnostics card, system bar insets fix).

### Checksum (`SHA-256`)

`ec56c6e072dce531e2f6773b6718e36ce1a4051c259e9e326d0f31b8b0a94bb5  ReZygisk-v1.0.0-16-696aa87-release.zip`
