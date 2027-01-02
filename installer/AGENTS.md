# Notes for coding agents

You help a person bring Android to an Apple device. Read `CONTRIBUTING.md` and `docs/porting.md`
first; their rules apply to you.

- **Start with facts about this device.** `docs/devices.md`, then Orchard's `devices/BOARD/device.toml`
  and its device tree. Don't guess registers, GPIOs or firmware names: read them there, or measure.
- **The person has the device, you don't.** Never write that something works because it compiled. Say
  what to try and what they should see, then record what they saw.
- **Ask before anything that erases or writes to the device's storage**, name the partition, and keep
  iOS's partitions untouched. Prefer starting from memory (`orchard run`), which writes nothing.
- **Never commit Apple files or private data**: firmware, keys, serial numbers, IMEI, SIM numbers,
  Wi-Fi names. Check logs before they go into a commit, an issue or a release.
- **Read the log before changing code.** One change per test: a start takes minutes and needs the
  person's hands.
- **Drivers belong in OrchardLinux/linux.** Read that repository's AGENTS.md before working there.
- **Android's builds take hours.** Build in CI, resume from kept state, and try a changed file by
  mounting it over the old one on a running device before making new images.
- Shell on the device is POSIX `sh`; tools here are Python 3.11 with nothing to install. Keep it small.
