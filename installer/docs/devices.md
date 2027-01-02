# What every device could do

Made by `tools/devices.py` from [Orchard Linux's device descriptions](https://github.com/OrchardLinux/orchard/tree/main/devices) and the ports in `devices/`. Don't edit it by hand.

**This is theory for every device without a port.** Android can only use hardware that the Linux kernel has a driver for, and each part also needs its Android side written once. So 🐧 means "the hard half exists", not "works in Android".

| Sign | Means |
|---|---|
| ✅ | Seen working in Android on this device |
| 🟡 | Works partly in Android; the port's `port.toml` says how |
| 🐧 | Works in Orchard Linux on this device: possible in Android |
| 🤔 | There is a driver, but nobody tried it on this device |
| ❌ | No driver yet |
| – | The device doesn't have it |

**Good candidate** means screen, touch, storage and GPU all work in Linux today. Start there.

## 32-bit: A5, A5X, A6, A6X

Android 12L is the version to aim for: the newest one the iPhone 5 port has been shown to run, and its SurfaceFlinger still draws with OpenGL ES 2.0, all this GPU has. The iPhone 5 port's kernel, GPU driver and hardware code are the place to start from. A5 devices have only 512 MB of memory (the A5X has 1 GB), below what Android 12L is made for; expect trouble there.

| Device | Board | Chip | Port | Screen | Touch | GPU | Storage | Wi-Fi | Bluetooth | Speaker | Mic | Mobile data | Rotation | Camera | Battery | Sleep |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| iPhone 5 (GSM) | `n41` | A6 | **Has a port** (experimental) | ✅ | ✅ | 🟡 | 🐧 | ✅ | ✅ | ✅ | ❌ | 🟡 | ✅ | ✅ | 🤔 | ❌ |
| iPad mini 1 (Global) | `p107` | A5 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | ❌ | ❌ | 🐧 | ❌ | 🐧 | 🐧 |
| iPad mini 1 (Wi-Fi) | `p105` | A5 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | ❌ | – | 🐧 | 🤔 | 🐧 | 🤔 |
| iPad 3 (GSM) | `j2a` | A5X | Possible, basics untested | 🐧 | 🐧 | ❌ | 🤔 | 🐧 | ❌ | 🐧 | 🐧 | ❌ | 🐧 | ❌ | 🐧 | 🐧 |
| iPad 3 (Wi-Fi) | `j1` | A5X | Possible, basics untested | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | – | 🤔 | ❌ | 🤔 | 🤔 |
| iPad 4 (GSM) | `p102` | A6X | Possible, basics untested | 🐧 | 🤔 | ❌ | 🤔 | 🤔 | ❌ | 🤔 | ❌ | ❌ | 🐧 | ❌ | 🤔 | ❌ |
| iPad 4 (Global) | `p103` | A6X | Possible, basics untested | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | ❌ | 🤔 | ❌ | ❌ | 🐧 | ❌ | 🤔 | ❌ |
| iPhone 4s | `n94` | A5 | Possible, basics untested | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | ❌ | ❌ | ❌ | ❌ | 🐧 | ❌ | 🐧 | 🐧 |
| iPhone 5 (Global) | `n42` | A6 | Possible, basics untested | 🐧 | 🤔 | ❌ | 🐧 | 🤔 | ❌ | 🤔 | ❌ | ❌ | 🤔 | 🤔 | 🐧 | ❌ |
| iPad 2 (Mid 2012) | `k93a` | A5 | Not yet: storage read, storage write | 🐧 | 🐧 | 🐧 | ❌ | 🤔 | 🤔 | 🤔 | 🤔 | – | 🐧 | 🐧 | 🐧 | 🤔 |
| iPad 2 (Wi-Fi) | `k93` | A5 | Not yet: storage read, storage write | 🐧 | 🐧 | 🐧 | ❌ | 🐧 | 🤔 | 🐧 | 🐧 | – | 🐧 | 🐧 | 🐧 | 🐧 |
| iPad 4 (Wi-Fi) | `p101` | A6X | Not yet: storage read | 🐧 | 🤔 | ❌ | ❌ | 🤔 | ❌ | 🤔 | ❌ | – | 🐧 | ❌ | 🤔 | ❌ |
| iPhone 5c (GSM) | `n48` | A6 | Not yet: storage read, storage write | 🤔 | 🤔 | ❌ | ❌ | ❌ | ❌ | 🤔 | ❌ | ❌ | 🤔 | 🤔 | 🤔 | ❌ |
| iPhone 5c (Global) | `n49` | A6 | Not yet: storage read, storage write | 🐧 | 🤔 | ❌ | ❌ | ❌ | ❌ | 🤔 | ❌ | ❌ | 🤔 | 🤔 | 🐧 | ❌ |

## 64-bit, 4 KB pages: A7, A8, A8X

LineageOS 24.0 (Android 17) is the version to aim for; it runs on 4 KB and 16 KB pages alike. Nobody has started a 64-bit port here yet: the first port has to build the 64-bit images and a GPU driver for Android. Most of these have 1 GB of memory, so Android Go settings are a must.

| Device | Board | Chip | Port | Screen | Touch | GPU | Storage | Wi-Fi | Bluetooth | Speaker | Mic | Mobile data | Rotation | Camera | Battery | Sleep |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| iPad mini 4 (Cellular) | `j97` | A8 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 |
| iPad mini 4 (Wi-Fi) | `j96` | A8 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | – | 🐧 | 🐧 | 🐧 | 🐧 |
| iPhone 6 | `n61` | A8 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | ❌ | 🤔 | 🐧 | 🐧 | 🤔 |
| iPhone 6 Plus | `n56` | A8 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 |
| iPod touch 6 | `n102` | A8 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | ❌ | ❌ | – | ❌ | ❌ | 🐧 | 🐧 |
| iPad Air (Cellular) | `j72` | A7 | Possible, GPU missing | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 |
| iPad Air (Wi-Fi) | `j71` | A7 | Possible, GPU missing | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | – | 🐧 | 🐧 | 🐧 | 🐧 |
| iPad Air 2 (Cellular) | `j82` | A8X | Possible, GPU missing | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 |
| iPad Air 2 (Wi-Fi) | `j81` | A8X | Possible, GPU missing | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | – | 🐧 | 🐧 | 🐧 | 🐧 |
| iPad mini 2 (Cellular) | `j86` | A7 | Possible, GPU untested | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | 🤔 | 🐧 | 🤔 | ❌ | 🤔 | 🤔 | 🤔 | 🐧 |
| iPad mini 2 (Wi-Fi) | `j85` | A7 | Possible, GPU missing | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | – | 🐧 | 🐧 | 🐧 | 🐧 |
| iPad mini 3 (Cellular) | `j86m` | A7 | Possible, GPU missing | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🤔 |
| iPad mini 3 (Wi-Fi) | `j85m` | A7 | Possible, GPU untested | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | – | 🐧 | 🤔 | 🐧 | 🐧 |
| iPad Air (China) | `j73` | A7 | Possible, basics untested | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | 🤔 | 🤔 |
| iPad mini 2 (China) | `j87` | A7 | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | 🤔 | 🤔 |
| iPad mini 3 (China) | `j87m` | A7 | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | 🤔 | 🤔 |
| iPhone 5s (GSM) | `n51` | A7 | Possible, basics untested | 🤔 | 🐧 | 🤔 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | ❌ | 🐧 | ❌ | 🐧 | 🤔 |
| iPhone 5s (Global) | `n53` | A7 | Possible, basics untested | 🐧 | 🐧 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🐧 | ❌ | 🐧 | 🤔 |
| Apple TV HD | `j42d` | A8 | No touchscreen | 🐧 | – | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | – | – | – | – | – | 🤔 |

## 64-bit, 16 KB pages: A9 and later

Orchard's kernel for these uses 16 KB memory pages. LineageOS 24.0 (Android 17) is the version to aim for; Android supports such pages from version 15 on, and apps with native code have to be built for it, so some older ones won't start. Nobody has started one here yet.

| Device | Board | Chip | Port | Screen | Touch | GPU | Storage | Wi-Fi | Bluetooth | Speaker | Mic | Mobile data | Rotation | Camera | Battery | Sleep |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| iPad 5 (Wi-Fi) | `j71t` | A9 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | – | 🐧 | ❌ | 🐧 | 🐧 |
| iPad 5 (Wi-Fi, Samsung) | `j71s` | A9 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🤔 | 🤔 | – | 🤔 | ❌ | 🐧 | 🤔 |
| iPad 6 (Cellular) | `j72b` | A10 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 |
| iPad 6 (Wi-Fi) | `j71b` | A10 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | – | 🐧 | 🤔 | 🐧 | 🐧 |
| iPad 7 (Cellular) | `j172` | A10 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 |
| iPad 7 (Wi-Fi) | `j171` | A10 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | – | 🐧 | 🐧 | 🐧 | 🐧 |
| iPad 8 (Wi-Fi) | `j171a` | A12 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | – | 🐧 | 🐧 | 🤔 | 🐧 |
| iPad Pro (10.5-inch, Cellular) | `j208` | A10X | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | 🤔 | 🤔 |
| iPad Pro (10.5-inch, Wi-Fi) | `j207` | A10X | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | – | 🐧 | 🐧 | 🐧 | 🐧 |
| iPad Pro 2 (12.9-inch, Wi-Fi) | `j120` | A10X | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | – | 🐧 | 🤔 | 🐧 | 🐧 |
| iPad Pro 9.7-inch (Wi-Fi) | `j127` | A9X | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | – | 🐧 | ❌ | 🐧 | 🐧 |
| iPhone 6s (S8000) | `n71` | A9 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🤔 | 🐧 | 🤔 | 🐧 | 🐧 |
| iPhone 6s (S8003) | `n71m` | A9 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 |
| iPhone 6s+ (S8000) | `n66` | A9 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | 🐧 | 🐧 |
| iPhone 7 (Intel) | `d101` | A10 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🤔 | ❌ | 🐧 | 🤔 | 🐧 | 🐧 |
| iPhone 7 (Qualcomm) | `d10` | A10 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 |
| iPhone 7 Plus (Intel) | `d111` | A10 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🤔 | 🤔 | ❌ | 🐧 | 🐧 | 🐧 | 🤔 |
| iPhone 8 (GSM) | `d201` | A11 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🤔 | 🐧 | 🐧 |
| iPhone 8 Plus (GSM) | `d211` | A11 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 |
| iPhone 8 Plus (Global) | `d21` | A11 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🤔 | 🤔 | ❌ | 🐧 | 🤔 | 🤔 | 🤔 |
| iPhone SE (S8003) | `n69` | A9 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | 🐧 | 🐧 |
| iPhone XR | `n841` | A12 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 |
| iPhone XS Max | `d331p` | A12 | Good candidate | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | ❌ | 🐧 | ❌ | 🐧 | 🐧 |
| iPad Pro 12.9-inch (Cellular) | `j99a` | A9X | Possible, GPU missing | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | ❌ | 🐧 | 🤔 | ❌ | 🐧 | 🤔 | 🐧 | 🐧 |
| iPad Pro 12.9-inch (Wi-Fi) | `j98a` | A9X | Possible, GPU missing | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | – | 🐧 | 🐧 | 🐧 | 🤔 |
| iPad Pro 9.7-inch (Cellular) | `j128` | A9X | Possible, GPU untested | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | 🐧 | 🐧 | ❌ | ❌ | 🐧 | 🐧 | 🐧 | 🐧 |
| iPhone X (GSM) | `d221` | A11 | Possible, GPU untested | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | 🤔 | 🤔 | 🤔 | 🤔 | 🐧 | 🤔 | 🐧 | 🐧 |
| iPhone XS | `d321` | A12 | Possible, GPU untested | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | ❌ | 🐧 | 🤔 | ❌ | 🤔 | ❌ | 🐧 | 🤔 |
| iPad 5 (Cellular) | `j72t` | A9 | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | ❌ | 🤔 | 🤔 |
| iPad 5 (Cellular, Samsung) | `j72s` | A9 | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | ❌ | 🤔 | 🤔 |
| iPad 8 (Cellular) | `j172a` | A12 | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | ❌ | 🤔 | ❌ | 🤔 | 🤔 |
| iPad Pro 2 (12.9-inch, Cellular) | `j121` | A10X | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | 🤔 | 🤔 |
| iPad Pro 4 (11-inch, Cellular) | `j418` | A12X | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | ❌ | 🤔 | 🤔 |
| iPad Pro 4 (11-inch, Wi-Fi) | `j417` | A12X | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | – | 🤔 | ❌ | 🤔 | 🤔 |
| iPad Pro 4 (12.9-inch, Cellular) | `j421` | A12X | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | ❌ | 🤔 | 🤔 |
| iPad Pro 4 (12.9-inch, Wi-Fi) | `j420` | A12X | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | – | 🤔 | ❌ | 🤔 | 🤔 |
| iPhone 11 | `n104` | A13 | Possible, basics untested | 🐧 | 🐧 | ❌ | 🤔 | 🐧 | 🐧 | ❌ | ❌ | ❌ | ❌ | ❌ | 🐧 | 🤔 |
| iPhone 11 Pro | `d421` | A13 | Possible, basics untested | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | ❌ | ❌ | ❌ | ❌ | ❌ | ❌ | 🤔 | 🤔 |
| iPhone 11 Pro Max | `d431` | A13 | Possible, basics untested | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | ❌ | ❌ | ❌ | ❌ | ❌ | ❌ | 🤔 | 🤔 |
| iPhone 6s+ (S8003) | `n66m` | A9 | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | 🤔 | 🤔 |
| iPhone 7 Plus (Qualcomm) | `d11` | A10 | Possible, basics untested | 🐧 | 🤔 | 🤔 | 🐧 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | 🤔 | 🤔 |
| iPhone 8 (Global) | `d20` | A11 | Possible, basics untested | 🐧 | 🐧 | 🤔 | 🤔 | 🐧 | ❌ | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🤔 |
| iPhone SE (2020) | `d79` | A13 | Possible, basics untested | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | ❌ | ❌ | ❌ | ❌ | ❌ | ❌ | 🤔 | 🤔 |
| iPhone SE (S8000) | `n69u` | A9 | Possible, basics untested | 🐧 | 🐧 | 🐧 | 🤔 | 🐧 | 🤔 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 | 🐧 |
| iPhone X (Global) | `d22` | A11 | Possible, basics untested | 🐧 | 🤔 | 🤔 | 🐧 | 🐧 | 🤔 | 🐧 | 🐧 | ❌ | 🐧 | 🐧 | 🐧 | 🤔 |
| iPhone XS Max (China) | `d331` | A12 | Possible, basics untested | 🤔 | 🤔 | 🤔 | 🤔 | 🤔 | ❌ | 🤔 | 🤔 | ❌ | 🤔 | ❌ | 🤔 | 🤔 |
| Apple TV 4K (1st generation) | `j105a` | A10X | No touchscreen | 🐧 | – | ❌ | 🐧 | ❌ | 🤔 | ❌ | – | – | – | – | – | 🤔 |
| iPad (Cellular, 9th generation) | `j182` | A13 | Not yet: touch | 🤔 | ❌ | ❌ | 🤔 | ❌ | ❌ | ❌ | ❌ | ❌ | ❌ | ❌ | 🤔 | 🤔 |
| iPad (Wi-Fi, 9th generation) | `j181` | A13 | Not yet: touch | 🤔 | ❌ | ❌ | 🤔 | ❌ | ❌ | ❌ | ❌ | – | ❌ | ❌ | 🤔 | 🤔 |
| iPad Air 3 (Cellular) | `j218` | A12 | Not yet: touch | 🤔 | ❌ | 🤔 | 🤔 | ❌ | ❌ | ❌ | ❌ | ❌ | 🤔 | ❌ | 🤔 | 🤔 |
| iPad Air 3 (Wi-Fi) | `j217` | A12 | Not yet: touch | 🤔 | ❌ | 🤔 | 🤔 | ❌ | ❌ | ❌ | ❌ | – | 🤔 | ❌ | 🤔 | 🤔 |
| iPad mini 5 (Cellular) | `j211` | A12 | Not yet: touch | 🤔 | ❌ | 🤔 | 🤔 | ❌ | ❌ | ❌ | ❌ | ❌ | 🤔 | ❌ | 🤔 | 🤔 |
| iPad mini 5 (Wi-Fi) | `j210` | A12 | Not yet: touch | 🐧 | ❌ | 🤔 | 🐧 | ❌ | ❌ | ❌ | ❌ | – | 🤔 | ❌ | 🤔 | 🤔 |
| iPod touch 7 | `n112` | A10 | Not yet: touch | 🤔 | ❌ | ❌ | 🤔 | ❌ | ❌ | ❌ | ❌ | – | ❌ | ❌ | ❌ | 🤔 |

## Not started in Linux yet

They need a Linux port, or a kernel, first: Apple TV (3rd generation) (`j33`), Apple TV (3rd generation, Rev A) (`j33i`), Apple TV 4K (2nd generation) (`j305`), iPad 2 (CDMA) (`k95`), iPad 2 (GSM) (`k94`), iPad 3 (CDMA) (`j2`), iPad Pro 3 (11-inch, Cellular) (`j318`), iPad Pro 3 (11-inch, Cellular, 1TB Model) (`j318x`), iPad Pro 3 (11-inch, Wi-Fi) (`j317`), iPad Pro 3 (11-inch, Wi-Fi, 1TB Model) (`j317x`), iPad Pro 3 (12.9-inch, Cellular) (`j321`), iPad Pro 3 (12.9-inch, Cellular, 1TB Model) (`j321x`), iPad Pro 3 (12.9-inch, Wi-Fi) (`j320`), iPad Pro 3 (12.9-inch, Wi-Fi, 1TB Model) (`j320x`), iPad mini (GSM) (`p106`), iPod touch 5 (`n78`).
