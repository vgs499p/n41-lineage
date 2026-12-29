# LineageOS 19.1 (Android 12L, Go) for the iPhone 5 (iPhone5,1, N41)

An attempt at Android on Apple's A6, on top of [Orchard Linux](https://orchardlinux.org/)'s
kernel and SGX543 Mesa driver. **It has never run on a phone.**

## Why this version

1 GB of RAM and a 32-bit CPU with OpenGL ES 2.0 only. Android 12L is small enough, still builds
for `arm`, and its SurfaceFlinger still composes with OpenGL ES.

## Stages (GitHub Actions, all started by hand)

| Workflow | Makes | Needs |
|---|---|---|
| 1 Kernel | zImage, device tree, first stage; starts them in QEMU | nothing |
| 2 Mesa | the OpenGL ES driver, with the NDK | nothing |
| 3 Android, `check` | only reads the makefiles | 2 finished |
| 3 Android, `parts` | the pieces this port changes | 2 finished |
| 3 Android, `images` | system.img and vendor.img, over several jobs | 2 finished |

Each stage leaves its result in a prerelease (`stage-kernel`, `stage-mesa`, `stage-images`).
No Apple file goes into the repository or into a release.

## How it starts

As any system Orchard installs ([boot contract](https://github.com/OrchardLinux/orchard/blob/main/docs/boot-contract.md)):
m1n1 reads a boot entry of Android's own and starts its kernel with `root=PARTUUID=...`.

| Android expects | Here |
|---|---|
| a boot image in a `boot` partition | an entry in `/boot/loader/entries`, with kernel, initramfs and device tree as files |
| `system` and `vendor` partitions | `/android/system.img` and `/android/vendor.img` on the Linux partition |
| a `userdata` partition | the folder `/android/data` |
| options from the bootloader | `androidboot.*` in the entry's `options` |
| firmware in `/vendor/firmware` | the `/lib/firmware` Orchard's installer filled, mounted there |
| a recovery, a `misc` partition, fastboot | none: Orchard on a computer, or another entry |

`scripts/install-beside.sh` sets this up from the Linux on the phone, which stays the default;
then `orchard launch --entry lineage-...` starts Android. `scripts/make-payload.sh` is the way to
start it without an entry, from RAM.

If the first stage fails, it says why on the screen and restarts the phone after a minute.
Each start on an installed system leaves the kernel's messages in `/android/boot.log` (the one
before in `boot.log.old`), for reading from Linux after Android did not come up.

The same messages come live over the dock connector, as a serial port that stays beside `adb`.
On a Mac, while the phone starts: `cat /dev/cu.usbmodem*`.
SELinux is permissive and adb needs no confirmation: bring-up settings, not for daily use.

## What to expect

Aim of the first boot: home screen, touch, adb. Wi-Fi, the
loudspeaker, the motion sensors, Bluetooth and the cameras are written (`device/apple/n41/`: `wifi/`,
`audio/`, `sensors/`, `bluetooth/`, `camera/`) but untested on the phone. The rear camera has no
autofocus: the kernel driver does not move its lens yet.

The kernel has no speaker protection, so the amplifier starts at -10 dB. To change that:
`setprop persist.vendor.audio.speaker_gain N`, 0.5 dB a step, 204 = 0 dB; it applies when sound
next starts after a pause.

Orchard's kernel has no cellular, microphone, vibration or sleep on this phone yet, so
Android will not have them either.

Known risks, in the order they are met:

1. Linux 7.4 only has the Rust binder driver; nobody is known to have run it on 32-bit ARM.
2. Mesa's `sgx` driver has not been built for Android before.
3. Android's `bpfloader` must accept a kernel far newer than it knows.
4. Memory.

## Changes to upstream code

- `mesa/patches`: share RGBA buffers between processes; look for the firmware in `/vendor`
- `patches/external/minigbm`: allocate buffers from the `apple_sgx` kernel driver
- `patches/external/drm_hwcomposer`: accept a display without premultiplied blending
