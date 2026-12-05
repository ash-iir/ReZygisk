# Changelog

## v1.0.0 (578-1b01772-release)

## ReZygisk Custom Release (arm64-v8a)

Maintained by @ash-iir.

- Hot-install support through KernelSU: module updates swap in place and restart the Zygisk monitor/daemon without a reboot.
- The KernelSU "reboot required" indicator is cleared automatically after a hot install.
- Zygisk daemon rescans modules on Zygote restart, so newly installed Zygisk modules (for example HMA-OSS) load without a full reboot.
- Monitor preserves the previously injected Zygote state across hot reloads.
- Updates are served from this fork's update.json.

### Checksum (SHA-256)
`ba6820465ebac7909315d4fa09b812d89296c02af2f7dce893b9a5dc7aacf059  ReZygisk-v1.0.0-578-1b01772-release.zip`


