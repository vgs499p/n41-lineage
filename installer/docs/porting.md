# Porting Android to a device

What the iPhone 5 port took, in the order it worked. Its source is
[lineage-armv7](https://github.com/GardenDroid/lineage-armv7).

## Before you start

- [ ] Your device is a **good candidate** or **possible** in [devices.md](devices.md).
- [ ] Orchard Linux runs on it, installed, with the screen and touch working.
- [ ] You can read its log over USB. You'll need this more than anything else.
- [ ] Nothing on it matters to you.

## 1. Pick the Android version

| Device | Aim for | Why |
|---|---|---|
| A5 to A6X (32-bit) | LineageOS 19.1, Android 12L | runs on the iPhone 5; its GPUs only do OpenGL ES 2.0 |
| A7 and later (64-bit) | LineageOS 24.0, Android 17 | one system for both kernels: 4 KB pages up to the A8X, 16 KB pages from the A9 on |

With 1 GB of memory or less, use Android Go's settings. Android 17 has not been tried on an Apple device yet,
and 1 GB (A7, A8) may turn out too little for it. LineageOS 22.2 (Android 15) is the next to try then: the
oldest that knows both page sizes.

## 2. Kernel

Start from Orchard's kernel and its configuration, then add what Android needs. The iPhone 5's list is
in `kernel/android.config`: binder and binderfs, memory cgroups, PSI, dm and loop devices, `ext4`
features, the BPF options, USB gadget FunctionFS for `adb`.

Linux 7.4 only has the Rust binder driver. Android 12 doesn't know one of its replies, which crashes the
interface now and then. `kernel/patches/0004` fixes that; Android versions newer than 12 may not need it.

## 3. First stage

There is no `boot` partition and no Android bootloader. A small program in the kernel's initramfs mounts
the Linux partition, opens `/android/system.img` and `vendor.img` as disks, and starts Android's `init`.
`initramfs/init.c` does it, and **shows the reason on the screen when it fails**. Keep that.

Test it in QEMU before the first real start.

## 4. Graphics

This decides whether a port is usable.

| Part | iPhone 5 | Newer devices |
|---|---|---|
| Driver | Orchard's Mesa, built with the Android NDK | the same Mesa, with the GPU's own driver |
| Buffers | minigbm with a small backend for the kernel driver | the same approach |
| Screen | drm_hwcomposer | the same |

Without a GPU driver Android can draw on the CPU. That is enough to see the home screen, not to use it.

## 5. First start

Build only `system.img` and `vendor.img`. Start from memory with `orchard run` and your own kernel,
device tree and initramfs, so that iOS and Linux stay the way back.

Aim for the home screen, touch and `adb`. Leave SELinux permissive for now. The first start takes many
minutes; read the log before you decide it hangs.

## 6. The rest, one at a time

Easiest first: Wi-Fi, backlight and buttons, speaker, motion sensors, Bluetooth, cameras, mobile data.
Each needs a kernel driver (Orchard) and an Android service. The iPhone 5's are small and written for
Linux's standard interfaces, so look at them first: `device/apple/armv7/`.

To try a new library or service without new images, mount it over the old one on the running device.

## 7. Publish

- Releases in your repository: one with kernel, device tree and first stage, one with
  `system.img.zst` and `vendor.img.zst`. No Apple files in either.
- Then [open the pull request](../CONTRIBUTING.md).
