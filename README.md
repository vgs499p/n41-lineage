# LineageOS 19.1 for 32-bit Apple devices

What is common to Android (LineageOS 19.1, Android 12L Go) on the devices of
[Orchard Linux](https://orchardlinux.org/)'s `apple-armv7` platform: A5 to A6X. Each device has a
repository of its own, checked out here under `devices/`.

| Device | Repository | State |
|---|---|---|
| iPhone 5 (GSM), `n41` | [lineage-n41](https://github.com/GardenDroid/lineage-n41) | runs, experimental |

The aim is one kernel and one image for the whole platform. The kernel is already built that way, with a
device tree per device. The Android images are still built one per device.

## Build

```bash
git clone --recurse-submodules https://github.com/GardenDroid/lineage-armv7
```

Everything is built on GitHub Actions, started by hand. `versions.env` pins what is downloaded.

| Workflow | Makes | Release |
|---|---|---|
| 1 Kernel | one kernel, the device trees, the first stage; starts them in QEMU | `stage-kernel` |
| 2 Mesa | the OpenGL ES driver | `stage-mesa` |
| 3 Android | for the device you name. `check`: reads the makefiles. `parts`: what is changed here. `hals`: the drivers' Android side. `images`: everything, over several jobs | `stage-images` |
| Install image | what `orchard install` takes (`installer/`) | `orchard-...` |
| Orchard Linux kernel | a kernel branch, with Orchard's own tool | none |

Releases named "Temporary build state" let a long build continue in the next job.

## Where things are

| Folder | What |
|---|---|
| `device/apple/armv7/` | what the devices share in Android: Bluetooth, cameras, light, vibrator, Wi-Fi, init |
| `devices/` | one repository for each device |
| `kernel/` | the kernel's configuration for Android, and the platform's patches not in Orchard yet |
| `initramfs/` | the first stage |
| `mesa/`, `patches/` | changes to Mesa and to Android's own projects |
| `installer/` | makes the image Orchard's installer writes |

## A new device

Make a repository like [lineage-n41](https://github.com/GardenDroid/lineage-n41) and add it as
`devices/BOARD` (`orchard boards` lists the names). It holds:

- `port.toml`: what the installer needs, and what works
- `AndroidProducts.mk`, `lineage_BOARD.mk`, `device.mk` (inherits `device/apple/armv7/common.mk`),
  `BoardConfig.mk` (includes `BoardConfigCommon.mk`)
- `etc/init.BOARD.rc`, which imports `init.armv7.rc`
- its own drivers, `hals.txt` (their build targets), `test-host.sh` if they can be tried on a computer
- `kernel/patches/`, numbered among the platform's

Put whatever another device could use here, not there.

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

## Why Android 12L

These devices have little memory (512 MB on most A5s, 1 GB on the A5X and A6), 32-bit processors and only
OpenGL ES 2.0. Android 12L still builds for `arm` and still draws its interface with OpenGL ES 2.0. It is
more than an A5 is comfortable with.

## Licence

Apache 2.0; patches keep the licence of what they change. See [NOTICE](NOTICE). Made with the help of
an LLM and tried on a real phone. No Apple file is in this repository or its releases.
