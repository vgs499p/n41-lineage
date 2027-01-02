# Installing GardenDroid on the iPhone 5 GSM

Use an **iPhone5,1 (N41)**. Check the [device test results](https://github.com/GardenDroid/lineage-n41)
before installing. Calls and SMS are unavailable. Android needs a computer to start after each reboot.
Keep private data off this experimental build.

**Back up first.** The installation replaces the existing Android or Linux system.
Resizing erases all partitions after iOS. Keep the phone connected until Orchard finishes.

## Prepare storage

On a jailbroken N41 running iOS 8.4.1 with SSH access, Orchard 0.4.85 successfully
resized a previously partitioned 16 GB phone. The 8 GB request left 7,600 MiB for Linux
before installation. iOS started again and mounted its data volume. A full-disk grow
request was refused on the original layout. A factory layout remains untested.

Skip resizing if you have enough space already. Otherwise read
[Orchard’s 32-bit resize instructions](https://github.com/OrchardLinux/tools/blob/v0.4.85/docs/resize.md#32-bit-devices-a5-to-a6x).
This route does not support iOS 10.3 or later. The command tested here was

```sh
orchard resize --device n41 --ramdisk --size 8 --erase-linux
```

## Install and start

Use the exact install command from the [GardenDroid prerelease](https://github.com/GardenDroid/lineage-armv7/releases).
Choose a release with an `orchard-n41-` tag. The stage releases are build inputs.
After installation, run `orchard launch --device n41` to start Android from the computer.

## Build the installer locally

Run these commands from the `installer` directory with the device submodule checked out.
Supply the ARMv7 platform archive from Orchard Linux.

```sh
python3 tools/images.py list
python3 tools/images.py fetch BOARD --output builds
python3 tools/make-image.py BOARD builds image --layer platform-apple-armv7.tar.gz
```

[What every other device could do](docs/devices.md) lists the theory for every iPhone, iPad and iPod touch
that Orchard knows. [How to port one](docs/porting.md).
