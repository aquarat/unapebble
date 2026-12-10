# UNA Watch (unawatch)

## Overview

:::{div} board-card

```{thumbnail} images/watchface-tictoc.webp
```

:Board: `unawatch`
:SoC: ST STM32U5A5
:::

The UNA Watch is a modular smartwatch on an ST STM32U5A5. PebbleOS runs on it
in place of the stock UNA kernel, started by the stock bootloader, which stays
in flash with the shared libc of the stock kernel so that the stock firmware
can be put back.

The port runs the full firmware, on the gabbro platform of the Pebble Round
2: the SoC with its clocks, console, system timer, RTC, watchdog, RNG and CRC
unit, the buttons, the display, the haptics, storage on the eMMC and the
battery: its charger and its fuel gauge, and the motion and environment
sensors: the accelerometer, the magnetometer and the barometer, and the
GNSS receiver, with GPS workouts recorded on the watch and exported as FIT
files on a USB drive the watch shows (Linux; not macOS yet). Bluetooth runs on the BlueNRG-2's own stack: an Android phone with
Gadgetbridge pairs, sets the time and forwards notifications
({doc}`phone`, [](#unawatch-bluetooth)). The heart rate sensor has an open
driver and open algorithms, run on the watch, its readings on a wrist not
yet checked; see [](#unawatch-status). The first port, with its storage in the embedded flash,
boots on a watch, and so does the firmware with the storage on the eMMC,
started from the tether slot: it ran 11 minutes without a reset.

{doc}`hardware` describes the hardware as the stock kernel drives it, with
the sources of each detail.

## Photos

PebbleOS on a UNA Watch, started from the tethered stub's slot. The buttons
are Up and Down on the left, Select (also the power button) and Back on the
right; the bezel's START and STOP labels are the stock firmware's.

```{thumbnail} images/watchface-tictoc.webp
:title: The TicToc watchface.
```

```{thumbnail} images/launcher-settings.webp
:title: The launcher, charging on USB.
```

```{thumbnail} images/launcher-music.webp
:title: The launcher, scrolled.
```

```{thumbnail} images/launcher-watchfaces.webp
:title: The launcher, scrolled further.
```

```{thumbnail} images/launcher-battery-test.webp
:title: The launcher on the Battery test app.
```

```{thumbnail} images/fully-charged.webp
:title: Fully charged, plugged in.
```

```{thumbnail} images/health-prompt.webp
:title: The Health app, which asks for the phone app.
```

The tethered stub, which stands in for a debug probe (see {doc}`tether`):

```{thumbnail} images/tether-stub.webp
:title: The stub, connected over USB at high speed.
```

## Hardware

- **SoC**: ST STM32U5A5QJ, an Arm Cortex-M33 at 160 MHz with single-precision
  FPU and DSP extension, 4 MiB flash and 2.5 MiB SRAM, TrustZone off,
  confirmed on a watch. Some sources mention the STM32U595QI, with 2 MiB of
  flash, for early watches.
- **Clocks**: 16 MHz crystal (USB PHY only), 32.768 kHz external clock
- **Display**: 240 × 240 reflective colour memory-in-pixel LCD, 6 bits per
  pixel, on a parallel JDI/Sharp interface, with a frontlight
- **Storage**: 4 GB eMMC on SDMMC1
- **USB**: USB OTG high-speed on USB-C, with USB Power Delivery (STUSB4500)
- **Power**: NXP PCA9420 PMIC with charger, Maxim MAX17262 fuel gauge,
  200 mAh battery
- **Haptics**: TI DRV2625, and a buzzer
- **Bluetooth**: ST BlueNRG-2 module, on SPI1
- **GNSS**: Airoha AG3335M module, on LPUART1 at 921600 baud, powered by
  GNSS_EN (PG5)
- **Sensors**: Bosch BMI270 and BMM350, PixArt PAH8316LS heart rate,
  TE MS5837 pressure
- **Buttons**: four, Back (PD8), Up (PD4), Select (PD15, also the power
  button) and Down (PA5)
- **Debug**: SWD; the USART3 console (PC4, 921600 baud) on the USB-C
  connector, through a Type-C debug accessory

(unawatch-memory)=

## Memory

The stock bootloader starts the image at `0x08060000`, from the stack pointer
and reset vector there, provided the stack pointer is in SRAM, at or below
`0x20270000`. The flash below it is left alone. The embedded flash holds the
code and the system resources, no storage:

| Flash | Size | Contents |
| --- | --- | --- |
| `0x08000000`–`0x08027fff` | 160 KiB | Stock bootloader (`bootloader`) |
| `0x08028000`–`0x0805ffff` | 224 KiB | Shared libc of the stock kernel (`una-libc`) |
| `0x08060000`–`0x0827ffff` | 2176 KiB | PebbleOS (`code`) |
| `0x08280000`–`0x083fffff` | 1536 KiB | System resources (`system-resources`), read in place |

The board's partitions are in `boards/unawatch/unawatch.dts`, where `code` is
the rest of the flash, which the bootloader installs to;
`pebble/boards/unawatch.overlay` splits it between the code and the resources.
The image, `pebbleos_resources.bin`, is the code, erased flash up to
`0x08280000`, then the resources, about 3061 KiB in all, of the 3712 KiB the
bootloader takes. The code takes about 1617 KiB in a release build and 1649
KiB in a debug one, Moddable XS and the battery test included, leaving some
500 KiB; the resources take 885 KiB of their 1536 KiB. The images need the 4
MiB part, which the watch has.

The firmware takes SRAM1 to SRAM5 up to `0x2025dc00`. The 1 KiB above it is
the boot trace's record (`boot_trace`, see [](#unawatch-boot-trace)), and the
72 KiB above that, up to `0x20270000`, is where the stock kernel keeps its
crash dumps and logs across resets, a reserved memory region left alone.

### Storage on the eMMC

The storage is on the 4 GB eMMC, in the GUI region of UNA's layout, which
neither UNA's firmware nor its bootloader uses ({doc}`hardware`, sections 3.3
and 3.4). The board gives the flash its first 32 MiB, from 200 MiB into the
eMMC (`emmc_storage` in `unawatch.dts`), and `pebble/boards/unawatch.overlay`
lays it out, in offsets from there:

| Offset | Size | Contents |
| --- | --- | --- |
| `0x0000000` | 8 MiB | Free: the system resources of earlier builds |
| `0x0800000` | 4 × 8 KiB | `safe-firmware` (only protected), `mfg-info`, `tzinfo`, `shared-prf-storage` |
| `0x0900000` | 4 MiB | Core dumps (`scratch`), which take the 2424 KiB of RAM in use |
| `0x0d00000` | 512 KiB | Flash logs (`debug-db`), as large as they go |
| `0x1000000` | 16 MiB | Filesystem (PFS, `filesystem`) |

The bootloader does not touch any of it, so **settings, apps and logs survive
an install**, and a switch to the stock firmware and back.

The eMMC (`drivers/mmc/stm32_sdmmc.c`) runs on four data lines, at 40 MHz in
High Speed from the 80 MHz PLL1 Q, as the stock firmware does. Its supply,
EMMC_EN, is switched off once it has been idle for 2 s
(`CONFIG_MMC_IDLE_OFF_MS`) and on again by the next access: about 100 ms to
come up (36 ms for the supply, 42 ms of CMD1 busy), and the card's first
write after a power-up takes 110-125 ms, later ones 2-4 ms
(decision 261127-130125-03). The flash (`drivers/flash/mmc_nor.c` with `drivers/flash/blk_nor.c`)
has NOR semantics on the 512-byte blocks: a write reads its blocks, clears the
bits and writes them back before it returns, and an erase writes blocks of
0xFF. Writes are reliable writes, which a power loss leaves either done or not.
Nothing is held in RAM that a reset would lose; the 16 blocks last read or
written in part are cached for reads.

### System resources

The system resources come with the code, in the same `.ota`: the bootloader
writes them to `0x08280000` with the image, and the firmware reads them there
in place (`CONFIG_RESOURCES_IN_CODE_FLASH`, with `CONFIG_RESOURCES_IN_IMAGE`
and `CONFIG_MMAP_RESOURCES`), as the first port did. They are one bank, which
nothing writes: put bytes and the console's imaging have no resource bank to
write to. At boot the firmware checks their version and CRC; without them, as
after flashing `pebbleos.bin` alone, it logs the version it needs and powers
the watch off: there is no recovery firmware to go to, and a reset would only
start it again. Copying them from a `.pbpack` on the update drive
(`CONFIG_RESOURCES_FROM_VOLUME`), as earlier builds did, is no longer used.

## Boot

The bootloader jumps to the image with interrupts masked and its clocks and
peripherals as it used them. The SoC masks and clears every interrupt, resets
the bus masters that could still write to RAM, moves the system clock to
MSIS and turns the instruction cache on. The clock controller then selects
the SMPS and voltage range 1, and runs the CPU and every bus at 160 MHz from
PLL1 on MSIS at 48 MHz, with 4 flash wait states. The system timer is LPTIM4
on the 32.768 kHz clock; LPTIM1 and LPTIM3 are left to the display. Idle, the
CPU waits in Stop 2 (see [](#unawatch-power)).

At boot the board drives the enables of the buzzer, the GNSS, the reset of
the BLE module and, without its driver, the eMMC low; the barometer's LDO is a
regulator, which drives its enable low until the barometer's driver powers it. Debug
builds without the USB developer access drive USB_DAM (PB15) high to route
the USART3 console to the USB-C connector
(`CONFIG_BOARD_UNAWATCH_CONSOLE_DAM`); with it, the console is on USB and
USB_DAM stays low, as the stub has it (decision 261127-134824-03).

The firmware draws the boot splash, the logo and a progress bar, from the start
of main() until the watchface: UNA's bootloader does not. While the first boot
formats the file system the splash says so, fills the bar with the format's
progress and asks not to press any buttons; the format feeds the task
watchdog at each step (decision 261210-134541-01).

The firmware leaves the rails of the PCA9420 PMIC alone: the ones the display
and the haptics need are on in its power-on mode, as the bootloader, which
drives the display too, runs on them ({doc}`hardware`, section 4.2). It only
configures the PMIC's charger (see [](#unawatch-battery)). The stock firmware
also sets its ON-key long press, on Select, to 16 s, which the PMIC keeps
until it loses power.

(unawatch-battery)=

## Battery and charging

The 200 mAh cell is charged by the PCA9420's linear charger
(`drivers/charger/pca9420.c`) and measured by the MAX17262 fuel gauge
(`drivers/gauge/max17262.c`), both on I2C1; the battery service takes the
percentage from the gauge (`CONFIG_BATTERY_SOC_GAUGE`). The stock firmware
charging to 4.40 V says the cell is a 4.4 V (LiHV) one. PebbleOS charges it to
4.36 V, which the charger's 0.75% accuracy keeps at or below 4.393 V, never
above what the stock firmware asks, for about 1 to 2% of the capacity; exactly
4.40 V is a devicetree change away. The charge is set for the cell's life
rather than its last few percent:

| | PebbleOS | Stock firmware |
| --- | --- | --- |
| Charge current | 100 mA (0.5C) | 150 mA |
| Charge voltage | 4.36 V | 4.40 V |
| Termination | 14 mA, 6.4 min top-off | 10 mA, 19.2 min top-off |
| Pre-charge, dead battery | 8 mA, 4 mA | PMIC defaults |
| Safety timers | 5 h fast, 30 min pre-charge | 9 h fast |
| Recharge | 240 mV below the charge voltage | 140 mV |
| Charge temperature | 0 to 45 degrees C at the gauge, 3 degrees of hysteresis | stops above 45 degrees C ambient or 55 at the gauge |
| Input current limit | 255 mA | 255 mA |

The gauge runs the stock firmware's EZ model, register for register, for a
cell charged above 4.25 V (ModelCFG.VChg = 1). The model is loaded only after
a power-on reset of the gauge or when its registers hold another model, so
switching firmware keeps what it learned of the cell. Charging starts off at every boot
and is allowed once the gauge reads a temperature in range; a gauge that
cannot be read keeps it off. Unplugged, the watch shuts down below 1% or at
an averaged 3.35 V, as the stock firmware does; it shows 5% until the gauge
first answers. `CONFIG_CHARGER_PCA9420_CHARGE_LIMIT_MV` stops the charge short of
full, at a lower voltage, for a longer life still, 4100 for about 75 to 80%.
The charge voltage holds while PebbleOS runs: whether a watch that is off
charges, and to what, is not known yet.

The interrupt of the PMIC, on PG7 with the STUSB4500's alert, reports plugging
in and out; the battery service also polls every 30 s plugged in, 60 s
otherwise. The STUSB4500 is left on its factory configuration. The reasons for
each value are in the [decision log](decisions/index.md), from
261126-173552-01.

## Battery capacity test

The **Battery test** app measures the charge the cell gives from a full
charge, to 4.36 V, to the low battery power-off at 3.35 V, its usable
capacity, and the
charge it takes back. It counts with the gauge's coulomb counter (QH, 0.5 mAh a
count) and, as a cross-check, an integral of the gauge's averaged current;
both are shown. It samples on the battery service's polls, a minute apart,
logs to the filesystem on the eMMC and carries on across the power-off, so it
keeps running when the app is closed. It only reads the gauge and the
charger: the charge voltage and the charger's protections stay as they are.
`CONFIG_BATTERY_TEST`, on for the watch only.

To run it:

1. Open **Battery test** and press Select to start. Plug the watch in; the
   test waits for the charger to end the charge (14 mA, then the 6.4 minute
   top-off). From empty, about 2.5 to 3 hours at 100 mA.
2. When it shows **Full**, choose the load with Select: **Normal** (the
   watch used as usual; close the app) or **Heavy** (frontlight on and the
   CPU busy 40 ms in 50, only while the app stays in front). Unplug: the
   discharge starts at the unplug. It runs until the watch powers itself off
   at the low battery level, as usual: days with the normal load (1 mA
   lasts about 8 days of a 200 mAh cell), hours with the heavy one. The
   heavy load stops at 2%, when the app is left, or when plugged in. Plugging
   in ends the discharge; one that did not reach empty is marked so.
3. Plug in and hold the power button to power on. The test resumes, records
   the discharge from its last samples and logs the recharge until the charge
   ends, another 2.5 to 3 hours.
4. The results stay on screen, and in `battery test status`, until a new
   test (hold Select) or `battery test cancel`.

The results: **Out**, the charge delivered from full to the power-off, by
QH and by the integral (sum), the time and the average current, the
temperature range and the load (Normal, Heavy or Mixed); the same as
percentages of the 200 mAh of `main.h` and the 280 mAh a comment in
`Pmic.cpp` gives; **In**, the charge put back from the end of the discharge,
including what the watch used while off; the gauge's FullCapRep and
FullCapNom at the end, what it learned, with their values at the first full
in brackets, its design capacity and its cycle count. QH and the sum should agree within a few percent under the heavy
load; a reset of the gauge in between is reported, the sum standing in for
it.

In the shell (debug builds):

| Command | |
| --- | --- |
| `battery test status` | The phase or the results, the log's size, the charge bridged over gaps by QH |
| `battery test log` | The log, as CSV |
| `battery test start` | Start a new test |
| `battery test cancel` | Cancel the test and delete its log and results |

The CSV has a line a sample (every second or fourth one once the log of
8192 records has filled and been thinned out): `time` (UTC seconds),
`v_mv`, `avg_v_mv`, `i_ua` and `avg_i_ua` (positive discharging),
`soc_cpct` (RepSOC in hundredths of a percent), `repcap_uah`,
`fullcaprep_uah`, `qh` (raw count), `temp_mc`, `flags` (1 plugged in, 2
charge done, 4 empty, 8 heavy load on, 16 QH reset), `phase` (1 charge, 2
full, 3 discharge, 4 recharge, 5 done), `loads` (seen in the discharge: 1
normal, 2 heavy), and `out_uah` and `sum_uah`, the charge out of the battery
since full by QH and by the integral. The reasons are in the decision log,
from 261126-190847-01.

(unawatch-power)=

## Power

PebbleOS's kernel is tickless: when nothing runs, the CPU waits in the
deepest idle state no driver blocks that is worth entering before the next
timeout. On the STM32U5 that is Stop 2 (`soc/st/stm32u5/idle.c`, decision
261127-153346-01): every clock but the LSE and the LSI stops, the SRAMs are
kept, and LPTIM4, the system timer, and the VCOM's LPTIM1 and LPTIM3 run on
in the SmartRun domain; the timer, the buttons and the PMIC wake the CPU,
which then relocks PLL1. The CPU stays in Sleep, on PLL1, while the USB is
powered (with the developer access connected), during an I2C transfer and
during an eMMC power-up or transfer. `sys cpustats` gives the time in each
state since it was last asked, and what blocks each.

### Measured draw

Measured on a watch on its fuel gauge with `power measure` (decision
261127-150636-01): plugged in, the charger's input suspended so that the
system runs from the battery, the USB developer access held off but where
said, a debug build from the tether slot, the battery at 4.38 to 4.40 V and
30 degrees C, windows of 5 to 10 minutes. The gauge's Current, sampled every
2 s, has a spread of about 4 mA whatever the load, so a 10 minute mean is
good to about 0.25 mA; its AvgCurrent and, over long windows, its coulomb
counter agree with it.

| State | Sleep only (before) | Stop 2 |
| --- | --- | --- |
| TicToc, a minute-tick face, display static | 5.9 to 6.0 mA, 99% in Sleep | 0.9 to 1.0 mA, 98% in Stop 2 |
| Launcher, static | 6.3 mA | |
| TicToc, the eMMC kept powered and idle (`CONFIG_MMC_IDLE_OFF_MS=0`) | | 0.9 to 1.1 mA: the idle card is below what the gauge resolves |
| An animation (Bouncing Box demo, about 15 frames a second) | | 10.5 mA, CPU 100% busy |
| USB developer access connected, at high speed | 17.0 mA (launcher) | 19.1 mA (TicToc): Stop blocked by the USB |
| TicToc, the GNSS receiver searching indoors, every constellation on L1, its sleep locked (the default) | | 10.0 to 10.4 mA, 97% in Stop 2 |
| The same, the receiver's sleep unlocked (`gnss pair PAIR382,0`) | | 9.2 mA, 97% in Stop 2 |
| The same, GPS alone (`gnss pair PAIR066,1,0,0,0,0,0`), its sleep locked | | 7.9 to 8.9 mA, 97% in Stop 2 |
| The same, every constellation on L1 and L5 (PAIR104,1), its sleep locked | | 15.6 to 17.5 mA, 96% in Stop 2 |
| TicToc, the GNSS receiver off again | | 0.8 mA |
| The sensors' drivers in, the BMI270 at 50 Hz for shakes, the BMM350 suspended, the barometer powered (5 min, the face as left) | | Current 1.36 mA (sd 3.6 mA), AvgCurrent 0.91 mA, 98% in Stop 2 |
| As above, the accelerometer streaming at 25 Hz in batches of 125 (`imu accel stream`), an interrupt every 5 s | | Current 0.96 mA (sd 5.4 mA), AvgCurrent 0.89 mA, 96% in Stop 2 |
| The watchface, Bluetooth on the fake controller (`CONFIG_NIMBLE_HCI_FAKE=y`), the GNSS off, before the sensors' drivers | | 0.8 mA (AvgCurrent; Current 1.4 mA) |
| The same, Bluetooth on the BlueNRG-2, advertising connectable every 20 ms (the first 5 minutes after a boot) | | 2.1 mA (Current 1.9 mA) |
| The same, advertising every 1022 ms (after those 5 minutes) | | 1.0 mA (Current 1.2 mA) |
| Bluetooth on the chip's own stack (ACI), bonded, advertising to reconnect every 1022 ms, empty payload | | 0.81 mA (Current 1.24 mA), 97.9% in Stop 2 |
| The same, connected to a BlueZ central, idle, at 60 ms with a latency of 4 (PebbleOS's request, granted) | | 0.79 mA (Current 1.21 mA), 98.3% in Stop 2 |
| The same, airplane mode: the chip held in reset | | 1.01 mA (Current 1.32 mA), 97.2% in Stop 2 |
| The same, discoverable, advertising every 20 ms with the discovery payload (`bt pairable`) | | 1.77 mA (Current 1.91 mA), 97.5% in Stop 2 |
| The same, advertising to reconnect every 1022 ms, a 12-minute window | | 0.66 mA (Current 0.81 mA, 346 samples), 97.9% in Stop 2 |
| Run recording (Sport app): the receiver searching indoors, its epochs replayed as fixes on a route (`gnss replay`), the data screen redrawn each second, the journal written every 10 s (5 min) | | AvgCurrent 11.7 mA, coulomb counter 13.3 mA; Current 18.4 mA (sd 17.9 mA) |
| The heart rate sensor's driver in, the sensor off (5 min, the watch face down on the desk) | | Current 0.83 mA (sd 5.0 mA), AvgCurrent 0.73 mA, 98.0% in Stop 2, CPU running 1.2% |
| The sensor sampling continuously, as in a workout (`ppg run hr`): 20 Hz, the green LEDs at the DAC the chip chose on the desk (92 of 255), the HRM manager's accelerometer feed (5 min) | | Current 1.25 mA (sd 5.2 mA), AvgCurrent 1.91 mA, 88.6% in Stop 2, CPU running 10.3% |
| The accelerometer streaming alone as the HRM manager takes it, 25 Hz in batches of 4 (`imu accel stream 400 40000 4`, 5 min) | | Current 1.46 mA (sd 5.0 mA), AvgCurrent 1.39 mA, 91.6% in Stop 2, CPU running 7.0% |

The heart rate figures (2026-11-30, a debug slot build, `hrm plugged allow`)
put continuous sampling at 0.4 to 1.2 mA over the sensor off: the gauge's
Current and AvgCurrent disagree by that much over 5 minutes. Most of it is
not the sensor: the driver's own work is about 30 ms a second, mostly I2C
with the CPU asleep, of which the algorithms take 5 to 6 ms, while the
accelerometer feed alone, which the HRM manager asks for at 25 Hz in
updates of 4 samples, keeps the CPU running 7% of the time and reads as
much as the whole. Health samples every 10 minutes by default for at most
60 s, stopping at 10 confident readings (about 20 s worn) or after 40 s
with none: about 3 to 7% of the time, so 0.01 to 0.08 mA on average. On a
wrist the chip may choose another LED current than on the desk, which these
figures do not cover.

The Bluetooth figures are of 5-minute windows after 30 s, the gauge's
AvgCurrent first: its Current, sampled every 2 s, had a spread of about
5 mA, which the 20 ms advertising pulses add to. Advertising at 20 ms costs
about 1.2 mA, at 1022 ms about 0.15 mA, which is at the limit of what the
gauge resolves; the chip transmits at its default 8 dBm, as the stock
firmware sets it. On the chip's own stack (decision 261128-081601-02),
advertising every second, connected idle and Bluetooth off all read 0.8 to
1.0 mA: the differences are below what the gauge resolves over 5 minutes,
the airplane-mode window reading highest. The chip's stack costs nothing
measurable over the HCI controller it replaced. Advertising every 20 ms
for discovery costs about 1.1 mA over the 0.66 mA of the 12-minute window of
advertising every second (2.1 mA with the HCI controller).

The GNSS figures are of 3 to 4 minute windows (8 minutes for the default),
the gauge's Current and AvgCurrent, which differ by up to 2 mA there: the
receiver's draw swings with its bursts (a spread of 6 to 9 mA). It was
searching each time, indoors, with at most 4 satellites in view, which draws
more than tracking would; outdoors with a fix it should be less. With the
USB connected the CPU stays out of Stop, as it does without the receiver.

The tethered stub draws 31.5 mA: it polls, with the USB at high speed and
the frontlight on. A frame costs about 0.6 mA s (63 ms of CPU), so a second-tick face would
draw about 1.6 mA, estimated from the animation rather than measured: no
built-in face ticks every second.

### Battery life

On the 200 mAh of UNA's `main.h` (280 mAh by a comment in `Pmic.cpp`),
from the draws above:

| | Draw | 200 mAh | 280 mAh |
| --- | --- | --- | --- |
| Minute-tick face, idle, before | 6 mA | 1.4 days | 1.9 days |
| Minute-tick face, idle, Stop 2 | 1.0 mA | 8 days | 12 days |
| Second-tick face (estimated) | 1.6 mA | 5 days | 7 days |
| USB developer access connected | 17 to 19 mA | 11 hours | 15 hours |
| Recording a workout, the receiver searching (measured indoors) | 12 to 13 mA | 15 to 17 hours | 21 to 23 hours |

Use of the watch adds to it: an animation draws 10 mA, and the frontlight,
not measured, more.
A slot build forces the developer access on (`CONFIG_DEV_USB_FORCE`), so on
battery it keeps the USB powered and stays out of Stop, unless it is also
built with `CONFIG_DEV_USB_FOLLOW_VBUS`, as the field test's image is
({doc}`field-test`, decision 261130-134442-02); an installed debug
build follows VBUS, and a release build has no USB.

Where the rest of the 1 mA goes is not known yet: the CPU in Stop 2 should
take tens of microamps, so most of it is the board (the PMIC's regulators,
the panel, the modules' standby). The next wins are there, and in the
display, whose frames are clocked out on the CPU for 63 ms each.

(unawatch-bluetooth)=

## Bluetooth

Bluetooth runs on the stack of the BlueNRG-2 itself, its host included,
driven through ST's ACI over the chip's SPI protocol (decision
261128-081601-01). PebbleOS's Bluetooth layer is the upstream one, written
on NimBLE's host API; in this build that API is provided over the ACI by
`third_party/nimble/aci` instead of NimBLE's host (`NIMBLE_ACI_BLUENRG2`,
decision 261128-081601-02):

- **The link** (`link.c`, on `transport/bluenrg2_spi.c`): one thread owns
  the SPI, at 1.25 MHz on SPI1. Commands are synchronous; events go to
  NimBLE's host thread, where PebbleOS's callbacks run as with NimBLE.
- **Start and stop** (`hs.c`): the chip is held in reset while Bluetooth is
  off and restarted at each start (2.2 s), which gives it a fresh GATT
  database; then GATT and GAP init, the event masks, the device name, the
  services, the address.
- **GATT server** (`gatts.c`, `gatts_map.c`): PebbleOS's service tables are
  added to the chip, which gives the handles; they are written to each
  `val_handle` and mapped back to the access callbacks. Reads reach the
  callbacks through the chip's read-permit requests, writes through its
  write-permit requests or, for writes without response alone, its
  attribute-modified events; CCCD writes become subscribe events;
  notifications and indications go out with `aci_gatt_update_char_value_ext`.
  The chip has about a kilobyte for every value: characteristics that carry
  data get the 217 bytes its ATT MTU of 220 holds, those that are read their
  value's length or 20 bytes.
- **GATT client** (`gattc.c`): NimBLE's procedures, one at a time per
  connection, as the chip runs them.
- **GAP and security** (`gap.c`, `store.c`): advertising as HCI LE
  commands, connections, parameter updates over L2CAP; the chip's security
  manager set from NimBLE's configuration (LE Secure Connections only,
  MITM, display yes/no, bonding), its numeric comparison given to PebbleOS
  as NimBLE's passkey event. The chip keeps the bonds (up to 12, in its
  stack's data page) and gives none of their keys out: PebbleOS's store
  keeps a record per bond, written at pairing, deleted with the chip's
  bond, and reconciled with the chip's list at each start.

The watch's address is the module's static random address at config 0x80,
`CD:CE:E6:EC:45:CE` on this watch (decision 261128-100132-02). The SPI
driver keeps CFG1's CRCSIZE at its reset value: below it, an erratum of the
SPI cuts the last byte of each transfer to its two low bits, which first
showed here (decision 261128-100132-01).

On the watch, with a BlueZ central (BlueZ 5 on the development host, a
Python client on bleak):

- The host synchronises at each boot, adds PebbleOS's Device Information,
  Pebble Pairing, Battery and reversed PPoGATT services, and advertises.
- The central discovers them, reads the device information, battery level
  and connectivity status, writes the pairing trigger, subscribes to the
  reversed PPoGATT and Battery notifications.
- Pairing by numeric comparison, confirmed on the watch with Up: the bond
  is kept by the chip, in PebbleOS's store and its PRF store, and the
  central reconnects encrypted, before and after the watch restarts.
  Pairing again over an existing bond works.
- The Pebble protocol over reversed PPoGATT: the central's reset request,
  the session opened (version 1, windows of 25 and 18), a WatchVersion
  request answered with the firmware's version, a ping answered.
- The Pebble protocol over forward PPoGATT, with BlueZ hosting the phone's
  PPoGATT service: the watch, as GATT client, finds it, reads its meta
  characteristic, subscribes, sends its reset request and opens the
  session; the same requests are answered. Its first large write without
  response waited 2 s for its Command Complete and was sent again; the
  next ones got insufficient resources (`0x64`), which PPoGATT retries.
- Connection parameters: PebbleOS asks for 15 ms, then 45 to 60 ms with a
  latency of 4, and BlueZ grants both.
- Rate from the watch over PPoGATT, version replies with 4 asked at a time:
  14 kB/s through the watch's service, 13 kB/s through the phone's, once
  notifications and writes without response wait for the chip's transmit
  pool (`aci_gatt_tx_pool_available_event`) instead of failing to their
  callers' 20 to 200 ms retries (1.5 kB/s before).

With a phone: Gadgetbridge 2026.11.1 (F-Droid) on a Pixel 6a, Android 17
(`tools/una/ble/phone.py`); {doc}`phone` is the user's guide:

- Found in its discovery as `Pebble 45CE`, paired by numeric comparison,
  the code confirmed on both sides; the HCI snoop log shows the watch's
  security request, LE Secure Connections with MITM and bonding, and the
  chip distributing its identity address `CD:CE:E6:EC:45:CE`.
- Gadgetbridge hosts the forward PPoGATT service: the session opens, the
  phone app's version comes (`is_system=1, plf=0x2`), the watch's clock is
  set from the phone, its battery level shows in Gadgetbridge.
- Notifications posted on the phone, its screen off, reach the watch's
  notification store, five of five one second apart.
- After a restart of the watch, Gadgetbridge reconnects, encrypted with the
  bond, and the session opens again within 2 s.
- Gadgetbridge's *Take Screenshot*: 66 kB from the watch in 5.4 s (12 kB/s).
  Its test call shows the call screen, its test notification the
  notification.
- The chip's own restart (its reset pulsed under PebbleOS, through the
  tether) and a host reset (`bt host_reset`) are recovered: the host resets,
  the chip is set up again in about 4 s and the phone reconnects. A bonded
  peer's subscriptions, which the chip keeps, are read back
  (`aci_gatt_read_handle_value` on each CCCD) and given to PebbleOS as
  restored, as NimBLE does.

Not tested yet: ANCS and AMS against a real iPhone (their discovery,
reads, writes and notifications are the paths the PPoGATT client takes),
the Core Devices Pebble app, and with Gadgetbridge screenshots, the app
manager and app messages. The NimBLE host on the chip as
an HCI controller (`NIMBLE_HCI_BLUENRG2`) stays, but passes no data
(decision 261127-204244-01); `CONFIG_NIMBLE_HCI_FAKE=y` puts the fake
controller back.

## Display

The 240 × 240 memory-in-pixel panel shows the centre of the 260 × 260
framebuffer of the gabbro platform, so that apps for the Pebble Round 2 run
unchanged, losing a 10 pixel ring at the edge; a platform of its own would
need apps built for it. The display is `jdi-parallel-gpio`
(`drivers/display/jdi_gpio.c`): the CPU clocks every frame out on the GPIO
as the stock firmware does, the panel turned a quarter round, with the
timings of the stock driver. A frame takes 63 ms of CPU, every update the
whole frame, clocked out by a thread of the driver, `Display`, at the
background work queue's priority, so that animations take only the CPU left
over (decision 261127-130125-01): clocked on KernelMain, the charging
animation starved SysWorkq until the task watchdog reset the watch. The panel, `sharp,ls012b7dd06a` on the memory-in-pixel
panel driver, takes its VCOM from LPTIM1 (FRP) and its inverse from LPTIM3
(XFRP), at 30.7 Hz on the LSE. The frontlight is on PF3, on or off.

## Buttons and haptics

| Button | Pin | Key |
| --- | --- | --- |
| Bottom right | PD8 | Back |
| Top left | PD4 | Up |
| Top right, power | PD15 | Select |
| Bottom left | PA5 | Down |

Back and Select held for 5 s reset the watch at once, whatever runs as long
as PebbleOS's timers do (`pebble/system/reset_keys.c`, decision
261127-134824-08); a slot build then starts the tether stub. With Up held as well, PebbleOS
asks for its recovery firmware, which the UNA bootloader does not have: the
watch just resets. Holding Back quits the app, as on every
Pebble. The DRV2625 on I2C1 drives the ERM in real-time playback, open loop,
at the stock firmware's voltages.

(unawatch-gnss)=

## GNSS

The AG3335M (`drivers/gnss/ag3335.c`) is a GNSS class device, child of
LPUART1, which the location service and the sport apps use (see
[](#unawatch-workouts)). Off, its supply is cut
(GNSS_EN low), the UART's clock gated and its pins analog. Started, the
driver powers it, waits for its `$PAIR001,002,0`, and sets it up as UNA's
firmware does: system sleep locked, L1 only, a hot start (decision
261127-194525-02). Each burst of NMEA, once a second, makes an epoch: fix
quality, UTC time, position, altitude, speed, course, HDOP, satellites used
and in view. The UART receives in Stop 2: MSIK keeps running for it, its
first character wakes the CPU, GPDMA1 takes the burst, and the CPU goes back
to Stop when the line is idle (decision 261127-194525-01). The receiver's
findings are in {doc}`hardware`, section 2.6.1.

In the shell (builds with one):

| Command | |
| --- | --- |
| `gnss on`, `gnss off` | Start the receiver at 1 Hz, stop it |
| `gnss status` | The driver's state, the receiver's firmware, bytes and sentences received by type, bad lines, overruns, epochs, satellites with a signal and the strongest, time to first fix, the last epoch |
| `gnss pair PAIRnnn,...` | Send the running receiver a PAIR command and print its result and answer, e.g. `gnss pair PAIR067` (constellations); only commands that set the running receiver or query it, none that writes its flash |
| `gnss replay on`, `gnss replay off` | While on, report each epoch of the running receiver as a 3D fix one second further along the simulator's route, a 3.1 km loop, with the receiver's time: for testing the sport apps indoors (`CONFIG_GNSS_REPLAY`, not in release builds; off at every start) |
| `gnss` | The last epoch, in short |

`CONFIG_GNSS_AG3335_DUAL_BAND` adds L5, `CONFIG_GNSS_AG3335_SLEEP` unlocks
the receiver's system sleep. The receiver's requests for time and location
aiding are not answered yet; setting the RTC from its time is proposed
(decision 261127-194525-04).

(unawatch-workouts)=

## Workouts

**Run**, **Walk** and **Bike** in the launcher record GPS workouts on the
watch, with no phone (`pebble/apps/system/sport`, decisions from
261128-092921-01). Position, speed and distance come from the GNSS receiver,
elevation from the barometer calibrated on the first good GNSS altitude
(or from the GNSS without it), steps and cadence from the accelerometer
through Health while its activity service runs. That service waits for the
clock to be set, which without a phone only the GNSS does: the location
service sets it from the receiver's time whenever no workout runs (decision
261128-103913-01), on a sport's ready screen once the receiver has the time.
Until then (the watch here read 2010) there are no steps or cadence, and
workouts are named by the wrong clock, while their FIT files take the GNSS's
time once the receiver gives one. Heart rate comes from the wrist's sensor,
through the HRM manager and the workout service, and from a Bluetooth chest
strap at the same time. The workout service subscribes
to the sensor itself while a workout runs or a sport app is open, so the
wrist's rate reaches the workout with Health's tracking off and shows on the
ready screen, and it then ignores the activity service's heart rate events,
which carry the same readings (decision 261201-084824-01). Both are
recorded, the strap's is shown while it has contact (decisions 261130-110613-01 to -03,
[](#unawatch-heart-rate-straps)). Each workout
is kept on the watch and can be downloaded as a FIT activity file,
which Strava, Garmin Connect, intervals.icu and the like import.

How to record a workout and download it is in {doc}`workouts`, with
screenshots. In short: Select starts, pauses and saves, Back closes a lap, Up
and Down change the screen; a workout cut short by a restart is kept, and
offered for resuming within 30 minutes. Plugged into a computer, the watch
shows a read-only USB drive of the saved workouts as FIT files, computed as
the computer reads it (`pebble/services/usb_drive`, `lib/vfat`, decision
261128-142600-01): Linux shows it, macOS not yet. `tools/una/workouts.py`
lists the workouts and downloads them over the USB developer access of debug
builds (decision 261128-095312-01).

### On the watch

Each workout is a journal in the filesystem on the eMMC, `/wk<start>.<n>`
(<start>, the watch's clock at the start in hex), in segments of 1024
records of 32 bytes, about 115 KiB an hour, and a summary `/wk<start>.s`
once closed (decision 261128-092921-02). Every record carries a CRC; a
reader stops at the first one not written and skips a damaged one. Samples
are written every 10 s (`CONFIG_APP_SPORT_FLUSH_S`), events at once, and
what is buffered at any orderly restart or power-off, the low-battery one
included. The 30 newest workouts are kept (`CONFIG_APP_SPORT_MAX_ACTIVITIES`),
older ones deleted when a new one starts or when the filesystem runs short;
a workout ends after 24 h. The FIT files are encoded from the journal when
downloaded, by an encoder of this project's own (decision 261128-092921-03),
checked against the public decoders fitdecode and fitparse in the unit tests
(`test_sport_fit`, `test_sport_recorder`, `test_sport_fit_decode`). Their
times are the GNSS's UTC when the receiver gave it, the watch's clock
otherwise (decision 261128-092921-05).

The receiver is on only while a sport's ready screen acquires and while a
workout records (decision 261128-092921-04).

In the shell (debug builds):

| Command | |
| --- | --- |
| `workout list` | The workouts, oldest first: id, sport, state, UTC start, whether the GNSS gave it, elapsed and timer seconds, metres, laps |
| `workout info ID` | Its journal: records by type, damaged, where it ends, times, distance, fixes, laps, restarts |
| `workout fit ID [OFFSET [LEN]]` | Its FIT file, or a range of it, as base64 lines (`D offset data`) and an end line (`E id size offset bytes crc32`), what `workouts.py` reads |
| `workout close ID`, `workout delete ID` | Close an unfinished workout from its journal; delete one |

(unawatch-heart-rate-straps)=

### Heart rate straps

The watch is the central to a strap with the standard Heart Rate Service
while it stays the phone's peripheral, on the chip's own stack, which takes
both roles (decision 261130-110613-02; two connections). The
`pebble/services/hr_strap` service remembers up to four straps in
`/hrstraps`, and while a Sport app is open looks for them, quickly for 30 s,
then every 1.28 s, connects to the first heard, subscribes to its
measurements and keeps the rate, the sensor contact bit and the RR intervals;
a strap taken off, which stops advertising, is looked for again until the app
closes (decision 261130-110613-03). Up on a sport's ready screen pairs one.

The journal keeps the wrist's and the strap's rate in every sample, and the
RR intervals in records of their own; the FIT file has the rate shown as
`record.heart_rate`, both rates as the developer fields `wrist_hr` and
`strap_hr` of every record, and the RR intervals as `hrv` messages (decision
261130-110613-01). Health's heart rate stays the wrist's. The Sport apps and
the Workout app run one workout at a time, and say so (decision
261130-110613-04); a Sport workout reaches Health without its auto-paused
time and without the "way to go" notification (decision 261130-110613-05).

| Command | |
| --- | --- |
| `hrstrap` | The state: off, searching or connected, the strap, its rate and contact |
| `hrstrap scan [passive]`, `hrstrap scan stop`, `hrstrap found` | Scan (active, or passive: listening only) and list what was heard, Heart Rate Service first |
| `hrstrap list`, `hrstrap remember N`, `hrstrap forget N` | The straps remembered; remember the Nth heard; forget one |
| `hrstrap add ADDR TYPE [NAME]`, `hrstrap hold on\|off` | Remember an address; look for the straps without an app |
| `hrstrap inject BPM [CONTACT [SECONDS]]` | A made-up reading (contact 0 unsupported, 1 no, 2 yes), for tests without a strap |

### Across firmware updates

The journals are in PebbleOS's filesystem, in the eMMC's GUI region, which
an `.ota` install, the bootloader and the stock firmware leave alone (see
[](#unawatch-memory) and {doc}`hardware`, section 3.4), so workouts survive
installs, downgrades and a round trip to the stock firmware. Each segment and
summary carries a magic, a format version and its record size: a firmware
reads only the versions it knows, and lists and leaves the others. A firmware
without the sport apps ignores the files. What would lose them: PebbleOS
formats its filesystem when it cannot mount it at boot; a future UNA
bootloader or firmware that used the GUI region; deleting them, or the
retention above.

## Power off

The watch powers off through its bootloader: power-off sets backup register
3 (`RTC_BKP_DR3`) and resets the SoC, and the bootloader, seeing it, powers
the watch off again unless the power button is held. The power button has to
be released first, which power-off waits for. Holding it powers the watch on.

## Building

In the build container ({doc}`/getting_started/index`, `docker/README.md`):

```shell
BOARD=unawatch BUILD_DIR=build-una-fw docker/build.sh -DCONFIG_RELEASE=y
python3 tools/una/pack_ota.py build-una-fw/pebbleos_resources.bin --max-size 0x3a0000 \
    -v "$(git describe --tags --always)" -o unapebble.ota
```

or `pbl configure --board unawatch -DCONFIG_RELEASE=y && pbl build`. The
build writes `pebbleos.bin`, the code, `system_resources.pbpack`, the
resources, and `pebbleos_resources.bin`, the two at their addresses, which is
what gets packed. The packer takes up to 3712 KiB, the end of the 4 MiB
flash, its default.

### CI and releases

Development happens in a Forgejo repository, which push-mirrors every branch
and tag to [GitHub](https://github.com/aquarat/unapebble). GitHub is read-only:
the mirror overwrites anything pushed or merged there (decision
261127-144548-03).

- **Forgejo**: `.forgejo/workflows/unawatch.yml` builds the release firmware
  and the tether stub on each push to main, `v*` tag and `test-*` tag, and
  publishes the `.ota`, ELF, HEX, log dictionary, tether files and
  `SHA256SUMS` as the rolling prerelease `unawatch-latest`, a release per `v*`
  tag and a prerelease with the test images per `test-*` tag (see
  [](#unawatch-test-builds)). Forgejo
  runs only `.forgejo/workflows` when it exists, never `.github/workflows`.
- **GitHub**: `.github/workflows/unawatch.yml` builds the same with the same
  `docker/setup.sh`, on pushes to any branch and on pull requests, and
  publishes GitHub Releases on the tags the mirror pushes, never moving one:
  the prerelease `unawatch-latest` when Forgejo moves that tag after its
  build, so both rolling releases are of the same commit, a release per
  `v*` tag (decision 261127-144548-02) and a prerelease per `test-*` tag. Each run keeps the `.ota` with its
  `SHA256SUMS` as the artifact `unapebble_unawatch_<version>`, and the
  release's full set as `..._debug`, for 90 days; its summary links them
  (decision 261130-171725-01). Upstream's builds of its own boards and its
  unit tests run there too (decision 261127-144548-01).

To make a release, tag a commit of main in the Forgejo repository and push the
tag; both CIs build it and publish the release, GitHub's once the mirror has
pushed the tag there:

```shell
git tag -a v4.47.0-una.1 -m "UNA Watch firmware v4.47.0-una.1"
git push origin v4.47.0-una.1
```

The name is the upstream version the port is based on, then `-una.` and a
number that counts up (decision 261208-121700-01). The tag must be annotated
(`-a`): the firmware takes its version from annotated tags only, and the
workflows refuse another. Push it on its own, not along with upstream's tags:
GitHub starts no workflow when more than three tags arrive at once.

(unawatch-test-builds)=

### Test builds

A test build is a prerelease, never marked latest, of any commit, on Forgejo
and on GitHub: to test a change, or a problem a user reports, on a watch
without a release. Push a branch with the commit to Forgejo, then a
lightweight `test-` tag on it, on its own:

```shell
git tag test-first-boot-1
git push origin test-first-boot-1
```

The tag must be lightweight: the firmware takes its version from annotated
tags, which `tools/gitinfo.py` accepts only in the `v` form, so an annotated
`test-` tag fails the build. Lightweight, the firmware's version is the last
release's with the commits since, e.g. `v4.47.0-una.1-5-g1234abcd`. Delete
test tags and their prereleases once done with them.

Besides the release's files, a test build carries, from
`tools/una/test_images.sh`, each `.ota` with its ELF:

| File | What it is |
| --- | --- |
| `unapebble_traced_*.ota` | The release build with the boot trace on the boot path ([](#unawatch-boot-trace)) |
| `unapebble_firstboot_*.ota` | The traced build, formatting the file system at every boot (`CONFIG_FS_PFS_FORMAT_AT_BOOT`), as at a watch's first: **every start erases everything** |
| `unapebble_lab_*.ota` | The Lab ([](#unawatch-lab)), which opens on the last boot's trace; it has no charger driver |

Each installs through the bootloader menu like a release ({doc}`install`),
one `.ota` on the drive at a time.

**A watch's first start.** A new watch formats its 16 MiB file system on the
eMMC at the first boot, about 30 s; a factory reset does not recreate that, as
it formats while the firmware runs. Install `firstboot`: the splash shows
"Setting up storage", a progress bar filling and "Please don't press
buttons", then the watchface. Time it. Then install the release build, which
finds the file system and boots without formatting.

**A boot loop.** Install the release build as a user would. If it loops, hold
power as it restarts to reach the menu, install `traced` and let it loop two
or three times, then install `lab` and photograph "Last boot" to the end. The
RAM record does not survive a power loss: keep the battery charged between
the two. The ELF of each image maps the addresses the Lab shows.

### Getting a build

- **The latest main:** the `.ota` of the
  [`unawatch-latest` release](https://github.com/aquarat/unapebble/releases/tag/unawatch-latest).
- **A tagged version:** its
  [release](https://github.com/aquarat/unapebble/releases).
- **Any commit, of any branch or pull request:** each run of
  [UNA Watch firmware](https://github.com/aquarat/unapebble/actions/workflows/unawatch.yml)
  keeps an artifact `unapebble_unawatch_<version>`, a `.zip` with the
  `.ota` and its `SHA256SUMS`, for 90 days. Signed in to GitHub, open the
  run (the branch filter helps): its summary has the commit, version,
  checksums, install steps and the download link. GitHub asks you to sign in
  to download an artifact and shows the summary to signed-in viewers only.
- **Without a GitHub account:** nightly.link, a third-party service, hands
  out GitHub's own download links.
  `https://nightly.link/aquarat/unapebble/workflows/unawatch/<branch>` lists
  the latest successful build of a branch (`main`, for instance), and
  replacing `github.com` with `nightly.link` in a run's address lists that
  run's. Since it stands between you and GitHub, check the download: the
  run's page on GitHub, which needs no sign-in, shows each artifact's
  `sha256:` digest, which must equal the `.zip`'s `sha256sum`.

## Installing

{doc}`install` is the step-by-step guide for users. In short: get an `.ota` (see "Getting a build" above, or build one), then:

1. Turn the watch off, then hold the power button (top right) for 4 s as it
   turns on: the bootloader menu appears.
2. Connect USB: the update drive appears. Copy the `.ota`, the only file
   needed, to its root, under a name ending in lowercase `.ota`.
3. Eject the drive, unplug, and choose **Continue**. The bootloader checks
   the file, erases the flash from `0x08060000`, writes the image with its
   resources, deletes the `.ota` and starts it.

A `.pbpack` left on the drive by an earlier build is no longer used, and may
be deleted. The battery must be above about 10% for the bootloader to look
for updates. The image can also be flashed over SWD:
`pebbleos_resources.bin` at `0x08060000`, with any probe; `pebbleos.bin`
alone leaves the resources out, and a firmware without them powers off.

## Recovering

The bootloader runs first on every boot and only checks the stack pointer of
the image, so a firmware that does not boot does not stop it. Hold the power
button for 4 s as the watch turns on, and install UNA's own `.ota` the same
way. PebbleOS only writes to the GUI region of the eMMC, which the stock
firmware does not use; its update drive and files are left alone.

## Tethered stub and USB developer access

{doc}`tether` describes a small firmware, installed like any image, that
stands in for a debug probe: over the USB-C connector, `tools/una/tether/tether.py`
reads and writes memory and registers, drives the I2C buses and the GPIO,
runs experiments loaded into SRAM, and flashes a PebbleOS image linked for
the slot after it (`CONFIG_BOARD_UNAWATCH_TETHER_SLOT`) and starts it,
without the bootloader menu. PebbleOS's debug and slot builds have the
console, the shell with `reboot`, and the same protocol on USB, behind a
setting (`CONFIG_DEV_USB`): {doc}`tether` too.

(unawatch-status)=

## Status

| | |
| --- | --- |
| **Runs on a watch** | The first port (`b697864b4`): clocks, display and frontlight, buttons, storage and resources in the embedded flash; the watch has the 4 MiB STM32U5A5 |
| **Runs on a watch, from the tether slot** | The current firmware, linked for the slot: storage on the eMMC (with the write timeout, decision 261127-123202-01, and the display thread, 261127-130125-01), the system resources read in place from the embedded flash, the PCA9420 charger and MAX17262 fuel gauge (charge registers read back at 4.36 V while it runs), the boot trace, and the USB developer access ({doc}`tether`); 11 minutes and 5 minutes without a reset, the watchface ticking |
| **Built, not yet run on a watch** | The same firmware installed as one `.ota` through the bootloader (it differs only in its address); the Lab; the Battery test app (it is in the launcher, but no test has run); the USB Developer setting in a normal install |
| **Runs on a watch, from the tether slot: the sensors** | The BMI270 accelerometer (FIFO and interrupt, shakes), the BMM350 magnetometer and the MS5837 barometer, read on the watch lying still (see [](#unawatch-sensors)); not yet moved: steps, shakes, the compass's calibration and the X and Y signs need someone to move the watch |
| **Runs on a watch, from the tether slot: GNSS** | The AG3335M answers and starts, NMEA flows at 1 Hz and is parsed into epochs with the UART receiving in Stop 2 (no overrun nor bad sentence in 400 epochs); indoors, up to 4 satellites in view and 3 with a signal, the UTC time after about 4 minutes, no fix yet. Draw in [](#unawatch-power). The location service and the sport apps run on it ([](#unawatch-workouts)) |
| **Runs on a watch, from the tether slot: Bluetooth** | On the BlueNRG-2's own stack, through its ACI, under NimBLE's host API (see [](#unawatch-bluetooth)): advertising, PebbleOS's GATT services read, written and subscribed to from a BlueZ central, pairing by numeric comparison and bonds that survive a restart, and the Pebble protocol over reversed PPoGATT (version and ping answered). Tried with Gadgetbridge on Android ({doc}`phone`); not yet with the Pebble app or an iPhone |
| **Runs on a watch, from the tether slot: workouts** | Run recorded indoors on the receiver with the replayed route (`gnss replay`): start, laps, pause and resume, a restart in the middle (nothing lost but what an orderly restart writes anyway), resuming it from the app, saving; the receiver off after; the FIT file downloaded with `workouts.py` and decoded by fitdecode and fitparse. A Run started without a fix records, without positions; the watch lying still, it auto-paused after 4 s, as it should. The clock set from the receiver's time on a ready screen, from 2010 to the right UTC. Power while recording in [](#unawatch-power). Not yet outdoors: a real fix, the GNSS's time in a workout, distance and pace against a known course, steps and cadence while moving, an upload to Strava or Garmin Connect |
| **Stand-ins, which nothing feeds** | Ambient light, microphone and die temperature are simulators |
| **Runs on a watch, from the tether slot: the workouts' USB drive** | On Linux: the drive of FIT files, alone in a release build and beside the developer access in a debug one, its files identical to `workouts.py`'s, a workout saved while attached showing up, eject ({doc}`workouts`, decision 261128-142600-01). **macOS does not show it yet**: the Mac reads the device's descriptors and does not configure it; there, `workouts.py` over the developer access of a debug build gets the files. Windows not tried |
| **Runs on a watch, from the tether slot: the heart rate sensor** | The PAH8316 found at boot (product `0x8311`) with its supplies off; on the desk, through the HRM manager with `hrm plugged allow`, its FIFO read once a second with no error, its supplies on only while sampling and off again after, and no heart rate reported with nothing on the sensor (see [](#unawatch-sensors)). The Run app and the Workout app turn it on and the workout service sets the run scene; after a workout it stayed on, as PebbleOS keeps it for 10 minutes to catch the recovery, and a subscription's expiry turns it off (tried with one of a minute). The workout service reads it itself while a Sport app is open (decision 261201-084824-01): the ready screen said no pulse on the desk, and a recording started and stopped with the subscription. Health's heart rate not seen: the activity service, which carries it there, stops while the watch is plugged in. **Not yet checked on a wrist**: whether the heart rate, the intervals and HRV are right, the pulse gate's threshold and the touch value on skin need the watch on a wrist |
| **Runs on a watch, from the tether slot: the field test app** | On the desk, plugged in, with `hrm plugged allow` and made-up strap readings: each of the eight tests' steps, logs, results and the PPG trace, the hand-over to Run and back, and the logs downloaded with `fieldtest.py` ({doc}`field-test`). **Not yet worn or outdoors**: it is the tool for those tests |
| **Off** | No buzzer. No GNSS fix seen yet: the watch has only been indoors. SpO2 is an uncalibrated shell experiment only |
| **Unknown** | Whether the haptics work: their rail and driver have not been checked on the watch. The panel is round, and the computed round mask fits it (see the photos) |

Things to watch on a first boot:

- **Display**: the image turned or mirrored, or the colors swapped, would
  come from the rotation (`rotation = <90>` of the panel) or the data pins;
  a blank panel from VCOM, the PMIC rails or the timing. The conversion of a
  line is checked against the stock driver's by
  `tests/drivers/display/test_jdi_gpio_line.c`.
- **Storage**: the eMMC driver runs for the first time on a watch. A card
  that does not come up is power cycled and tried three times; a transfer
  that fails is tried again after a power cycle. Then the flash class stops
  the firmware with an error. Watch the log for `Card init failed`, a
  fallback from High Speed, or `Window past the ... blocks of the card`.
- **Resources**: read in place from `0x08280000`; the log says `Valid system
  resources found!`. A watch that turns itself off after the splash did not
  find them, which only an image flashed without them should do.
- **Clocks**: PLL1 now also gives 80 MHz on Q for the eMMC, which the SoC
  start-up turns off first, whatever the bootloader left running.
- **Battery**: `charger` and `gauge` in the shell, and `battery status`,
  show what the drivers read. Check that the charge stops at about 4.36 V and
  14 mA (`gauge` voltage and current), that the gauge's temperature is
  plausible, that plugging in and out shows at once (the PMIC interrupt) and
  that the percentage follows the stock firmware's. A watch that shows 5% and
  does not charge cannot read its gauge.
- **CPU time**: each display update takes 63 ms of busy CPU, on the
  `Display` thread at priority 1; an animation runs at about 15 frames a
  second and takes the CPU left over. Idle, the CPU is in Stop 2 about 98%
  of the time, unless the USB is connected (`sys cpustats`).
- **Code space**: code of 1617 KiB in release and 1649 KiB in debug builds,
  of the 2176 KiB before the resources. The battery test takes about 6 KiB
  (`CONFIG_BATTERY_TEST`).

(unawatch-sensors)=

## Sensors

The motion and environment sensors have PebbleOS drivers, which its own
services use: the accelerometer service for apps, shakes, health's step
counting and activity, the compass and the pressure service. The reasons are
in the decision log, from 261127-194845-01, the measurements in
{doc}`hardware`, sections 2.6.2 and 2.7.1.

| Sensor | Bus | Driver | How it runs |
| --- | --- | --- | --- |
| BMI270 accelerometer | I2C4 `0x68`, INT2 on PA1 | `drivers/imu/bmi270` | Low power mode, 4 samples averaged, ±4 g, advanced power save; samples through the FIFO at its watermark interrupt, 12.5 to 100 Hz in batches of up to 128 (the accelerometer service's 125 at 25 Hz: an interrupt every 5 s); shakes from the feature engine's any-motion, which runs the part at 50 Hz; no double tap. Bosch's configuration file is loaded at boot |
| BMM350 magnetometer | I2C4 `0x14` | `drivers/imu/bmm350` | Suspended unless sampled; sampled in its normal mode, read at its output data rate and compensated with the calibration in its OTP. The interrupt, on PC2, is not used |
| MS5837-02BA01 barometer | I2C2 `0x76` | `drivers/pressure/ms5837.c` | Powered at boot through its LDO (ALTIMETER_EN, PG0, a `regulator-fixed`): 20 ms off, 10 ms on; a read converts the pressure and the temperature at OSR 4096, 9 ms each |
| PAH8316LS heart rate | I2C2 `0x40`, INT1 on PF12 | `drivers/hrm/pah8316.c`, `lib/ppg` | Off (PPG_EN on PF13 and VLED_EN on PG10, two `regulator-fixed`) but while the HRM manager wants it; then the heart rate profile, 20 Hz on the green LEDs, or the HRV one, 25 Hz, a FIFO batch a second; the chip sets its LED current itself. Heart rate from the spectrum with the accelerometer's motion cancelled, beat-to-beat intervals at rest; no heart rate below 300 ppm of variation |

The axes are PebbleOS's: X to 3 o'clock, Y to 12 o'clock, Z out of the face;
the accelerometer gives the gravity vector, z = -1000 mg face up. The GNSS
is in its own section.

The heart rate sensor is driven without PixArt's closed library, from what
was observed on its bus ({doc}`hardware`, section 2.7.2; decisions from
261130-104810-01), with open algorithms. It serves PebbleOS's HRM manager,
so Health's heart rate sampling (every 10 minutes by default), the workout
service and the apps get its readings, and HRV's beat-to-beat intervals.
SpO2 is not offered: it is uncalibrated, and only `ppg spo2` measures it.
The manager keeps the sensor off while the watch is plugged in;
`hrm plugged allow` lifts that on a bench, until a restart. Health and a
workout's heart rate come on through the activity service, which also stops
while the watch is plugged in (and while Health Tracking is off): on a bench
the readings reach the HRM manager's subscribers (`hrm read`), not Health or
a workout's screen.

In the shell (debug builds):

| Command | |
| --- | --- |
| `imu accel read`, `imu accel info` | One sample; the rate, batch and detections in use |
| `imu accel stream SECONDS [INTERVAL_US [BATCH]]` | Takes the samples from the accelerometer service for a while; alone, shows the batches, rate, shakes and per axis the mean, noise and range; `stop` ends it |
| `bmi270` | The part's mode and the driver's counts: interrupts, FIFO reads, samples, overruns, shakes, watchdog services, bus errors |
| `imu mag read`, `imu mag info` | One sample, in milligauss, sampling briefly if nothing samples |
| `pressure` | One conversion, in pascals |
| `hrm read`, `hrm plugged allow` | One heart rate through the HRM manager; let the sensor run while plugged in |
| `ppg status` | The sensor's state, interrupts, batches and errors, the touch value, each channel's LED DAC and count, the last heart rate and its quality, the variation against the pulse threshold |
| `ppg run hr [MIN]`, `ppg run hrv [MIN]`, `ppg run stop` | Keep the sensor sampling, as a workout does; `hrv` also collects beat-to-beat intervals |
| `ppg hrv` | Mean interval, SDNN, RMSSD, rejected share and quality of the intervals kept |
| `ppg spo2 [SECONDS]` | Experimental, uncalibrated SpO2 with the sensor otherwise idle: the ratio of ratios and each channel |
| `ppg trace on`, `ppg trace off` | Log every sample, for `tools/una/ppg_trace.py` |

Checks that need someone to move the watch: steps counted while walking with
it, shakes (a flick of the wrist, `bmi270` counts them), the X and Y signs
(3 o'clock down reads x = +1000 mg, 12 o'clock down y = +1000 mg), and the
compass, its calibration (turning the watch round every axis) and its bearing.

Checks of the heart rate that need the watch worn, with a chest strap (or a
fingertip oximeter's pulse) to compare against, from a debug slot build with
the console:

1. **At rest**, sitting, the watch snug above the wrist bone: `hrm plugged
   allow`, `ppg run hr 10`, then `ppg status` every minute. The heart rate
   should be within 5 bpm of the strap's after the first 10 to 20 s, its
   quality mostly above 80, and the variation thousands of ppm. Record it:
   `ppg trace on` with `console.py --follow --for 300 > rest.log`, and the
   strap's readings with their times.
2. **Off the wrist**: take it off and lay it down mid-run: within about 10 s
   `ppg status` should show heart rate 0 and a variation under 300 ppm; note
   the touch value on and off the skin, which would give an off-wrist
   detection.
3. **Walking and running** (unplugged, through the Sport app's Run or Walk,
   which shows `current_bpm`): compare with the strap every minute, and note
   where it locks onto the cadence instead.
4. **HRV**, lying still for 5 minutes: `ppg run hrv 6`, then `ppg hrv`, and the
   strap's RMSSD if its app gives one.
5. **Health's background sampling**, unplugged, for a few hours: Health's
   heart rate card should fill every 10 minutes.
6. **SpO2**, only for curiosity: `ppg spo2 30` on a still fingertip, beside a
   fingertip oximeter; whether R falls as saturation rises tells which LED
   slots are red.

(unawatch-boot-trace)=

## Boot trace

Without a console, `CONFIG_BOOT_TRACE` (`subsys/boot_trace`) keeps across a
reset where the firmware was and how it ended: the last breadcrumb, an area
and a step, in TAMP backup register 30, a boot count and the image's number
in 31, and in the RAM record at `0x2025dc00` the last 40 breadcrumbs with their
uptime, the first CPU fault (PC, LR, CFSR, HFSR, BFAR, MMFAR, thread), the
first panic (file, line, message), values noted along the way, and the reset
flags and reboot reason the run started with. The next boot keeps the record
of the run before for the Lab. The registers survive any reset and installing
another image; the RAM record survives resets and, as the bootloader's stack
is below it, should survive an install too: the Lab says whether it found it.
A power loss clears the RAM. `CONFIG_BOOT_TRACE_BOOT_PATH` adds breadcrumbs to
main()'s stages, the MMC class and driver, the NOR window, PFS's mount and
format, the system resources' check and copy, and the battery drivers' init.

(unawatch-lab)=

## Lab firmware

The experiments firmware starts as the first port did, which boots: storage in
the embedded flash, the resources in the image, the eMMC unused at boot, no
battery drivers, the clock tree without PLL1 Q. Its **Lab** app runs
experiments on demand, each step named on screen and in the boot trace before
it runs. Build it, and pack it with the resources, for 4 MiB parts:

```shell
BOARD=unawatch/lab BUILD_DIR=build-lab docker/build.sh
python3 tools/una/pack_ota.py build-lab/pebbleos_resources.bin --max-size 0x3a0000 \
    -v "$(git describe --tags --always)" -o unapebble_lab.ota
```

Install the `.ota` alone. The Lab opens at boot on **Last boot**, the report
of the run before: the reset flags (IWDG, software, pin, BOR/power-on, ...),
the reboot reason, the last breadcrumb and which image wrote it, and from the
RAM record where it stopped and when, its fault and panic, its notes and last
steps. PCs and LRs are to be looked up in the ELF of that image. Back shows
the experiments; Select runs one, Up and Down scroll, Select again runs it
again. Those that change something ask for a second Select.

| Experiment | What it does |
| --- | --- |
| Last boot | The report above |
| Clocks | PLL1 and its outputs, the eMMC's kernel clock, VOS, flash latency |
| B's clocks | At runtime, the CPU on MSIS, PLL1 set up with Q at 80 MHz, back on PLL1, the eMMC on it, as B at boot |
| eMMC on HSI48 | The Lab's eMMC clock, 24 MHz default speed, 48 MHz High Speed |
| eMMC step by step | On the registers: supply, 400 kHz, CMD0, CMD1 (OCR), CID, RCA, CSD, select, EXT_CSD (size, card type, partition config, power classes, reliable writes), four lines, default speed then High Speed each checked, reads at 409600, a write and read back at 600000, power off |
| eMMC via driver | The same through the MMC class and driver the eMMC builds use, and the idle power-off |
| eMMC supply cut | The supply cut under the driver as the eMMC builds' board did at boot: does the driver recover? |
| NOR window | The NOR emulation on scratch blocks: erase, program, read back, timed for a 16 MiB format |
| Update drive | fat_ro's mount of the update drive, its root files, the packs and the version check, no copy |
| Copy resources | The matching pack into the earlier eMMC builds' resource bank 0, now free space, compared with the file |
| B's storage | Read only: their resource banks, core dump storage and filesystem page headers |
| B's logs | Read only: the newest generation of their flash log, the last boot of an eMMC build |
| Battery | The gauge and the charger read raw, without their drivers: what the PMIC charges to |
| Test: fault, assert, watchdog, reset, power off | Each ends the run a way, to check what the next boot's report shows |

The Lab writes to the eMMC only in its GUI region: its tests at sectors
600000 and up, past the eMMC builds' window, and the resource copy into their
bank 0. As with the first port, no charger driver caps the charge: do not
leave the watch charging on it.

To follow an eMMC build that loops, install the traced one (breadcrumbs on its
boot path), let it loop, hold the power button for 4 s as it restarts to get
the bootloader menu, install the Lab and read **Last boot**, then **B's
logs** and **B's storage**.

## Decisions

The reasons behind the port's design are recorded in the
[decision log](decisions/index.md). Read it before changing something it
covers, and add a record for each new decision.

```{toctree}
:hidden:

install.md
phone.md
hardware.md
tether.md
workouts.md
field-test.md
decisions/index.md
```
