# Contributing

## Pull request for a new port

A port has two parts:

- **Its own public repository** with the Android device files, patches and build. Its releases hold the
  builds. The iPhone 5's is [this repository](https://github.com/apexsur/lineage-armv7).
- **One folder here**, `devices/BOARD/`, that says where those builds are and what works.

The pull request adds the folder:

1. Copy `devices/n41/port.toml` to `devices/BOARD/port.toml`. `orchard boards` lists the board names.
2. Fill it in:

   | Part | What goes there |
   |---|---|
   | top | the device's name, the system and its version, your GitHub name |
   | `status` | `started`: it boots. `experimental`: usable for tests. `daily`: someone uses it every day |
   | `[builds]` | the repository, and the releases with the kernel and with `system.img.zst` and `vendor.img.zst` |
   | `[boot]` | file names in those releases, kernel options, free space needed |
   | `[features]` | what **you saw** in Android on the device |

3. Run the checks and refresh the device list:

   ```sh
   python3 -m unittest discover tests
   git clone --depth 1 https://github.com/OrchardLinux/orchard ../orchard
   python3 tools/devices.py ../orchard
   python3 tools/images.py fetch BOARD
   ```

4. Open the pull request. The form asks what you tested.

**A port that only reaches a black screen with logs is welcome** in its own repository, but it gets a
folder here once it shows Android's home screen or lets `adb` in.

## Rules

- **Only claim what someone saw on the device.** `working` means a person used it there. If you didn't
  try it, write `untested`. A guess is worse than a gap, because the next person builds on it.
- **No Apple files, anywhere.** No firmware, kernelcache, device tree or keys, not in a commit, a
  release or a log. Orchard's installer gets each device's firmware from Apple. If your port needs one
  more file, add it to the device's firmware recipe in Orchard.
- **Nothing private.** No serial number, IMEI, SIM number, Wi-Fi name or password in logs and pictures.
- **Never risk iOS.** An installer may not touch iOS's partitions, and says so before it erases
  anything.
- **Kernel drivers go to [Orchard's kernel](https://github.com/OrchardLinux/linux)**, not here. Then
  Linux and every other port get them too. Keep patches in your port only while they wait there.
- **One topic per pull request.** Improving the installer and adding a device are two.
- **LLM help is welcome.** Say so in the pull request, read what it wrote, and test it yourself.

## Changing an existing port

Changed states in `[features]` need a line on how you saw it: build, date, what you did. Ask the port's
maintainers before you point `[builds]` somewhere else.

## Taking over

If a port's maintainers don't answer for a month, open an issue and say you'd like to continue it.
