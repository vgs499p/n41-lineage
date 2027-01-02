# LineageOS 19.1 for 32-bit Apple devices

All the armv7 work: Android for the devices of Orchard's `apple-armv7` platform (A5 to A6X). The aim is one
kernel and one image for all of them. Today only the iPhone 5 (GSM) has a port, and what is built is for it
alone. `installer/` makes what `orchard install` installs.

## iPhone 5 (GSM)

Android 12L with Android Go's settings on the iPhone5,1 (board N41, Apple A6, 1 GB), on top of
[Orchard Linux](https://orchardlinux.org/)'s Linux 7.4 kernel and SGX543 graphics driver.

**It runs, and it is experimental.** Security is relaxed for development (SELinux only warns, `adb`
asks nothing), so don't use it for anything private. Tested on one phone.

## What works

| | |
|---|---|
| Works | screen, touch, buttons, brightness, Wi-Fi, Bluetooth, speaker, both cameras, rotation |
| Partly | graphics: dark blocks flash during some animations |
| Partly | mobile data: 3G works with a data SIM, using the phone's own modem files |
| Partly | the signal bars: always empty on mobile data, fixed in the source, not yet tried |
| Missing | microphone, calls, SMS, deep sleep, vibration, hardware video decoding, camera autofocus |
| Not checked | battery level, saving photos |

- **The interface may restart now and then.** The kernel sends Android 12 an answer it doesn't know.
  `kernel/patches/0004` fixes that and has not been tried on the phone yet. Until then:
  `adb shell settings put global cached_apps_freezer disabled`
- **It needs a computer to start.** After every restart the phone is in iOS.
- The speaker is held at a safe level, because the kernel has no speaker protection. It is quieter than in iOS.

## Install

The kernel, first stage and images are in this repository's releases. Two ways to use them:

- **Beside Orchard Linux:** install Orchard on the phone, copy the release files over and run
  `scripts/install-beside.sh FOLDER` on it as root, then `orchard launch --entry lineage-...`.
  *Tested on a computer only, not on a phone.*
- **Started from the computer:** the images are on the phone and `scripts/make-payload.sh` prints the
  command that starts the kernel from memory. This is how the test phone runs.

Mobile data also needs the phone's own signed modem files. `scripts/modem-files.sh` copies them from
iOS over SSH; they are private, so never share them. **Back up iOS's partitions before you erase them.**

## How it starts

| Android expects | Here |
|---|---|
| a boot image in a `boot` partition | an entry in Orchard's boot menu, or files sent by the computer |
| `system` and `vendor` partitions | `/android/system.img` and `/android/vendor.img` on the Linux partition |
| a `userdata` partition | the folder `/android/data` |
| options from the bootloader | `androidboot.*` in the kernel's options |
| firmware in `/vendor/firmware` | the `/lib/firmware` Orchard's installer filled, mounted there |
| recovery, fastboot | none: Orchard on a computer |

`initramfs/init.c` is the first stage. When a start fails it says why on the screen and restarts the
phone after a minute. The kernel's messages are kept in `/android/boot.log` (the start before in
`boot.log.old`), and come live over the cable: on a Mac, `cat /dev/cu.usbmodem*`.

## Build

Everything is built on GitHub Actions, started by hand. `versions.env` pins what is downloaded.

| Workflow | Makes | Release |
|---|---|---|
| 1 Kernel | kernel, device tree, first stage; starts them in QEMU | `stage-kernel` |
| 2 Mesa | the OpenGL ES driver | `stage-mesa` |
| 3 Android | `check`: reads the makefiles. `parts`: what this port changes. `images`: everything, over several jobs | `stage-images` |
| Orchard Linux kernel | a kernel branch, with Orchard's own tool | none |

Releases named "Temporary build state" let a long build continue in the next job.

## Where things are

| Folder | What |
|---|---|
| `kernel/` | what Android needs in the kernel's configuration, and patches not in Orchard yet |
| `initramfs/` | the first stage |
| `mesa/`, `patches/` | changes to Mesa, minigbm, drm_hwcomposer and wificond |
| `device/apple/n41/` | the phone: `audio`, `bluetooth`, `camera`, `light`, `modem`, `ril`, `sensors`, `wifi` |
| `docs/modem.md` | how the modem works and what was found out |

Most parts in `device/apple/n41/` have a `test/` folder that runs on a computer.

## Why Android 12L

The phone has 1 GB of memory, a 32-bit processor and only OpenGL ES 2.0. Android 12L is small enough,
still builds for `arm`, and still draws its interface with OpenGL ES 2.0.

## Licence

Apache 2.0; patches keep the licence of what they change. See [NOTICE](NOTICE). Made with the help of
an LLM and tried on a real phone. No Apple file is in this repository or its releases.
