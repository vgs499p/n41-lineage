# The iPhone 5's modem

The kernel can switch the modem on (`kernel/patches/0001-iphone5-modem-power.patch`) and the loader
(`device/apple/n41/modem/`) sends it its programs. On an iPhone 5 (GSM, programs of iOS 8.4.1) it now
boots and answers QMI, tried from a system in memory with the flash controller off. No network
interface yet: Linux's `qmi_wwan` does not take its layout.

## What it is

Qualcomm MDM9615M, "Mav5". Orchard's kernel leaves it unclaimed. The nearest one that works is the
iPhone SE's Mav10 (MDM9625M): [linux#376](https://github.com/OrchardLinux/linux/pull/376) (open)
and [cellular-mav10](https://github.com/Yojx21/cellular-mav10) report LTE registration and mobile
data. Both phones' device trees call the modem `baseband,n41`, and both use HSIC (USB without the
cable), so the iPhone 5 needs the same kind of driver; its loader is a different one.

## Wiring

From the 8.4.1 (12H321) device tree. AP pin = bank * 8 + pin; the Wi-Fi pins decode this way to the
numbers Linux already uses.

| Signal | Where |
|---|---|
| HSIC | port 2 of the EHCI host at 0x36400000, the one Wi-Fi uses (port 4); 4 interfaces |
| bb_on, pmu_exton | PMU GPIO 2, PMU GPIO 1 |
| bb_ldo | PMU LDO 14 |
| bb_rst, bb_pmu_rst | GPIO 204, 8 |
| radio_on | GPIO 224 |
| reset_det | GPIO 45 |
| host_ready, device_ready, hsic_ready | GPIO 17, 211, 227 |
| remote_wake, time_sync, uart1_rts | GPIO 10, 43, 26 |
| voice | I2S1, `baseband-voice` |

Of the ADT's pin flags, 0x100 is active high and 0x1 an output. `bb_rst`, `bb_pmu_rst` and
`radio_on` have neither: they idle as inputs and are only pulled low. LDO 14 is PMU register 0x22
bit 0x10 (AppleD1972PMU's table, 12H321 0x80d17ec8). Bit 5 of the usb-complex register switches
port 2's clock off.

## Switching it on

From AppleBasebandN41 and its parents in 12H321, with the times of the ADT's `config`:

1. `host_ready`, `hsic_ready` low, LDO 14 off, UART RTS low; 1000 ms.
2. `bb_pmu_rst` and `bb_rst` held, `bb_on` low; at least 131 ms.
3. `bb_on` high, 37 ms, both resets released, 100 ms.
4. `radio_on` pulled for 500 ms, like a power key. `reset_det` should then show it running.
5. LDO 14 on, `hsic_ready` high, 20 ms, `host_ready` high. The modem answers on `device_ready`
   and should appear on USB port 2.

The driver does this when asked, never by itself:

```
echo 1 > /sys/bus/platform/devices/baseband/modem_power
dmesg | grep baseband
```

Hoped for: `on USB as 05c6:9008`, the boot ROM waiting for its program. Unlike the SE's driver it
leaves the USB controller to `ehci-platform`, because Wi-Fi is on it too. `pmu_exton` is not used:
Orchard's PMU driver does not read input pins correctly.

## On the phone

- Switched on, the boot ROM appears as 05c6:9008 (`QHSUSB_DLOAD`). Wi-Fi keeps working.
- It speaks DLOAD (protocol 8, 1536 bytes per write), took `sbl1`, accepted the ticket and then all
  six programs, about 8 s in all. It calls them: rpm 23, sbl2 22, dsp2 12, dsp3 28, dsp1 8, apps 6.
- As `apps` starts, `device_ready` drops and nothing new appears on USB until the port is reset as
  the SE's driver does it (`reenumerate`: port off, `host_ready` low 50 ms, high). Then the modem is
  there as 05c6:9034.
- HSIC does not show that the modem left. Switched on a second time, the old boot ROM stays listed
  until `reenumerate`. After a failed enumeration the port can stay stuck; `usb1-port2/disable`
  1, then 0, brought it back.

## The running modem (05c6:9034)

| Interfaces | What |
|---|---|
| 0, 1 | vendor, two bulk endpoints: serial ports, not tried |
| 2 | vendor, bulk and interrupt: serial port, not tried |
| 3+4, 5+6, 7+8, 9+10 | four QMI ports: a vendor control interface with only the interrupt endpoint, then a CDC data interface |

`qmi_wwan` expects one interface with all three endpoints for this ID, so it fails with -22 on 3, 5,
7 and 9. It needs to pair each control interface with the data interface after it.

`modem/tools/qmi-probe.c` asks over a control interface through usbfs. On 3 and 5: services 0-6, 9-12,
225, 226 and 228 (CTL, WDS, DMS, NAS, WMS, voice, UIM, among others); firmware 11.80.00; operating
mode 1 (low power, radio off) after starting; an IMEI is there.

With a data SIM of Claro Brazil: DMS set operating mode 0 (online), UIM card status "ready", NAS
registered on 724/05 over UMTS (not LTE; not looked into) with data attached, and a WDS data session
opened with APN `claro.com.br` and was closed again. No traffic went over it: that needs the network
interface.

## Firmware

`Mav5-8.02.00.Release.bbfw` in the IPSW: `sbl1 sbl2 rpm apps dsp1 dsp2 dsp3` and `restoresbl1`
(`.mbn`). The modem keeps only settings and calibration, in a small flash of its own. The host
sends the programs each time it is switched on.

What follows is from the restore ramdisk's `libBBUpdaterDynamic` (12H321; `BBUEURLoader`,
`BBUEUR4Programmer`, `BBUEUR4UpdateSource`). It differs from the SE's modem.

1. **`sbl1`, to the boot ROM (05c6:9008)**, over Qualcomm's older DLOAD protocol, not Sahara.
   Frames are `7e`, payload, CRC-16/X-25, `7e`, with `7d` as the escape.

   | Send | Answer |
   |---|---|
   | `07` | `08`, version, lowest version, most bytes per write (16 bits), ... |
   | `0f`, address (32 bits), length (16 bits), data | `02`, or `03` and a reason (16 bits) |
   | `05`, address (32 bits) | the same |

   Numbers are big-endian. The whole file, header included, goes to 0x2a000000 and starts there.
2. **The rest over Sahara**, one session each: `rpm sbl2 dsp2 dsp3 dsp1 apps`. The modem asks for
   offsets and lengths. The host's hello repeats the modem's version and mode; the first spare
   word is 0 for an iPhone 5.
3. **Sessions of mode 0x100, Apple's own**, come between these:

   | Modem | Host |
   |---|---|
   | `a0` settings query | `a1`: 0, then 0x4943 (stay on HSIC) if the hello's sixth word is 3 or more |
   | `a2` ticket query, with the most bytes it takes | `a3` and `bbticket.der` |
   | `a5` hashes | `a6`: 1 |
   | `a4` end | Sahara's "done" |

   A 1 in `a1` erases the modem's settings, **calibration included**. The loader has no way to send it.

There is no `efs1.bin` to send, unlike on the SE.

### The loader

`device/apple/n41/modem/`. It reads `sbl1.mbn` and so on, and `bbticket.der`, from
`/data/vendor/modem`. They have to be the copies iOS keeps in
`/usr/local/standalone/firmware/Baseband/Mav5`: those are signed for the one phone, while the IPSW's
have an empty signature, which the loader refuses. The list above is from 8.4.1; other versions of
iOS may bring other programs.

```
modem-n41 --check     # only looks at the files
start modem-n41       # switches the modem on and sends them
dmesg | tail -50      # what it reports, next to its driver
modem-n41 --off
```

Android does not start it by itself. If something goes wrong, it switches the modem off again.
Afterwards the modem is 05c6:9034.

`modem/test/run.sh` tries it against a made-up modem. Both were written from the same reading of
Apple's code, so a misreading would not show.

**Back up the iOS partitions before erasing them.** Files like these cannot be downloaded again.
They are private: never in this repository, CI or a release.

## Android

Runs on the phone: the modem starts by itself, and Android reads its firmware version and sees the
network. With a SIM it registers, and pings pass over 3G
(by hand on the second port, then by Android itself). Two things to know:

- "Start network" (WDS 0x0020) is answered at once, and the connection is there some 3 seconds later;
  until then the settings are refused with error 15.
- Set the IP family (WDS 0x004D) first.
- The signal strength (NAS 0x0020) is left out of the answer unless asked for with TLV 0x10.

- `kernel/patches/0003`: `qmi_wwan` pairs each control interface with the data interface after it.
- `ril/`: the library `rild` loads. SIM, registration, signal, IMEI and one IPv4 data connection over
  QMI on `/dev/cdc-wdm0`. No calls, no SMS. `ril/test/run.sh` tries it against a made-up modem.
- `modem-n41` starts at boot. It needs the phone's own files: `scripts/modem-files.sh`.

## Steps

1. From iOS or its partitions: copy the signed programs and the ticket.
2. Kernel: power sequence, handshake and the reconnect after loading. Done.
3. Loader: all programs are accepted and QMI answers. Done.
4. Data in Linux first (`qmi_wwan` for the split interfaces), then an Android radio HAL (IRadio 1.x) over QMI.
5. SMS, then calls; calls also need the I2S1 voice path.
