# The iPhone 5's modem

The kernel can switch the modem on (`kernel/patches/0001-iphone5-modem-power.patch`). Nothing here
has been run on an iPhone 5 yet.

## What it is

Qualcomm MDM9615M, "Mav5". Orchard's kernel leaves it unclaimed. The nearest one that works is the
iPhone SE's Mav10 (MDM9625M): [linux#376](https://github.com/OrchardLinux/linux/pull/376) (open)
and [cellular-mav10](https://github.com/Yojx21/cellular-mav10) report LTE registration and mobile
data. Both phones' device trees call the modem `baseband,n41`, and both use HSIC (USB without the
cable), so the iPhone 5 should need the same kind of driver and loader.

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

## Firmware

`Mav5-8.02.00.Release.bbfw` in the IPSW: `sbl1 sbl2 rpm apps dsp1 dsp2 dsp3` and `restoresbl1`
(`.mbn`). The SE's has a different set, so its loader's image numbers do not simply carry over.

On the SE the host sends the images at every boot over Sahara with Apple's additions, plus files
made for that one phone: a ticket (`bbticket.der`), `efs1.bin` and calibration. Whether the Mav5
works the same way, or keeps part of this in flash of its own, is not known yet.

**Back up the iOS partitions before erasing them.** Files like these cannot be downloaded again.
They are private: never in this repository, CI or a release.

## Steps

1. From iOS or its partitions: find which per-phone modem files exist, and copy them.
2. Kernel: power sequence and handshake. Written; to be tried on a phone. Goal: the modem's boot
   ROM appears on USB, and Wi-Fi still works.
3. Loader: Sahara with the Mav5's image list. Goal: QMI answers.
4. Data in Linux first (`qmi_wwan`, `rmnet`), then an Android radio HAL (IRadio 1.x) over QMI.
5. SMS, then calls; calls also need the I2S1 voice path.
