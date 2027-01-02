# lineage-idevice

Android (LineageOS) on iPhones and iPads, beside iOS. The kernel, the drivers and the installer it builds
on come from [Orchard Linux](https://orchardlinux.org/); this project adds the Android side for each device.

**This is experimental.** Android runs on one device so far, the iPhone 5 (GSM). Don't use it on a
phone whose data you need. This project is independent of Orchard Linux, Apple, Google and LineageOS.

## What runs

| Device | System | Works | Doesn't yet |
|---|---|---|---|
| iPhone 5 (GSM), `n41` | LineageOS 19.1 (Android 12L, Go settings) | screen, touch, Wi-Fi, Bluetooth, speaker, cameras, rotation, mobile data over 3G | microphone, calls, SMS, deep sleep (with the screen off it stays awake); LTE is untested |

[What every other device could do](docs/devices.md) lists the theory for every iPhone, iPad and iPod
touch that Orchard knows. It marks the **good candidates**.

## Android versions

| Devices | Version | State |
|---|---|---|
| 32-bit: A5 to A6X | LineageOS 19.1 (Android 12L) | runs on the iPhone 5 (GSM) |
| 64-bit: A7 and later | LineageOS 24.0 (Android 17) | chosen, not started: no port and no build yet |

The 64-bit version is one system for two kernels: 4 KB memory pages up to the A8X, 16 KB from the A9 on.

## Install

**[Download Install Android for Mac](https://github.com/apexsur/lineage-idevice-app/releases/latest/download/Install-Android-macOS.zip)**

The app downloads the newest [Android image](https://github.com/apexsur/lineage-idevice/releases/latest) by itself, about 480 MB. The current image passed the automatic
install test but has not been installed on a phone yet.

### Before you start

You need a Mac (Apple silicon or Intel, macOS 11 or later), a USB cable and, for now, exactly this phone:

- **iPhone 5 (GSM), 16 GB.** The model number is printed on the back. **A1428** is this phone. A1429 can be this one or
  the other iPhone 5 (`iPhone5,2`), which has no port yet; the app tells you which one you have. A1442 is always the
  other one. 32 and 64 GB are untested.
- **iOS 8.4.1, jailbroken, with OpenSSH** installed from Cydia. If you changed the root password, the app asks for it.
- **Less than 2.9 GB used in iOS** by your apps, photos and data. The app has iOS shrink its part of the storage to 3 GB,
  after you agree. A phone that already has Linux from Orchard has the space; Android then replaces that Linux.

**Back up the phone first, and don't use one you can't afford to lose.** Shrinking is new on this phone: a small shrink
was tested on a real one, a full one was not. If it goes wrong, the phone needs a restore, which may leave you on a newer
iOS that this doesn't support.

### Steps

1. Download and unzip the app, **Install Android**, and open it. macOS blocks it the first time, because it isn't signed
   with an Apple developer account: go to System Settings > Privacy & Security and press **Open Anyway**.
2. Connect the phone, unlock it and press **Install**. The app shows what it will erase before it does. iOS stays.
   **Turn on USB debugging** there if the screen is broken or you develop: your computer can then see and control
   Android without a question on the phone.
3. The phone restarts into iOS. Unlock it, give it a few minutes, then press **Continue** and **Start**.
   The first start of Android takes several minutes, some of them with a black screen.

### Good to know

- **Every restart goes to iOS.** To start Android again, connect the phone to the Mac, unlock it, open the app and
  choose **Start a system**.
- **It isn't secure.** Android's SELinux protection only warns for now, and its data isn't encrypted. Don't put
  anything on it that others mustn't see.
- **Google's apps aren't included.**
- **There is no uninstaller.** iOS keeps working with less storage; restoring the phone gives the space back and
  erases everything.

### If something goes wrong

[Open an issue](https://github.com/apexsur/lineage-idevice/issues) with your phone's model number, what you did and what
the screen showed. The app's logs are in `~/Library/Caches/lineage-idevice/logs`. Read them before you attach one, and
take out serial numbers and other private details.

## Bring your device

Read [CONTRIBUTING.md](CONTRIBUTING.md) first, then [docs/porting.md](docs/porting.md). You may use an
LLM; [AGENTS.md](AGENTS.md) is written for it. What counts is that a person tried the result on the
device.

## Licence

GPL-2.0-or-later, like Orchard. The app's source is in
[lineage-idevice-app](https://github.com/apexsur/lineage-idevice-app). No Apple file is in this repository or in any
release: each device's firmware comes from Apple during Orchard's install. See [NOTICE](NOTICE).
