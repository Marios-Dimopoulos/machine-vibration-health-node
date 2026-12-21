# Architecture: current state

This file describes the CURRENT state of the whole system, not the plan. The plan, with the phases and
their progress, is in [plan.md](plan.md). The file is organized by part of the system: when a phase
changes a part, that part's section is updated to describe it as it is now (the history stays in
git). Update this file whenever something in the system changes (a part is built, a decision is made,
a measurement is taken), and keep the "Status" column honest.

Last updated: 2026-12-20.

## Summary

Phase 1 (bring-up and own image) is done. The board boots my own Linux image,
`vibration-image`, from microSD in 15.0 s from TF-A to login: ST's boot chain (TF-A, OP-TEE, U-Boot,
not signed yet) and ST's Linux 6.6, trimmed to what the product needs. It is reached over SSH on
Ethernet and over the serial console on CN2, and runs my first program, `vibration-hello`. Secure
boot, updates, the test rig and the detection are planned.
Phase 2 (HAT design, done): the sensor is chosen (ADR-0004), the current measurement moved
to the test rig (ADR-0005), the HAT's pins on CN12 are decided (ADR-0006) and the button is
debounced in hardware (ADR-0007). The KiCad design is finished (ERC: no errors or warnings; DRC: no errors, 34 cosmetic or intentional
warnings; reports in `docs/captures/hat/`), the wire test on CN12
pins 17-30 passed (SPI1 and both interrupt pins work from the M33), and 3 boards are ordered at
Aisler (2026-11-26).
Phase 3 (sampling and FFT on the M33) is in progress: the Zephyr workspace and toolchain are set up,
Linux loads, starts and stops Zephyr firmware on the M33 with remoteproc, and RPMsg works between
Zephyr and Linux (Zephyr's RPMsg sample). My own M33 app, `vibration-m33`, reads the ADXL345's ID
over SPI1 and runs it through its FIFO: on each watermark interrupt (INT1, 16 samples waiting) it
empties the FIFO into two alternating buffers, which a second thread takes over: it runs an FFT on
each axis (CMSIS-DSP) and prints its three strongest frequencies. A buffer with lost samples is marked bad
and skipped. It runs at 3200 Hz, ±4 g, with 2048-sample buffers and no lost samples; the spectrum
shows small peaks at the rate the M33 reads the FIFO (open item 10). The app carries a resource
table, so Linux sets up RPMsg (rings and slots in the shared memory) when it loads it; a link
thread connects to those rings and opens the channel `rpmsg-raw`, which Linux turns into
`/dev/rpmsg0`. Linux asks for a spectrum by writing `next`, and after its next FFT the FFT thread
sends the full spectrum in 27 labelled messages (ADR-0014), about 1-1.7 ms per spectrum; one
spectrum each time Linux asks, so a Linux program that stops reading can never leave more than one
spectrum queued in the kernel (ADR-0017). On Linux, my program `vibration-reader` (in C,
ADR-0018) asks for each spectrum, puts it back together from its 27 messages and checks them; the
peaks it computes from the received floats match the M33's exactly for the same spectrum. It runs
until stopped, asking for the next spectrum as soon as one is complete, or saves one spectrum as
CSV, which `tools/plot_spectrum.py` plots on my PC.
The breakout is wired to CN12 exactly as on the HAT.

## Target architecture (what I am building)

One board, one HAT, one test rig. The M33 analyzes vibration, Linux is updated securely.

```mermaid
flowchart TB
    subgraph SoC["STM32MP215F-DK (SoC)"]
        direction TB
        subgraph BOOT["Boot chain"]
            direction TB
            ROM["Boot ROM"] --> TFA["TF-A (BL2)"] --> OPTEE["OP-TEE"] --> UBOOT["U-Boot"] --> KERNEL["Linux kernel"]
        end
        subgraph M33["Cortex-M33 (Zephyr)"]
            direction TB
            SAMP["Sampling (SPI, sensor FIFO), FFT"] --> RPMSG["RPMsg"]
        end
        subgraph A35["Cortex-A35 (Linux)"]
            direction TB
            RAUC["RAUC, slot A / B (update with rollback)"]
            DAEMON["Daemon (detection, MQTT/TLS)"]
            VERITY["dm-verity rootfs (read-only)"]
            WDT["Watchdog (reset if it hangs)"]
        end
        KERNEL -. "starts Linux" .-> A35
        A35 -. "remoteproc loads the firmware" .-> M33
        RPMSG <--> DAEMON
    end
    DEV["Development PC: Yocto build, signing, OTA, SBOM"] --> RAUC
    DAEMON --> MQTT["MQTT broker (alerts)"]
    HAT["HAT (own KiCad PCB): sensor connector, EEPROM, LED, button"] -- "40-pin header" --- SoC
    RIG["Test rig: Pi Zero 2 W + labgrid + pytest (boot, update, power cut, rollback)"] -- "power, current, console" --- SoC
    FAN["Fan + ADXL345: the monitored machine"] -- "SPI over cable" --- HAT
    SoC -- "fan power: 5 V, GND (CN12)" --- FAN
```

Every boot stage verifies the signature of the next one. Linux loads the M33 firmware (remoteproc) and
talks to it over RPMsg.

How the parts connect (the Phase column says when each link is built):

| Link | Between | Phase | Notes |
|---|---|---|---|
| SPI, sensor FIFO | ADXL345 <-> M33 | 3 | via the 40-pin header / HAT cable, fixed sample rate. SPI1 on CN12 pins 19, 21, 23, 24 (see Board facts). SPI and both interrupt pins work on jumper wires. The M33 empties the sensor's FIFO on its watermark interrupt (INT1), no DMA (ADR-0010). Works at 3200 Hz (see M33 firmware, open items 10 and 11) |
| RPMsg over remoteproc | M33 <-> A35 | 3 | the A35 loads the M33 firmware and receives the FFT spectrum. Loading and RPMsg work with Zephyr's samples; my app opens the channel `rpmsg-raw` (`/dev/rpmsg0` on Linux) and sends one spectrum for each `next` (ADR-0014, ADR-0017), which `vibration-reader` receives and checks on Linux |
| Logic analyzer | Pico <-> SPI lines | 3 | verifies equal sample spacing and measures jitter |
| Power + console | test rig <-> board | 6 | relay and INA219 current sensor in the USB-C VBUS line (5 V DC only, never mains) (ADR-0005); console: the Pi Zero's own UART (GPIO14/15, header pins 8/10) wired to CN2 (ADR-0008) |
| 40-pin header | board <-> HAT | 2, 7 | HAT: sensor connector, EEPROM, LED, button. The HAT covers only pins 17-30 of CN12 (7 rows of 2), the other pins stay free (ADR-0006) |
| Fan power | board -> fan | 3 | 5 V from CN12 pin 2 or 4, GND from pin 6, outside the HAT (UM3571 Rev 1, p. 26, Table 17) |
| MQTT over TLS | A35 -> MQTT broker | 7 | alerts when the spectrum deviates from the learned healthy spectrum |

## System parts and status

| Part | Role | Phase | Status |
|---|---|---|---|
| STM32MP215F-DK | the board of the project | 1 | working: boots my image from microSD |
| Boot chain (Boot ROM, TF-A, OP-TEE, U-Boot) | starts Linux; later verifies every stage | 1, 4 | working: ST's binaries (TF-A v2.10, OP-TEE 4.0, U-Boot 2023.10). Not signed (phase 4) |
| Linux image `vibration-image` (layer `meta-vibration-node`) | the Linux system on the A35 | 1 | working: boots in 15.0 s, see Linux image |
| ADXL345 on the DFRobot SEN0032 breakout | vibration sensor | 2, 3 | chosen (ADR-0004); header soldered, continuity checked, regulator output measured. Wired to CN12 with jumper wires as on the HAT, read over SPI1 from the M33 (see M33 firmware, wire test) |
| HAT (KiCad PCB) | sensor connector, EEPROM, LED, button | 2, 7 | ordered: 3 bare boards at Aisler on 2026-11-26 ("Beautiful Boards": 2 layers, 1.6 mm, 35 µm copper, HASL lead-free, green/white, no stencil), uploaded as the native `kicad-hat.kicad_pcb` of commit `b747750`; delivery date not known yet. Its parts arrived by 2026-11-28 (see Inventory). Production files (Gerbers, job file, Excellon PTH/NPTH drill files) committed in `kicad-hat/production/` for reference. Design finished: ERC with no errors or warnings; DRC with no errors, no unconnected pads and 34 warnings, all cosmetic or intentional (11 footprints differ from KiCad's library because I enlarged their pads, 17 silkscreen lines touch pads, 6 run into the board edge at J1; the fab trims silkscreen in both cases). Reports of 2026-12-07 in `docs/captures/hat/`, from the same files as the ordered commit `b747750`. T-shaped 2-layer board (54 x 41 mm) with rounded corners, GND poured on both layers, held by two M2 spacers (bottom corners). Component values are printed next to each part for hand assembly. J3 (test pins) runs along the left edge for the logic analyzer. J2 (sensor cable) follows J1's pin order, not the breakout's: wire it by the signal names printed next to J2. The button has an RC debounce: R4 47 kΩ pull-up, R5 10 kΩ to the switch, C2 100 nF to GND, so short bounces never cross the input's thresholds (1.61 V / 1.05 V, DS14556 Rev 2, p. 117; ADR-0007). Pads enlarged for hand soldering: 2.2 mm round on R1-R5, C1, C2, SW1; oval on U1, J2, D1; J1 and J3 unchanged. The board meets Aisler's limits: copper-to-edge 0.3 mm (the board's tightest is J1's pads at 0.42 mm), copper spacing 0.15 mm (0.25 mm next to J1), via drill 0.3 mm with a 0.2 mm ring (vias 0.7/0.3 mm), PTH ring 0.3 mm (smallest: J1 and J3 at 0.35 mm), silkscreen lines 0.15 mm and text 0.8 mm high (Aisler, "2 Layer 1.6 mm 35 µm HASL Design Rules", updated 2025-07-07, https://community.aisler.net/t/2-layer-1-6-mm-35-m-hasl-design-rules/3735) |
| Zephyr firmware for the M33 (`firmware/`) | sampling, FFT, RPMsg | 3 | in progress: workspace and toolchain set up, Zephyr's `blinky` sample and my own app `firmware/vibration-m33/` built and running on the M33. Rebuilt step by step from 2026-11-28: it reads the ADXL345's ID over SPI1, starts it with its FIFO in stream mode, empties the FIFO on each watermark interrupt (INT1) into two alternating buffers, and marks a buffer bad when samples were lost; an FFT thread skips bad buffers and finds the three strongest frequencies of each axis (CMSIS-DSP, 4.2-5.2 ms for 3 axes of 2048 samples with the M33's data cache on, ADR-0009). SPI1 at 3.07 MHz. Running at 3200 Hz, ±4 g, 2048-sample buffers (measured 3235-3247 Hz over the runs so far), no lost samples (see M33 firmware). RPMsg: it connects to the rings Linux prepares, opens the channel `rpmsg-raw` and sends the whole spectrum each time Linux writes `next` (see RPMsg in my app; ADR-0014, ADR-0017) |
| remoteproc + RPMsg | M33 <-> Linux communication | 3 | in progress: remoteproc loads, starts and stops the firmware, and RPMsg carries messages both ways with Zephyr's sample (see M33 firmware). My app opens the channel `rpmsg-raw`, which Linux turns into `/dev/rpmsg0` (`rpmsg_char` loaded by an alias in my image, without the control interface, ADR-0013); messages went both ways (`start` → `hello`, 2026-12-14), and since 2026-12-18 each `next` from Linux gets one spectrum in 27 messages (ADR-0014, ADR-0017), which `vibration-reader` receives and checks on Linux (see Linux image) |
| 5 V fan (Waveshare Fan-4010-5V) | the "machine" being monitored | 3, 7 | in use: the sensor is glued to its body (UHU universal glue, more added on 2026-12-07). The glue had cured by 2026-12-14. First run on the cured mount (2026-12-17, sampling at 3235-3237 Hz): the strongest peak on X and Y is 88.5 Hz in every buffer (Y 135-140 mg, X 22-25 mg), probably the rotation frequency (about 5300 rpm); Z shows 797.8-799.4 Hz, about 9 x 88.6 Hz, the blade-pass frequency of the 9 blades, and 355.5 Hz (about 4x) and 1064.8 Hz (about 12x). Observations only: the speed is not checked independently (Waveshare does not publish it). A drifting low peak is not explained (open item 12). Second run (2026-12-19, 3238.4-3238.8 Hz): rotation at 87.0 Hz (88.5 Hz on 2026-12-17), Z strongest at 349.5 Hz (4x) and 1048.5 Hz (12x). The rotation's share between X and Y follows how the fan is supported: standing on the table, Y showed 121-123 mg and X only 8-9 mg; after I nudged it, X 52-73 mg and Y 44 mg; pressing the fan along X lowered X and raised Y, and along Y the opposite. The unbalance pushes equally in every direction of the blades' plane, but the sensor measures the fan's movement, which depends on how freely it can move each way. So the fan must be fixed the same way every time before the detection trains on it (phase 7) |
| Spectrum reader `vibration-reader` (layer `meta-vibration-node`) | receives the spectra on Linux; grows into the detection daemon | 3, 7 | in progress: in C (ADR-0018); runs until stopped, asking for each spectrum as soon as the one before is complete, and prints its peaks, which match the M33's (2026-12-19), and its timing; asks again after 2 s without a message (2026-12-20); `--save` writes one spectrum as CSV (2026-12-19). Copied to the board by hand, not in the image yet; exits with a clear message when the M33 stops, restarted by hand until systemd does it in phase 7 (ADR-0019) (see Linux image) |
| RAUC A/B updates, dm-verity, watchdog | updates with rollback, read-only rootfs | 5 | planned |
| Test rig (Pi Zero 2 W, labgrid, pytest, relay, INA219, Pico; console on the Pi Zero's UART) | automatic verification on the real board | 6 | planned |
| Detection daemon | statistical anomaly detection, MQTT/TLS alerts | 7 | planned. The HAT's button and LED belong to it (ADR-0016): a long press (about 3 s) trains on the healthy fan for a fixed time, then it detects, and at boot it detects at once if a model is saved; the LED shows the state with blink patterns. It asks the M33 for each spectrum with `next` (ADR-0017), not with the `start` and `stop` that ADR-0016 assumed. Written in C, like the spectrum reader it grows from (ADR-0018) |

Status legend: `planned` (not started), `in progress`, `working` (proof recorded in `captures/`),
`blocked`.

## Linux image (A35)

`vibration-image`, built with Yocto from ST's OpenSTLinux v26.06.10 layers (Yocto 5.0.17) and my
layer `meta-vibration-node` (`yocto/layers/meta-vibration-node/`). MACHINE `stm32mp21-disco`, DISTRO
`openstlinux-weston`, ST's Linux 6.6.129, device tree `stm32mp215f-dk`.

### Contents

- `inherit core-image` with its default package list replaced: `packagegroup-core-boot` plus
  `packagegroup-optee-core`, `vibration-hello`, `e2fsprogs-e2fsck`, `kmod`, and the
  `ssh-server-dropbear` feature. `packagegroup-base-extended` (audio, Bluetooth, Wi-Fi, mDNS) is not
  installed.
- 826 packages, rootfs filesystem 112.7 MB with 22 MB free. No package manager on the board (no
  `package-management` feature).
- `PACKAGE_EXCLUDE`: `busybox-syslog` (the journal already collects the logs) and ST's example
  firmware `m33projects-stm32mp2`, `m0projects-stm32mp2` (recommended by the machine features
  `m33copro`/`m0copro`). `BAD_RECOMMENDATIONS` does not work with `.deb` packages.
- Masked systemd units (linked to `/dev/null`): `getty@tty1` (no screen) and `systemd-boot-update`
  (no EFI boot).
- Hostname `vibration-node`, set at build time in `base-files` (ST's `st-hostname` service raced with
  the Ethernet driver once the initrd was gone, see ADR-0001).

### Spectrum reader (`vibration-reader`, from 2026-12-19)

My first program that talks to the M33, and the first piece of the detection daemon, in C
(ADR-0018). It opens `/dev/rpmsg0` for reading and writing and has two modes:

- No argument: it runs until stopped (Ctrl+C). It writes `next`, and each time a spectrum is
  complete it writes the next `next` at once, before any work on it, so the M33 has the request
  long before its next FFT ends (about 632 ms later). Then it checks the spectrum number for a jump
  (`skipped N spectra` on standard error), prints what part 0 says about the spectrum, its peaks
  as a check, and a timing line: `next after` (spectrum complete to `next` written, and its
  maximum), `work`, `total` (spectrum complete to work done), `since previous` and the skipped
  total.
- `--save <file>`: one spectrum, printed and written as CSV: a `#` line with part 0's information,
  the column names `bin,frequency_hz,x_mg,y_mg,z_mg`, then one row per bin, 1025 rows, with the
  frequency bin × rate / 2048. `tools/plot_spectrum.py <file>` draws it as a PNG, one panel per
  axis. Checked on the board (2026-12-19): 1027 lines, bin 1 at 1.585 Hz.

Errors go to standard error with the reason from `errno`, and the exit status is 1:
`open /dev/rpmsg0: Device or resource busy` while another program has it open, `No such file or
directory` while the M33 is stopped (both tested 2026-12-19). A wrong argument prints the usage.
When the M33 stops while the reader runs, reading or writing fails with `EPIPE` (`rpmsg_char.c`
lines 210-211 and 272-273, kernel 6.6.129), and the reader prints `the M33 stopped (/dev/rpmsg0 is
gone)` and exits with status 1 (tested 2026-12-20). Nothing starts it again when the M33 is back:
in phase 7 systemd will (ADR-0019).

- Recipe `recipes-apps/vibration-reader/vibration-reader_1.0.bb`, sources next to it in `files/`.
  `spectrum_message.h` is not copied into the layer: `FILESEXTRAPATHS` adds
  `firmware/vibration-m33/src` to the places bitbake looks for `file://` sources, so both sides
  build from the same file, and bitbake's checksum of it rebuilds the reader when it changes. Every
  file is listed in `SRC_URI`, headers too; `do_compile` calls `${CC} ${CFLAGS} ${LDFLAGS} -Wall
  -Wextra` on the `.c` files directly, as for `vibration-hello`.
- Not in `IMAGE_INSTALL` yet. While developing, `bitbake vibration-reader` builds only this recipe
  (the rest comes from the shared state cache), and the binary is copied from the recipe's fake
  root, `tmp-glibc/work/cortexa35-ostl-linux/vibration-reader/1.0/image/usr/bin/`, to the board's
  `/usr/bin` with `scp`. That works while the rootfs is writable (until dm-verity, phase 5).

| File | Job |
|---|---|
| `vibration-reader.c` | the flow: `main()` picks the mode and opens the device; `save_one_spectrum()` and the loop `print_spectra_until_stopped()` (asking at once, asking again after a timeout, the skip check) |
| `spectrum.h` | `struct spectrum`: number, measured rate, the two totals and `amplitude_mg[3][1025]`, the same shape as `spectrum_mg` on the M33; what everything after receiving works on |
| `spectrum_receiver.c/.h` | `request_spectrum()` writes `next`; `receive_spectrum()` reads messages until one spectrum is complete, waiting for each with `poll()` for at most `SPECTRUM_TIMEOUT_MS` (2 s). The only file that uses the message structs |
| `peaks.c/.h` | a debugging check, to remove once the transfer is trusted: the three strongest peaks per axis with the M33's rules (bins 1-1023, 3 bins erased each side, the first of two equal bins, the same float rounding) and its print format |
| `spectrum_csv.c/.h` | `save_spectrum_csv()`: one spectrum as a CSV file, only for looking at it on my PC |
| `spectrum_timing.c/.h` | temporary: marks three moments per spectrum (complete, `next` written, work done) with `CLOCK_MONOTONIC` and prints the timing line |

- `receive_spectrum()` follows ADR-0014's rule: a part 0 always starts a new spectrum (a half-built
  one is reported as incomplete); a data message is kept only if it is the expected part, with the
  same spectrum number as its part 0 and exactly 8 + 4 × its floats bytes; anything else is
  reported and dropped, and it waits for the next part 0. Part 0 must be 24 bytes and say
  `SAMPLES_PER_AXIS` samples, in case the firmware running was built with a different header. Each
  message is copied out of the byte buffer with `memcpy`, since the buffer is not guaranteed to be
  aligned for the structs' 4-byte fields; the floats of part p go to position (p - 1) × 122 of
  `amplitude_mg` read as one list of 3075.
- Timeout: `receive_spectrum()` waits for each message with `poll()` for at most 2 s. A normal wait
  is up to about 641 ms (one 632 ms buffer, the FFT and the send), about 1.27 s when the next
  buffer is bad (the M33 keeps the request for the buffer after it). After 2 s without a message
  it returns `ETIMEDOUT`, and a half-built spectrum is reported as incomplete and dropped. The loop
  then prints `no message for 2000 ms, asking again` and writes `next` again; `--save` exits with
  `no spectrum within 2000 ms`. Writing `next` again is harmless while the M33 still holds the
  request (several `next` before one FFT give one spectrum), and it ends the wait for each other
  when a spectrum was sent but never arrived whole.
- On the board (2026-12-19): the first skeleton printed the message sizes 8, 24 and 496 bytes, as
  on the M33. Nine runs received nine complete spectra (numbers 2, 118, 151, ... 179, rising; the
  gaps are buffers computed between runs) with no error line. For spectrum 2 (3246.3 Hz) the
  reader printed `X: 608.7 Hz 5 mg 811.6 Hz 4 mg 202.9 Hz 4 mg`, `Y: 202.9 Hz 7 mg 405.8 Hz 6 mg
  608.7 Hz 5 mg`, `Z: 405.8 Hz 5 mg 608.7 Hz 4 mg 811.6 Hz 4 mg`, the same lines as the M33
  console for that buffer, two equal 4 mg peaks in the same order included: the floats arrived in
  the right bins and axes, unchanged.
- The loop on the board (2026-12-20, fan on): spectra 5 to 54 with no jump (`skipped 0`); `next`
  went out 20-22 µs after each spectrum was complete, the work (printing) took about 211-219 µs
  (a few passes up to 661 µs), and spectra arrived 631-632 ms apart.
- INT1 wire pulled during the loop (2026-12-20): `no message for 2000 ms, asking again` every 2 s,
  25 times, and no `incomplete` line, since the M33 sent nothing (its buffers were bad). After I
  reconnected the wire, spectra came again without a restart, 2 to 34 with `skipped 0`, 629-633 ms
  apart.
- With `spectrum_timing.c` (2026-12-20): `total` 237-240 µs, next after (20-21 µs) plus work
  (216-219 µs). The first passes after a start are slower (work 1067 µs, then 635 µs in the pass
  that printed the first `skipped` line): code is loaded and library functions are looked up on
  their first use (not measured separately).
- Not yet: starting the reader again when the M33 is back (open item 13), and the stale first
  spectrum after a restart (open item 14).

### Boot settings

- U-Boot: `CONFIG_BOOTDELAY=0` (config fragment) and a single extlinux entry without splash, so no
  boot menu and no wait.
- No initrd: no `INITRD` line in `extlinux.conf`, `st-initrd` not installed. The kernel mounts the
  rootfs itself (ADR-0001). The filesystems are not grown on the first boot.

### Kernel and device tree

- Kernel configuration fragment `fragment-vibration-drop.cfg`: camera, display, touchscreen,
  backlight, framebuffer, audio, Wi-Fi, Bluetooth, USB and its charger detection, debug tracing, UIO,
  PCI, network filesystems, virtualization, huge pages, other vendors' SD controllers, quotas and
  JFFS2 switched off (ADR-0002), and the RPMsg control interface `rpmsg_ctrl` (ADR-0013). 17
  modules loaded at boot (70 before), 1702 built-in options (2065).
- The kernel recipe's `.bbappend` also ships the alias `alias rpmsg:rpmsg-raw rpmsg_char` with the
  module, in `/usr/lib/modprobe.d/rpmsg_char.conf` (`KERNEL_MODULE_PROBECONF` and
  `module_conf_rpmsg_char`, Yocto's `kernel-module-split.bbclass`; ADR-0013).
- Device tree patch `0001-stm32mp215f-dk-disable-unused-hardware.patch`: the nodes for that hardware
  are `disabled`, I2C2 included (ADR-0003).

### Partition layout

On the SD card (`.tsv`, sizes set in the image recipe):

| Partition | Size | Content |
|---|---|---|
| fsbla1/2, metadata1/2, fip-a/b, u-boot-env | about 9.5 MB | TF-A, firmware update metadata, OP-TEE + U-Boot (FIP), U-Boot environment |
| bootfs | 64 MB | kernel `Image.gz` (8.5 MB), device tree, `extlinux.conf` |
| vendorfs | 32 MB (ST: 250 MB) | empty |
| rootfs | 512 MB (ST: 4 GB) | the root filesystem, 112.7 MB |
| userfs | the rest of the 768 MB `.raw`, about 150 MB | empty |

### Boot time

TF-A to login (`tools/boot_time.py`, normal boots, logs in `captures/boot-time/`):

| Stage | ST Starter Package | st-image-weston rebuilt | vibration-image | vibration-image trimmed |
|---|---|---|---|---|
| TF-A BL2 | 0.60 s | 0.62 s | 0.59 s | 0.59 s |
| BL31 + OP-TEE | 0.77 s | 0.84 s | 0.83 s | 0.83 s |
| U-Boot | 5.54 s | 5.55 s | 5.52 s | 1.97 s |
| Kernel | 2.74 s | 3.00 s | 3.02 s | 2.03 s |
| initrd + rootfs (trimmed: no initrd) | 6.39 s | 6.77 s | 6.77 s | 0.79 s |
| systemd to login | 21.4 s | 21.4 s | 12.2 s | 8.78 s |
| **Total** | **37.5 s** | **38.2 s** | **29.0 s** | **15.0 s** |

The reference columns: ST's prebuilt Starter Package image (MACHINE `stm32mp2`, device tree
`ca35tdcid-ostl`), and ST's `st-image-weston` rebuilt from source in my build directory.

First boots: 58.6 s (st-image-weston rebuilt), 51.4 s (vibration-image, the initrd grew the
filesystems once), 15.4 s (trimmed). The trimming steps, each measured on the board: U-Boot delay
and menu plus `packagegroup-base` 29.0 to 25.2 s, no initrd 25.2 to 18.0 s, kernel drivers (three
steps) 18.0 to 16.0 s, device tree 16.0 to 15.2 s, systemd services 15.2 to 15.0 s.

With `quiet` on the kernel command line, the trimmed image boots in 13.2 s (2.0 s less: the serial
console at 115200 baud no longer prints about 500 lines). Kept verbose during development; planned
for the product build as a change of the extlinux `APPEND` line.

### Workarounds for ST's classes

In the image recipe, for ST's partition class (`image_types-stsplitpartitions`):
- `IMAGE_ROOTFS_EXTRA_SPACE = "8192"`: ST sizes each filesystem as content x 1.3 with no minimum, so
  a small userfs did not fit ext4's journal ("Could not allocate block").
- `export splitted_directory`: ST's class runs `du` on this unset variable, which scans the whole
  build directory (44 min instead of 32 s). The result is overwritten anyway.
- The partition sizes must use ST's exact variable names, `${...}` included: with the label written
  out, ST's name expands to the same key at the end of parsing and replaces mine.

## M33 firmware (Zephyr) and remoteproc

### Workspace and toolchain

A west workspace in `firmware/`, git-ignored except my own app, `firmware/vibration-m33/`:
- Zephyr v4.5.0 (tag), its 83 modules fetched by `west update` at the commits pinned in
  `zephyr/west.yml` (`zephyr/` 1.6 GB, `modules/` 7.7 GB). Used so far: `hal_stm32`, `cmsis_6`,
  `open-amp` with `libmetal` (RPMsg, in Zephyr's sample and my app), and `cmsis-dsp` (the FFT in
  my app).
- Python virtual environment `firmware/.venv` with west v1.5.0 and Zephyr's Python packages
  (`west packages pip --install`). It must be activated in each new terminal.
- Zephyr SDK 1.0.1 (the version in `zephyr/SDK_VERSION`), Arm toolchain only
  (`arm-zephyr-eabi-gcc` 14.3.0), in `firmware/zephyr-sdk-1.0.1`. After moving the SDK, its host
  tools must be reinstalled (`./setup.sh -h`), because their programs carry the absolute path of
  their own dynamic loader, and the CMake package registered again (`./setup.sh -c`).
- Ubuntu's ccache 4.9.1 is older than Zephyr's minimum (4.12): builds work, without the cache.

### Board support in Zephyr

Board target `stm32mp215f_dk/stm32mp215fxx/m33` (in Zephyr since v4.5.0). The M33 runs as a
coprocessor, loaded and started by Linux with remoteproc. The board's device tree sets the console on
UART4 (PH7/PH8, CN1), SPI1 on PD2, PD11, PD1, PI5 (the HAT pins), the mailbox on, and LED LD3 on PH12.
Listed as supported: gpio, led, shell, spi; DMA is not listed. Zephyr's RPMsg sample
(`samples/subsys/ipc/openamp_rsc_table`) has board files for the STM32MP257F-DK and -EV1, not for
this board. (Zephyr v4.5.0: `boards/st/stm32mp215f_dk/`, `samples/subsys/ipc/openamp_rsc_table/boards/`.)

### remoteproc on the board

Observed on the board with `vibration-image` (sysfs and dmesg, 2026-11-24):
- `remoteproc0`, name `m33`, device tree compatible `st,stm32mp2-m33`, driver `stm32-rproc` (module
  `stm32_rproc`). Default firmware name `rproc-m33-fw`. The image has no `/lib/firmware/`; the test
  firmware was copied there over SSH (`scp -O`, dropbear has no SFTP server).
- `blinky` (23.5 KB code at `0x80100000`, 4.4 KB data at `0x80a00000`) loads and runs: LD3 blinks.
  `stop` works and logs `remote FW shutdown without ack` (blinky does not answer the shutdown
  mailbox message); start again works. dmesg logs `no resource table found for this firmware`
  (expected: blinky asks for no RPMsg channel) and, at probe, `pdds sys config not defined` (the
  driver skips its Deep Sleep step).
- Mailbox channels in the device tree (`mbox-names`): `vq0`, `vq1`, `shutdown`. There is no
  `detach` channel, so every boot logs `could not locate channel named "detach"`: detaching (Linux
  stops, the M33 keeps running) is not available. Harmless for loading, starting and stopping.

Reserved memory in Linux's device tree (`/sys/firmware/devicetree/base/reserved-memory/`):

| Region | Address | Size | Use |
|---|---|---|---|
| `cm33-cube-fw` | `0x80100000` | 8 MB | M33 code; Zephyr's `ddr_code` (same address and size) |
| `cm33-cube-data` | `0x80a00000` | 8 MB | M33 data; Zephyr's `ddr_sys` (same address and size) |
| `ipc-shmem-1` | `0x81200000` | 992 KB (`0xF8000`) | shared memory, ends where the vrings start |
| `vdev0vring0`, `vdev0vring1` | `0x812f8000`, `0x812f9000` | 4 KB each | RPMsg virtio rings |
| `vdev0buffer` | `0x812fa000` | 24 KB | RPMsg buffers |
| `tfm-code`, `tfm-data` | `0x80000000`, `0x80900000` | not read | probably Trusted Firmware-M, the M33's secure side (from the names; not checked) |

`ipc-shmem-1`, the two vrings (4 KB each) and `vdev0buffer` (24 KB) sit back to back from
`0x81200000` to `0x81300000`: exactly 1 MB, the size Zephyr's MP257 board files use for RPMsg.

### RPMsg on the board

Tested 2026-11-24 with Zephyr's sample `samples/subsys/ipc/openamp_rsc_table` (v4.5.0), built with
a test overlay `firmware/test-overlays/rpmsg-mp215f-dk.overlay` (git-ignored): `zephyr,ipc_shm` =
`0x81200000`, 1 MB; `zephyr,ipc` = the IPCC mailbox (`0x40490000`, Zephyr driver
`ipm_stm32_ipcc`). The `.elf` carries a `.resource_table` section (88 bytes); 59 KB code, 18 KB data.
- Linux side, all in `vibration-image`: `CONFIG_RPMSG=y`, `CONFIG_RPMSG_NS=y`, `CONFIG_RPMSG_VIRTIO=m`
  (`virtio_rpmsg_bus.ko`), `CONFIG_RPMSG_TTY=m` (`rpmsg_tty.ko`), `CONFIG_RPMSG_CHAR=m`
  (`rpmsg_char.ko`), plus `rpmsg_client_sample.ko`. `CONFIG_RPMSG_CTRL` is off since 2026-12-10
  (see below).
  udev loads them when the M33 announces its channels.
- `rpmsg-client-sample` channel: Linux's test module loaded by itself and exchanged 100 messages with
  the M33 (`incoming msg 1` to `100`, `goodbye!`).
- Two tty channels appear: `/dev/ttyRPMSG0` is a Zephyr shell on the M33 (prompt `ipc:~$`,
  `CONFIG_SHELL_BACKEND_RPMSG=y` in the sample), `/dev/ttyRPMSG1` echoes back what it receives
  (`TTY 0x0402: ...`).

How the slots and rings are set up, read in the sources (ST's kernel 6.6 in the Yocto build, OpenAMP
and Zephyr in `firmware/`):
- A slot is 512 bytes on both sides, a constant compiled into each (`MAX_RPMSG_BUF_SIZE` in Linux's
  `drivers/rpmsg/virtio_rpmsg_bus.c`, `RPMSG_BUFFER_SIZE` in OpenAMP's `rpmsg_virtio.h`). Each
  message starts with a 16-byte header (`src`, `dst`, `len`, ...), so it carries at most 496 bytes.
- The number of slots per direction comes from the firmware's resource table
  (`CONFIG_OPENAMP_RSC_TABLE_NUM_RPMSG_BUFF`); Linux gives half of its slots to each direction. It
  must be a power of 2 (`drivers/virtio/virtio_ring.c`, "Bad virtqueue length").
- Linux finds the slots and rings by the names of its reserved-memory regions, `vdev0buffer` and
  `vdev0vring0`/`vdev0vring1` (`drivers/remoteproc/remoteproc_virtio.c`), and writes the ring
  addresses into the firmware's resource table before it starts the M33. With `vdev0buffer` at
  24 KB, at most 16 slots per direction fit (2 × 16 × 512 bytes = 16 KB).
- The M33 announces each channel to Linux's fixed address 53 (`RPMSG_NS_ADDR`). OpenAMP learns
  Linux's address for a channel from the first message Linux sends on it (`rpmsg_virtio.c`), so
  Linux has to write first (seen on the board, 2026-12-14, see RPMsg in my app).

`/dev/rpmsgN` for my own channel: `rpmsg_char`'s driver accepts channels named `rpmsg-raw` (id
table in `drivers/rpmsg/rpmsg_char.c`), but the module only has the alias `rpmsg:rpmsg_chrdev` (no
`MODULE_DEVICE_TABLE`), so udev cannot load it for a `rpmsg-raw` channel: `modprobe -n -v
rpmsg:rpmsg-raw` gave `not found` (2026-12-08). With ST's kernel configuration it was loaded anyway,
as a dependency of `rpmsg_ctrl`, the driver of the control device `/dev/rpmsg_ctrl0` that
`virtio_rpmsg_bus` creates: with no alias file, `/dev/rpmsg0` appeared and `lsmod` showed
`rpmsg_char ... 1 rpmsg_ctrl` (2026-12-10). Since 2026-12-10 my kernel is built without
`rpmsg_ctrl` and loads `rpmsg_char` by an explicit alias in `/usr/lib/modprobe.d/rpmsg_char.conf`
(ADR-0013). Checked on the board with the new image: the file holds the alias, `modinfo
rpmsg_ctrl` gives `not found`, `/dev/rpmsg0` appears and `/dev/rpmsg_ctrl0` does not, and `lsmod`
shows only `rpmsg_char` and `virtio_rpmsg_bus`.

RPMsg in my app (from 2026-12-08):
- Overlay: `zephyr,ipc_shm` = the node `ipc_shmem: memory2@81200000` (1 MB, the same block Linux
  reserves), `zephyr,ipc` = `&mailbox` (the IPCC, already enabled in the board file). The block is
  non-cacheable on the M33 (`zephyr,memory-attr = <DT_MEM_ARM_MPU_RAM_NOCACHE>`): the DCACHE caches
  what the MPU marks cacheable (RM0506 Rev 2, p. 760), the block lies outside Zephyr's two MPU
  regions (code from `0x80100000`, data from `0x80a00000` up to `0x81200000`), and Zephyr has no
  cache flush or invalidate on this chip (`CONFIG_CACHE_MANAGEMENT` and `CONFIG_DCACHE` are off, so
  OpenAMP's calls to them do nothing). The node's compatible is `"zephyr,memory-region",
  "mmio-sram"`, because the `mmio-sram` binding alone rejects `zephyr,memory-attr`.
- `prj.conf`: `CONFIG_IPM`, `CONFIG_OPENAMP`, `CONFIG_OPENAMP_MASTER=n` (Linux is the side that sets
  up the rings), `CONFIG_OPENAMP_RSC_TABLE`, 8 slots per direction, a 1 KB heap (OpenAMP's libmetal
  allocates with `k_malloc`). `CONFIG_IPM_STM32_IPCC=y` comes by itself, because the device tree
  has an enabled IPCC node.
- The `.elf` carries a `.resource_table` section of 88 bytes in the code region (at `0x80126540`
  in the build of 2026-12-18 that sends the spectrum; the address moves when the code changes).
- With the overlay alone (2026-12-09, fan on), the sampling ran as before: 3235 Hz, no dropped
  samples, no bad buffers, FFT of 3 axes 5.02 ms.
- On the board (2026-12-09), with the `prj.conf` lines: dmesg no longer logs `no resource table
  found for this firmware`, but `assigned reserved memory node vdev0buffer@812fa000`, `registered
  virtio0 (type 7)` (type 7 is RPMsg, `VIRTIO_ID_RPMSG` in Linux's `virtio_ids.h`) and
  `virtio_rpmsg_bus virtio0: rpmsg host is online`. No channel was announced at that point.
- `src/linux_link.c` (from 2026-12-09), its own thread at priority 6, the lowest of mine, with a
  2 KB stack: it describes the shared memory and the resource table to libmetal and enables the
  IPCC doorbell; waits until Linux writes `DRIVER_OK` into the table's status byte, throwing away
  the cached copy of the table before each read (ADR-0012); creates OpenAMP's virtio device and its
  two rings at the addresses Linux wrote into the table (ring 0 M33 → Linux, ring 1 Linux → M33),
  with RPMsg on top; opens the endpoint `rpmsg-raw` with any free address; then, on each doorbell,
  lets OpenAMP read ring 1. A message `next` (or `next\n`, as `echo` sends it) that arrives at the
  endpoint sets the atomic flag `requested_spectrum` (declared in `linux_link.h` for the FFT
  thread); anything else is only reported on the console. Until 2026-12-17 it answered `start`
  with `hello` instead. `linux_link_send()` sends one message for the FFT thread, so OpenAMP stays
  in this file. It refuses anything over 496 bytes, because `rpmsg_send()` never splits a message
  and cuts a longer one to the slot size without an error (OpenAMP's `rpmsg_virtio.c`, lines
  527-528).
- On the board (2026-12-10): the M33 prints `RPMsg: ready` and `door rpmsg-raw open at 0x400`
  (OpenAMP gives the first free address above the 1024 reserved ones, `RPMSG_RESERVED_ADDRESSES`
  in `rpmsg.h`), dmesg logs `creating channel rpmsg-raw addr 0x400`, and `/dev/rpmsg0` appears.
  Linux and the M33 start in parallel, and the M33 has seen both orders: `DRIVER_OK` already set
  at its first read (status `0x07`), and once only `ACKNOWLEDGE` (`0x01`), with `DRIVER_OK` 30 ms
  later by the M33's count (dmesg: `rpmsg host is online` 67 ms after `remote processor m33 is now
  up`). The "after N ms" the M33 prints includes the time spent printing to the console, so it is
  only approximate. Sampling unchanged: 3243-3245 Hz, no dropped samples, no bad buffers.
- Messages both ways (2026-12-14): Linux writes `start`, the M33 prints `RPMsg: start from 0x400,
  replied hello`, and Linux reads `hello`. Linux numbers its own endpoints from 1024 too
  (`RPMSG_RESERVED_ADDRESSES` in `virtio_rpmsg_bus.c`), so its endpoint for `/dev/rpmsg0` is also
  `0x400`: the two sides' numbers are independent. Two rules for the Linux program, from
  `rpmsg_char.c`: only one program at a time can open `/dev/rpmsg0` (a second `open()` gets
  `EBUSY`, line 143), so the same program writes the commands and reads the replies; and each
  `read()` takes one whole message and throws away what does not fit in the buffer (lines
  235-244), so it must read with a buffer of at least 496 bytes. The shell's `read` command reads
  one byte at a time and so lost the reply; the test that worked, in one shell:
  `exec 3<>/dev/rpmsg0`, `echo start >&3`, `dd bs=496 count=1 <&3`, `exec 3<&-`.
- The spectrum (decided 2026-12-15, sent from 2026-12-18; ADR-0014, ADR-0017): Linux writes `next`
  to ask for one spectrum (first when it wants spectra, then after each complete one), and the link
  thread sets the flag `requested_spectrum`. After each FFT, the FFT thread gives the buffer back to
  the sampler and, if the flag is set, clears it and sends that spectrum in 27 messages. A program
  that stops asking (it ended, crashed or hangs) leaves at most one spectrum queued. Part 0 carries
  the measured rate, the samples per axis and the dropped-sample and bad-buffer totals; parts 1-26
  carry the amplitudes in mg (32-bit floats) of bins 0-1024 of X, then Y, then Z, 122 per message.
  Every message starts with an 8-byte header: a spectrum number and a part number. Several `next`
  before one FFT still give one spectrum, and anything else (`start`) is reported as an unknown
  message (checked 2026-12-17).
  - `src/spectrum_message.h` holds the messages as C structs, in standard C so the Linux program
    can use the same file: only fixed-size types, the 4-byte fields first and the spare bytes
    written out, so the compiler adds no padding; `_Static_assert`s stop the build unless the
    header, part 0 and a data message are 8, 24 and 496 bytes.
  - Every full buffer takes a spectrum number, sent or not (bad, or not requested), so a spectrum
    Linux did not get shows as a jump. Part 0's information is copied before the buffer goes back
    to the sampler, which may refill it at once. `send_spectrum()` sends part 0, then parts 1-26
    with 122 floats each from `spectrum_mg` read as one list of 3075 (25 in the last part); it
    stops at the first failed send. The two messages are `static` (a data message is 496 bytes,
    the stack 2 KB), reused for every part, since `rpmsg_send()` copies the bytes out.
  - On the board (2026-12-18), one request and its read in one shell:
    `exec 3<>/dev/rpmsg0; echo next >&3; dd bs=496 count=27 <&3 | wc -c; exec 3<&-` read
    `25+2 records` (25 full messages of 496 bytes, parts 0 and 26 shorter) and 12532 bytes,
    exactly the 27 messages. In a second run, five requests got spectra 0, 1, 3, 5 and 6; the gaps
    are buffers computed with no request waiting.
  - Send time, the whole spectrum including any wait for a free slot: 0.89-1.66 ms over 6
    spectra, in two groups, about 0.9 ms and about 1.6 ms, under 0.3 % of the 630 ms between
    buffers; FFT of 3 axes unchanged (5.38-5.41 ms), no dropped samples. So the FFT thread keeps
    the sending (ADR-0017). Suspected, not checked: 27 messages need more than the 8 slots, and
    when the ring is full `rpmsg_send()` sleeps in 1 ms steps until Linux frees a slot
    (`rpmsg_virtio.c`), so the slower group would be one such sleep. Over the nine reader runs
    (2026-12-19): average 1.65 ms, maximum 3.40 ms, about 0.5 % of the time between buffers.
- Messages queue on Linux even while no program has `/dev/rpmsg0` open (read in ST's kernel 6.6,
  confirmed on the board 2026-12-15). For each message, `rpmsg_char` copies it into a newly
  allocated kernel buffer at the end of the endpoint's queue, with no limit on the queue's length,
  and drops it only if that allocation fails (`rpmsg_ept_cb()`, `rpmsg_char.c` lines 101-121);
  `virtio_rpmsg_bus` then gives the slot back to the M33 whatever happened
  (`virtio_rpmsg_bus.c` lines 767-768), so the M33 never runs out of slots because of a slow or
  missing reader. Closing the file empties the queue once (line 195), but the receive callback
  stays: `rpmsg-raw` uses the channel's default endpoint, which `release` does not destroy (lines
  186-189, 503). Test with a firmware that replied 3 s late: open, write `start`, close at once;
  the M33 replied while the file was closed; opening it again, `dd` read `hello` at once.
- Build of 2026-12-18 (sending the spectrum): 153.4 KB in the code region, 75.4 KB of RAM (the
  two messages add 520 bytes).

### SPI1 from the M33 (wire test, 2026-11-26)

The ADXL345 breakout on jumper wires to CN12, with the HAT's connections (read from
`kicad-hat/kicad-hat.kicad_pcb`: J1 pin n = CN12 pin 16 + n):

| Breakout (SEN0032 J1) | CN12 pin | Signal |
|---|---|---|
| 1 GND | 20 | GND |
| 2 VCC | 17 | 3V3 (3.29 V measured on the breakout's decoupling capacitor) |
| 3 CS | 24 | PD2 |
| 4 INT1 | 22 | PD13 |
| 5 INT2 | 26 | PC7 |
| 6 SDO (MISO) | 21 | PD1 |
| 7 SDA (MOSI) | 19 | PI5 |
| 8 SCL (SCK) | 23 | PD11 |

- Linux leaves SPI1 alone: its node `/soc@0/bus@42080000/spi@40230000` is `disabled`, no `/dev/spidev*`.
- `vibration-m33` overlay (`boards/stm32mp215f_dk_stm32mp215fxx_m33.overlay`): the ADXL345 as a child
  of `spi1` (`compatible = "adi,adxl345"`, 1 MHz at the time; 3.07 MHz now, see below), chip
  select as a GPIO on PD2 (`cs-gpios`) instead of the SPI block's hardware NSS, so NSS is left out
  of `pinctrl-0`. Zephyr's ADXL345 driver is not built (`CONFIG_SENSOR` off): the app reads the
  register itself, SPI mode 3 (CPOL = 1, CPHA = 1).
- Result: reading register 0x00 (DEVID) returns 0xE5, the fixed ID (ADXL345 Rev. G, p. 24; SPI mode
  and read bit, p. 14). So SPI1 works from the M33 with ST's boot setup, on the HAT's pins.
- Interrupts (same day): `int1-gpios` (PD13) and `int2-gpios` (PC7) added to the `accel` node, both
  inputs with an interrupt on the rising edge (the build enables the EXTI driver,
  `CONFIG_EXTI_STM32`). The ADXL345 runs at 100 Hz (`BW_RATE` 0x0A, Table 7, p. 13) with DATA_READY
  enabled (`INT_ENABLE` bit 7, p. 26), sent to INT1 and then to INT2 (`INT_MAP` bit 7, p. 26), 2 s
  each. The interrupt handler only counts and gives a semaphore; `main()` reads the six data
  registers, which clears DATA_READY (p. 19). Both pins delivered interrupts to the M33.
- A new overlay or `boards/` file needs a pristine build (`west build -p always`): the build
  directory keeps the file list from its first configuration.

### The app, rebuilt step by step (from 2026-11-28)

I restarted `vibration-m33` from an empty folder, one step at a time: a line on the M33 console (CN1),
LD3 blinking, the ADXL345's DEVID (0xE5), measuring at 100 Hz with one DATA_READY interrupt per
sample, two buffers and the FFT, and then (2026-12-01 to 2026-12-06) the sensor's FIFO with a
watermark interrupt (ADR-0010) and 3200 Hz, and from 2026-12-08 RPMsg with Linux. INT2 is not in
the rebuilt app.

The app is split by job, in `firmware/vibration-m33/src/`:

| File | Job |
|---|---|
| `main.c` | start-up only: LD3, then the sensor, then the interrupt; LD3 steady on if a step fails. Then `main` becomes the sampler |
| `cache.c` | turns the M33's data cache on before any driver starts (`SYS_INIT`, `PRE_KERNEL_1`, ADR-0009) |
| `status_led.c/.h` | LD3 (PH12): blinks while all is well, steady on after a failure |
| `adxl345.c/.h` | the sensor over SPI1: registers, ID check, start measuring (empty what an earlier run left in the FIFO, then rate, range, FIFO in stream mode), enable the watermark interrupt, read the Overrun bit, the FIFO's entries and one X/Y/Z sample. The register defines stay private to the `.c` |
| `sampler.c/.h` | INT1 interrupt and semaphore, the two buffers and their queues, the sampling loop: empties the FIFO on each watermark interrupt, measures the rate between interrupts, marks buffers with lost samples bad |
| `fft.c` | the FFT thread (`K_THREAD_DEFINE`, priority 5, 2 KB stack): checks at start-up that CMSIS-DSP has tables for `SAMPLES_PER_AXIS`, skips and counts bad buffers, runs an FFT of each axis of every good buffer into the whole spectrum in mg (`spectrum_mg`, bins 0 to N/2) and prints its three strongest peaks; after giving the buffer back, sends the spectrum if Linux requested one (`send_spectrum()`, timed) |
| `timing.c/.h` | measures how long things take with the cycle counter: adds up times, gives the average and the worst case. Used by the sampler and the FFT thread |
| `linux_link.c/.h` | the link to Linux over RPMsg, in its own thread (priority 6, 2 KB stack): waits for Linux, connects OpenAMP to the rings, opens the endpoint `rpmsg-raw`, wakes OpenAMP on each doorbell and sets `requested_spectrum` when Linux writes `next`; `linux_link_send()` sends one message (see RPMsg in my app) |
| `spectrum_message.h` | the layout of the spectrum messages (ADR-0014) as C structs with size checks, and `SAMPLES_PER_AXIS` (2048), the buffer and FFT size both sides use; standard C, and `vibration-reader` builds from this same file |

- Data: X, Y, Z as signed 16-bit raw units, two's complement, low byte first (p. 27).
  `DATA_FORMAT` is written while the sensor is in standby, and read back: 10-bit, 4-wire SPI,
  interrupts active high (p. 27). At 100 Hz it was 0x00, ±2 g, 256 raw units per g typical (the
  datasheet calls a raw unit "LSB"), 230 to 282 from chip to chip (p. 3); at rest my sensor read a
  total of about 1.05 g, inside that spread. For 3200 Hz it is 0x01, ±4 g, 128 raw units per g
  (p. 3): at 3200 Hz the ±2 g mode's lowest bit is always 0 (p. 32), so both give 7.8 mg steps,
  and in ±4 g every bit is real (ADR-0011).
- Ping-pong buffers: buffers A and B, `SAMPLES_PER_AXIS` each (256 at 100 Hz, 2048 at 3200 Hz), one
  array per axis. The sampler (the main thread, priority 0, the higher one) fills one while the FFT
  thread works on the other. Two message queues pass buffer pointers: `full_q` (sampler to FFT
  thread) and `free_q` (FFT thread back to sampler), so a buffer is always in one queue or held by
  one thread. If no buffer is free when a sample arrives, the sample is still read from the FIFO but
  thrown away, and counted in `dropped_samples_total`.
- FIFO (ADR-0010): stream mode with a watermark of 16 (`FIFO_CTL` 0x90, p. 27-28; the FIFO keeps
  the newest 32 samples, p. 21), the watermark interrupt on INT1 (`INT_ENABLE`, `INT_MAP` bit 1,
  p. 26). On each interrupt the sampler reads `INT_SOURCE` first, because reading the data clears
  its Overrun bit (p. 20, p. 27), then `FIFO_STATUS` (entries, bits 5:0, p. 28), then that many
  samples, one 7-byte read each; CS goes high between reads, which the FIFO needs above 1.6 MHz SPI
  (p. 21). A sample that arrives during the reads stays in the FIFO for the next batch. With a
  watermark every 16 samples, the sampler may be up to 16 sample periods late before the FIFO
  overruns: 160 ms at 100 Hz, 5 ms at 3200 Hz. A 500 ms safety timeout empties the FIFO if an
  interrupt was missed (INT1 would otherwise stay high and give no new rising edge).
- Sample rate per buffer: the watermark interrupt marks the moment the FIFO reached 16 samples.
  The sampler notes, at each batch's interrupt, the cycle counter and how many samples it had read
  before it; between two interrupts exactly as many samples arrived as were read in between, so
  two such notes give `rate_samples` in `rate_cycles`, and the FFT thread computes fs from them.
  Exact to the interrupts' timing, not to when each sample was read.
- Bad buffers: a buffer is marked bad when, while it fills, the Overrun bit is set, the sampler
  woke by its timeout instead of an interrupt, or an SPI read fails; a buffer that starts in a
  batch with an overrun is bad too, because its rate is measured from that batch's interrupt,
  before the loss. The FFT thread gives bad buffers back without an FFT and counts them. Tested on
  the board at 100 Hz (2026-12-06) with a one-off 1 s stall of the sampler: the half-full buffer
  was reported bad and skipped, the next buffers read 101.2 Hz, no samples dropped.
- 3200 Hz on the board (2026-12-06), sensor still on the desk, fan off: registers read back as
  written (`DATA_FORMAT` 0x01, `FIFO_CTL` 0x90, `BW_RATE` 0x0F, `POWER_CTL` 0x08); measured rate
  3241.7-3242.3 Hz, 1.3 % above 3200, the same ratio as at 100 Hz (101.3 Hz); no dropped samples
  and no bad buffers in normal running. Per sample: interrupt to sampler 4 µs (max 5), SPI read
  41 µs (max 45), storing 0 µs (max 6); FFT of 3 axes of 2048 samples 4.05 ms (max 4.06 ms),
  including the times the sampler interrupts it. Sampling takes about 0.73 ms per batch of 16,
  every 4.94 ms: about 15 % of the CPU.
- Restarting the firmware: stopping the M33 (remoteproc `stop`) does not stop the sensor, and
  standby keeps the FIFO's contents (ADXL345 Rev. G, p. 13), so the next start found a full FIFO
  with the Overrun bit set, and its first buffer was reported bad. `start_measuring()` now puts the
  sensor in standby, reads out every sample still in the FIFO and throws them away, which clears
  Overrun (p. 20), and only then sets it up. Tested on the board (2026-12-06): after a stop and a
  start, the first buffer is good and no buffer is bad.
- Result on the board (2026-11-30, before the FFT): A and B alternate every 2516-2518 ms with no
  dropped samples. The mean of 256 samples moves by about 1 mg at rest, against about ±4 mg for a
  single sample.
- FFT, per axis: mean removed, Hann window, real FFT (`arm_rfft_fast_f32`), the size of each bin
  (`arm_cmplx_mag_f32`), then the three strongest of bins 1 to N/2 - 1 (`arm_max_f32`): after
  each one, 3 bins on each side are set to 0, since the Hann window spreads one frequency over about
  2 bins each way and the next search would otherwise find the same peak again. Two real peaks
  closer than about 5 Hz show as one. With the three searches, the FFT of 3 axes takes 5.03 ms
  instead of 4.05 ms (2026-12-06); the reason for the extra 1 ms is not checked. Later builds that
  changed only other files moved it again: 5.02 ms (2026-12-09, overlay), 5.20 ms (2026-12-09,
  RPMsg thread), 4.21 ms (2026-12-10, endpoint). The FFT's own code did not change, so the cause
  lies outside it; where the code lands in memory, through the cache, is suspected, not checked.
  Bin k is k × fs / N, with fs from the buffer's rate measured between watermark interrupts: at 100
  Hz and N = 256, 0.396 Hz per bin up to 50.6 Hz (fs / 2); at 3200 Hz and N = 2048, 1.56 Hz per bin
  up to 1600 Hz (at a measured 3243 Hz, 1.58 Hz per bin up to 1622 Hz). The amplitude is scaled to
  mg (× 4 / N for the FFT and the window, then raw units to mg); checked on my PC with the same
  CMSIS-DSP code: a sine of 100 raw units on a bin reads 99.6, up to about 15 % low halfway between
  two bins. Enabled in `prj.conf` with `CONFIG_FPU`, `CONFIG_FPU_SHARING` (the M33's
  single-precision FPU, DS14556 Rev 2, p. 5) and `CONFIG_CMSIS_DSP`. The size-independent
  `arm_rfft_fast_init_f32()` keeps the tables of every FFT size in flash (2026-11-30, N = 256: 125.5
  KB of code against 48.6 KB with `arm_rfft_fast_init_256_f32()`); kept so that `SAMPLES_PER_AXIS`
  can change. It accepts only powers of 2 from 32 to 4096 (CMSIS-DSP, `arm_rfft_fast_init_f32.c`);
  the FFT thread checks its result at start-up, prints an error and lights LD3 otherwise.
- Whole spectrum (2026-12-17): `compute_spectrum()` fills `spectrum_mg[3][1025]`, the amplitude
  in mg of bins 0 to N/2 for X, Y, Z, the array that goes to Linux (ADR-0014). CMSIS-DSP packs the
  N/2 + 1 bins into N floats: `fft_out[0]` is bin 0 and `fft_out[1]` is bin N/2, both real, then
  (real, imaginary) pairs for bins 1 to N/2 - 1 (`arm_rfft_fast_f32.c`, lines 508-523), so those
  two are unpacked on their own. Bins 1 to N/2 - 1 are scaled × 4 / N as before; bins 0 and N/2,
  which have no negative-frequency twin, × 2 / N. `find_peaks()` searches a copy
  (`peak_search`), so the spectrum is not erased; its peaks are the same as before by
  construction (same scaling, same bins searched). RAM +12.0 KB (62.9 → 74.9 KB). FFT of 3 axes
  with the copies and scaling: 5.42-5.45 ms (4.21 ms before), more than the added work explains;
  cause not checked (the cache is suspected, as above). With the fan off (2026-12-18) the peaks
  were 202.6-202.7, 405.2-405.5 and 607.8-608.2 Hz at 2-6 mg, as on the desk before the change
  (202.9, 405.8, 608.7 Hz at 3-6 mg): the scaling of the kept spectrum is confirmed on the board.
- Memory at N = 2048 (build of 2026-12-06): 60.5 KB of RAM (13.9 KB at N = 256), about 26 bytes per
  sample of `SAMPLES_PER_AXIS`: the two buffers (3 axes × 2 bytes × 2 buffers) and the FFT's float
  arrays. The code region holds 148.0 KB, of which 24.9 KB is the starting copy of the two buffers
  (the `datas` section): they are declared with their names `'A'`, `'B'` filled in, so the linker
  keeps the whole arrays as initialized data.
- FFT results on the board (2026-11-30): still on the desk, the strongest bin of each axis is about
  1 mg at a random frequency (the noise floor: the noise spreads over all bins). Shaken by hand at
  about 2 Hz: 2.0-2.4 Hz, up to 138 mg. On a running kitchen mixer: sitting loosely, 65-171 mg on
  all three axes at 39-49 Hz, wandering (rattle); held firmly, mostly Y, 508-643 mg at 45-49 Hz.
  At 100 Hz a faster vibration folds back below 50.6 Hz (aliasing), so whether 45-49 Hz is the
  mixer's real frequency is not known.
- Data cache (2026-12-01): the M33 runs my code and data from DDR (`0x80100000`, `0x80a00000`), and
  both its caches are off after reset (read on the board: `ICACHE_CR = 0x00000004`,
  `DCACHE_CR = 0x00000000`, bit 0 EN = 0; RM0506 Rev 2, p. 746, p. 767); Zephyr v4.5.0 does not
  turn them on for this chip. `cache.c` turns the DCACHE on early in the boot (ADR-0009). It caches
  what the MPU marks cacheable, which in Zephyr's setup is my code and data region (p. 760), and my
  code is fetched over the same system bus, so it speeds up both. The DCACHE runs on the M33's
  S-AHB bus clock (p. 757), so it needs no clock set-up first. Same app, DCACHE off then on: FFT of
  3 axes 10.2 ms → 0.37 ms, interrupt to sampler 141 → 6 µs, storing a sample 34 → 1 µs. The ICACHE
  stays off: it only caches `0x00000000`-`0x1FFFFFFF` (p. 740).
- SPI1 clock: SPI1's input clock is 49.12 MHz (from Zephyr's clock driver, which reads the RCC), and
  SPI1 only divides it by 2 to 256 (`SPI_CFG1` MBR, RM0506 Rev 2, p. 3820). The driver picks the
  fastest result not above `spi-max-frequency`, so asking for 1 MHz gave /64 = 767 kHz and 2 MHz
  gave /32 = 1.53 MHz (read from `SPI_CFG1` on the board). Only /16 = 3.07 MHz lies between the
  ADXL345's 2 MHz minimum for 3200 Hz and its 5 MHz maximum (ADXL345 Rev. G, p. 14), so the overlay
  asks for 5 MHz and gets 3.07 MHz. DEVID and the data stay correct at 3.07 MHz on the jumper wires.
- Time per sample, measured by the sampler with the cycle counter through `timing.c` (DCACHE on,
  SPI 3.07 MHz) and printed once per buffer, together with the FFT's time since start-up (average
  371 µs, worst 375 µs): interrupt handler to sampler running 5 µs (max 18), the 7-byte SPI read
  39 µs (max 50; about 18 µs on the wire, the rest the polling SPI driver), storing it 1 µs (max 4).
  The interrupt entry before my handler is not included.

Measured sample rate, both times against the M33's uptime clock (`k_uptime_get()`): counting INT1
interrupts per second gave 101 or 102, about 101.4 Hz on average; the fill time of a buffer
(255 intervals in 2516-2517 ms) gives 101.3 Hz, and 101.4 Hz in the FFT runs on the desk. During
the mixer test it read 100.8-101.0 Hz, with no dropped samples (cause not known). The ADXL345 makes
its rate from its own clock, and its datasheet gives the output data rate range (0.1 to 3200 Hz)
but no accuracy figure (ADXL345 Rev. G, p. 3). Which of the two clocks is off is not known (see open
items). The spacing is steady, so a measured rate can be used by the FFT. With the FIFO
(2026-12-06), measured per buffer between watermark interrupts with the M33's cycle counter:
101.1-101.3 Hz.

## Hardware

### Inventory (what exists today)

Received from the Mouser order (2026-11-11):
- STM32MP215F-DK (511-STM32MP215F-DK).
- SEN0032: DFRobot ADXL345 triple-axis accelerometer breakout (I2C and SPI). Connector J1: 1 GND,
  2 VCC, 3 CS, 4 INT1, 5 INT2, 6 SDO, 7 SDA, 8 SCL (in SPI mode SCL = SCLK, SDA = data in, SDO = data
  out). An on-board regulator feeds the chip; no level shifting or pull-ups on the signals
  (SEN0032 schematic 2.0; ADXL345 Rev. G, p. 6). Measured 3.30 V on C2 both with VCC = 5 V and with
  VCC = 3.3 V (2026-11-19).
- DFR0251: DFRobot Gravity digital 16 A relay module, 1 channel, 5 V DC supply. Control connector
  D, +, −; contacts COM, NO, NC. Relay Hongfa HF152FD, 1 Form C: contact ratings are given for AC
  only, and the max. switching power curve (not labelled AC or DC) allows far more than 3 A at 5 V;
  contact resistance 100 mΩ max (HF152FD Rev. 1.00, p. 1, p. 3). To confirm on the test rig before
  phase 6.

Already owned: Raspberry Pi Zero 2 W, Raspberry Pi Pico (logic analyzer), USB-UART adapter (for the
A35 console on CN2 and the M33 console on CN1 during development; the test rig uses the Pi Zero's
own UART instead, ADR-0008), microSD card reader, power supply for the board (Samsung USB-C charger,
15 W, 5 V / 3 A, with a USB-C to USB-C cable), a second USB-C to USB-C cable (breakout to board in
the test rig), power supplies for the Pi Zero and the Pico with two USB-A to micro-USB cables,
2 microSD 32 GB, passives, jumper wires and cables, Nucleo-F411RE (not used in this project).
Note: ST verified only SanDisk Class 10 / UHS-1 microSD cards for this board. The card for the board
is a SanDisk, marked Class 10 and A1.

Received: soldering iron, solder wire, multimeter (2026-11-13); side cutter, 5 V fan (by 2026-11-15).
The fan is a Waveshare Fan-4010-5V (40 x 40 x 10 mm, 3-pin connector, 9 blades counted); Waveshare
does not publish its speed.

Ordered on 2026-11-26, not received yet:
- 3 HAT boards from Aisler (see System parts and status).

Received from the parts order of 2026-11-26 (by 2026-11-28):
- The HAT's parts: EEPROM 24LC256-I/PG (PDIP-8, lead-free; 24XX256 Rev. M, p. 25), a DIP-8 IC
  socket, a 2x7 female header (CN12 side), a 1x8 female header (sensor cable), a 1x9 male header
  (test pins), all 2.54 mm pitch, and an M2 brass male-female standoff kit. Already in stock: the
  resistors (4.7 kΩ, 330 Ω, 47 kΩ, 10 kΩ), two 100 nF capacitors, the green LED and the button.
- Two USB-C female breakouts for the test rig's power path, with VBUS, GND, CC1, CC2, D+/D- and SBU
  on through-hole pads and no resistors on CC (checked on the listing), so CC passes straight
  through from the charger to the board. Silkscreen: 2x VCC (= VBUS), 2x GND, CC1, CC2, DP1/DN1,
  DP2/DN2 (D+/D- for each plug orientation), SBU1, SBU2. Two rows of 6 pins; facing pairs VCC-VCC,
  CC1-SBU2, DP1-DN2, DN1-DP2, SBU1-CC2, GND-GND. Not for a breadboard: both rows land in the same
  strip and short each facing pair (CC to SBU, D+ to D-). Both have their header pins soldered
  (2026-11-28). Pass-through tested on 2026-11-28: charger → breakout → 4 jumper wires (VCC, GND,
  CC1, CC2) → breakout → board, and the board boots normally, so CC reaches the board and the charger
  turns on VBUS. Measured VCC-GND with the board running: 5.02 V on the charger-side breakout,
  5.1 V on the board-side one (measured one after the other; the difference is within the charger's
  and the meter's variation, not a real gain). The board rebooted once while I measured: the
  multimeter probe touched a CC pin, and the charger switched VBUS off (it watches CC). Moving and
  shaking the breakouts and the jumper wires hard does not interrupt the power.

### Board facts: STM32MP215F-DK

Platform: 1x Cortex-A35 at 1.5 GHz, Cortex-M33 at 300 MHz, 2 GB LPDDR4, no NPU, no eMMC, 100 Mbit
Ethernet, USB-C power, M.2 E-Key slot, 40-pin GPIO expansion header.

Observed on the physical board and in ST documentation:

| Item | Fact | Source |
|---|---|---|
| Boot storage | microSD slot, silkscreen "SD CARD", reference CN7, 8 contacts | photo, ST hardware description wiki |
| microSD interface | SDMMC1, 4 data bits, High Speed mode at 50 MHz and 3.3 V (about 25 MB/s at most). UHS-I is not supported, so this is the board's maximum. Measured on the board: `/sys/kernel/debug/mmc0/ios` shows `clock: 50000000 Hz`, `timing spec: sd high-speed` | UM3571 Rev 1, p. 17, section 8.2.2 |
| Boot mode switches | SW2 = BOOT0, BOOT1; SW1 = BOOT2, BOOT3. ON = 1 (pin tied to VDDIO through 1 kOhm). microSD boot (A35): BOOT0 ON, others OFF (0b0001). All OFF (0b0000) = UART/USB flash programming. Read only at reset. Valid with the default boot OTP (0b00). Current position: 0b0001 (microSD boot) | UM3571 Rev 1, p. 13, Tables 4-5; schematic B-02, sheet 14; DS14556 Rev 2, p. 14, Table 5 |
| Programming mode | With the switches at 0b0000, LD5 blinks at about 3-4 Hz (Boot ROM waiting, PH4) | observed on the board (2026-11-13) |
| STLINK | CN5: STDC14 debug connector, 14 pins in 2 rows of 7. Carries SWD/JTAG and the A35 console (USART2). Pitch about half of CN12's (by eye), consistent with STDC14 | UM3571 Rev 1, p. 2; MB2059 schematic B-02, sheet 3; counted on the board |
| Display | FFC connector CN8, silkscreen "DISPLAY" | photo, ST wiki |
| Ethernet | RJ45, reference CN11 | photo |
| GPIO expansion | 40-pin header CN12: 3V3 on pins 1, 17; 5V on pins 2, 4 (`5V_VIN`, the output of the eFuse U14, see Power and USB); SPI1 on pins 19 (MOSI, PI5), 21 (MISO, PD1), 23 (SCK, PD11), 24 (NSS, PD2). Other pins checked on the schematic: 18 = PB14, 22 = PD13, 26 = PC7, 29 = PH13; 27 = PG0 (`ID_SD`), 28 = PC12 (`ID_SC`), with no pull-up resistors on the board. Plain I2C is an alternate function on pins 27/28 (I2C3_SDA on PG0, I2C3_SCL on PC12) and 3/5 (I2C1_SDA on PA2, I2C1_SCL on PG13). Each of these pins has no other connection on the board. I/O at 3.3 V (VDDIO, from LDO2): all HAT pins are on VDDIO; only VDDIO2 (PE6-PE15) runs at 1.8 V, and no CN12 pin uses it. Errata in UM3571: pin 16 (SDMMC3.CMD) is PD12, not PH8 (PH8 is the M33 console RX on CN1). The schematic names the CN12 signals with Raspberry Pi GPIO numbers (`EXP_GPIO2` to `EXP_GPIO27`) and `ID_SD`/`ID_SC` on pins 27/28. The odd-pin row is about 3.5 mm from the board's edge (measured with a ruler) | UM3571 Rev 1, p. 26, Table 17; schematic B-02, sheets 3 and 12 of 14; DS14556 Rev 2, Table 13, p. 73, 77, 80, 81; UM3571 Rev 1, p. 11; schematic B-02, sheets 4 and 5 of 14; edge distance measured on the board |
| Consoles | CN2 "VCPA35": Cortex-A35 console, USART2 (PA4 TX, PA8 RX). CN1 "VCPM33": Cortex-M33 console, UART4 (PH7 TX, PH8 RX). 3-pin headers, pin 1 = board RX, pin 2 = GND, pin 3 = board TX. CN2 pins 1 and 3 go straight to the MPU's USART2_RX/USART2_TX, with no level shifter, so the console is at VDDIO, 3.3 V. A35 console: 115200 baud, Linux device ttySTM0 | UM3571 Rev 1, p. 9, p. 28, p. 30; schematic sheet 3; UM3571 Rev 1, p. 11 (VDDIO); `captures/boot-time/st-starter_first-boot_untimed.log` line 207 |
| Silicon revision | The chip reports Rev.Z (UM3571 lists revision "Y"). ES0628 errata must be read for Rev.Z | `captures/boot-time/st-starter_first-boot_untimed.log` lines 1, 91; UM3571 Rev 1, p. 33 |
| Power and USB | CN10 is the only USB connector: USB Type-C, 5 V power input and USB 2.0 data (device). Its CC1/CC2 lines go to ADC inputs ANA0/ANA1 to detect the current the power source offers (0.5, 1.5 or 3 A). Also used for flashing with STM32CubeProgrammer (UART/USB boot switch position). Checked on the board. VBUS goes through the electronic fuse U14 (STEF05SGR) and becomes `5V_VIN`. Each CC line has a pull-down (1.2 kΩ + 3.9 kΩ), which the charger needs to see before it turns on VBUS | UM3571 Rev 1, p. 11, section 7.4.2; p. 16, section 8.1; schematic B-02, sheet 8 of 14 |

## Open items and unverified facts

1. Secure boot flow on the MP21 (TF-A, OP-TEE, signed FIT): not verified. Required before phase 4.
2. Every small systemd job takes 0.3-0.8 s during boot (even mounting a tmpfs), so systemd still takes
   8.8 s. Not verified why; reading programs from the SD card (50 MHz, the board's maximum) is
   suspected.
3. ST's `stm32mp-calibration.timer` recalibrates the internal oscillators HSI/CSI every few seconds.
   What depends on these oscillators on this board is not checked (RM0506).
4. `stm32_lptimer` is kept: whether the built-in clock driver `CLKSRC_STM32_LP` needs it is not
   verified.
5. Development logins: root has an empty password (`/etc/shadow`), dropbear accepts it (`-B` in
   `/etc/default/dropbear`), and the serial console logs in as root automatically. The first two come
   from `EXTRA_IMAGE_FEATURES ?= "debug-tweaks"` in `local.conf` (ST's template), the autologin from
   ST's getty setting. Anyone on the network can log in as root over SSH. To remove for the product
   in phase 4: no `debug-tweaks`, SSH with keys only, no autologin.
6. INA219 current-sensor breakout for the test rig, not bought yet (the shop of the 2026-11-26 order
   had none). It goes in series in VBUS between the two USB-C breakouts, next to the relay, and the
   Pi Zero reads it over I2C. Before buying: check that it is the INA219 chip, that its shunt
   (usually 0.1 Ω) covers up to 3 A at 5 V, and that it runs on the Pi Zero's 3.3 V.
7. SPI1's DMA on the M33: not tested. Zephyr v4.5.0 does not list DMA as supported for this board,
   although ST's SPI driver has DMA support (`SPI_DMA_CHANNEL` in `drivers/spi/spi_stm32.c`). Not
   needed for sampling at 3200 Hz (ADR-0010); a possible later addition on top of the FIFO. With
   the data cache on, DMA into DDR would need the cache handled around each transfer. It does not
   change the HAT PCB.
8. Test rig console (ADR-0008), before phase 6: configure the Pi Zero (PL011 on GPIO14/15 with
   `dtoverlay=disable-bt`, its own serial login console off), and check that the Pi's TX, idling
   high at 3.3 V, does not feed current into the board's RX pin while the relay has cut the
   board's power (a series resistor on that line would limit it).
9. Exact sample rate for the FFT: the ADXL345 delivers about 101.1 to 101.4 samples per second of
    the M33's clocks at 100 Hz, not 100 (interrupt count, buffer fill time, and since the FIFO the
    rate between watermark interrupts), and 100.8 to 101.0 during a vibration test. Not known
    whether the sensor's clock is fast or the M33's is slow (the M33's clock source is not checked).
    The FFT uses the measured rate; to measure independently (logic analyzer, phase-3 proofs).
10. Peaks at the FIFO read rate (2026-12-06, 3200 Hz, sensor still, fan off): the strongest bin on
    X is at 202.6, 405.2 or 607.9 Hz in every buffer, multiples of the batch rate (3242 / 16 =
    202.6 Hz), 2-6 mg; Y and Z are mostly random (noise). With a watermark of 8 (batches at
    405.3 Hz), X moved to 405.4, 810.7 and 1216.1 Hz and never showed 202.6 or 607.9 again, so the
    peaks follow the M33's reading, not a real vibration. With a 5 µs wait after each sample read
    (CS high at least 5 µs, the FIFO's full delay, p. 21), the peaks did not disappear but grew:
    202.6 Hz on all three axes, Z 9-16 mg. So the FIFO's timing is not the cause; the likely cause
    is electrical, the SPI activity of each batch disturbing the sensor's measurement (not
    verified). To check with the logic analyzer on the jumper wires, and again on the HAT.
11. CS high time between two FIFO reads: not measured. Above 1.6 MHz SPI, CS must stay high long
    enough for a total delay of 5 µs before the next read (ADXL345 Rev. G, p. 21): at 3.07 MHz the
    address byte takes 2.6 µs, so CS must be high at least about 2.4 µs. The time between two
    `adxl345_read_xyz()` calls is a few µs of code plus the SPI driver's set-up; to measure with the
    logic analyzer.
12. Drifting low peak with the fan on (2026-12-17, cured mount): a peak on X and Y walks down one
    bin at a time over about 20 s, 44.3 → 42.7 → 41.1 → 39.5 → 37.9 Hz (9-14 mg), and one near
    398 Hz walks down with it (398.1 → 396.5 → 395.0 → 393.4 Hz). Neither is a multiple of the
    88.5 Hz rotation. Cause not known. The two stay about 4 x the rotation apart (398.1 - 44.3 =
    353.8 Hz, 4 x 88.5 = 354 Hz).
    Second case (2026-12-20, 85.4 Hz rotation, fan left untouched for about 14 hours, Y 70-73 mg and
    X about 11 mg at the rotation): on X a peak walks down from 161.4 to 150.3 Hz over about 30 s
    while another walks up from 865.5 to 879.6 Hz, and their sum stays on Z's 12 x rotation peak
    (159.8 + 867.1 = 1026.9, 156.6 + 871.8 = 1028.4, 150.3 + 879.6 = 1029.9 Hz, each equal to Z's
    peak in the same spectrum). X's third peak is the upper one minus the rotation (867.1 - 85.4 =
    781.7, 879.6 - 85.4 = 794.2 Hz). A light touch on the fan ends it, and X shows the rotation
    again. Sums and differences of frequencies point to something non-linear, such as a part
    rattling against a contact point (not verified). It has appeared after the setup was left
    untouched for many hours; my guess (not verified) is that the stiff jumper wires keep pushing
    on the sensor and the fan slowly settles into a position where this happens.
13. Spectrum reader when the M33 stops: the reader exits with a clear message (ADR-0019), but
    nothing starts it again yet. To do in phase 7: a udev rule that tags `/dev/rpmsg0` for systemd,
    and the service bound to it (`BindsTo=`), not tested on the board yet. Also open: whether the
    line `no message for 2000 ms, asking again` is enough to report that spectra stopped coming, and
    a test of the second `next` after a spectrum that was sent but never arrived whole (only the
    case where the M33 sent nothing was tested).
14. Stale first spectrum after a restart of the reader (2026-12-20): the first spectrum read can be
    old. Seen on the board: after Ctrl+C and a restart about 50 s later, the reader got spectrum
    221 at once, then 301 after 431 ms (`skipped 79`, about 80 buffers of 632 ms). The stopped run
    had already sent `next`, so the M33 sent 221 after the program closed `/dev/rpmsg0`, and its 27
    messages waited in the kernel's queue for the next run (messages queue while the file is
    closed, see RPMsg on the board). Harmless for printing; the detection must not treat such a
    spectrum as fresh (to decide when the detection is built).

## Decisions

ADRs in [decisions/](decisions/), using `decisions/adr-template.md`:
- [ADR-0001](decisions/0001-boot-without-initrd.md): boot without an initrd.
- [ADR-0002](decisions/0002-kernel-drivers-keep-drop.md): switch off kernel drivers for hardware the
  node does not use.
- [ADR-0003](decisions/0003-device-tree-disable-unused-hardware.md): disable unused hardware in the
  device tree with a patch.
- [ADR-0004](decisions/0004-accelerometer-adxl345.md): keep the ADXL345 as the vibration sensor.
- [ADR-0005](decisions/0005-current-measurement-on-test-rig.md): measure the board's current on the
  test rig, not on the HAT.
- [ADR-0006](decisions/0006-hat-on-cn12-pins-17-30.md): put the HAT on CN12 pins 17-30 only, powered
  from 3V3.
- [ADR-0007](decisions/0007-hat-button-rc-debounce.md): debounce the HAT button in hardware with
  an RC filter.
- [ADR-0008](decisions/0008-test-rig-console-on-pi-zero-uart.md): read the board's console with the
  Pi Zero's own UART in the test rig.
- [ADR-0009](decisions/0009-m33-data-cache-early-hook.md): turn on the M33's data cache in my own
  early boot hook.
- [ADR-0010](decisions/0010-adxl345-fifo-watermark-sampling.md): sample at 3200 Hz
  through the ADXL345's FIFO with a watermark interrupt.
- [ADR-0011](decisions/0011-adxl345-range-at-3200-hz.md): use the ADXL345's ±4 g,
  10-bit mode at 3200 Hz.
- [ADR-0012](decisions/0012-rpmsg-resource-table-fresh-reads.md): read the RPMsg resource table
  fresh from DDR until Linux is ready.
- [ADR-0013](decisions/0013-rpmsg-no-control-interface.md): remove the RPMsg control interface
  from the kernel and load `rpmsg_char` by an explicit alias.
- [ADR-0014](decisions/0014-rpmsg-spectrum-message-format.md): send the full spectrum over RPMsg
  in labelled messages, with an information message first.
- [ADR-0015](decisions/0015-rpmsg-start-stop-fft-thread-sends.md): start and stop the spectrum
  stream from Linux, and send it from the FFT thread. Superseded by ADR-0017: a crashed Linux
  program would leave the M33 sending without limit.
- [ADR-0016](decisions/0016-hat-button-long-press-trains-led-patterns.md): train with a long press
  of the HAT button, and show the state with LED patterns.
- [ADR-0017](decisions/0017-rpmsg-spectrum-on-request-fft-thread-sends.md): send one spectrum per
  request from Linux, from the FFT thread.
- [ADR-0018](decisions/0018-linux-programs-in-c.md): write the Linux programs on the board in C,
  sharing the message header with the M33.
- [ADR-0019](decisions/0019-reader-exits-when-m33-stops.md): the spectrum reader exits when the
  M33 stops, and systemd starts it again when `/dev/rpmsg0` appears.
- [ADR-0020](decisions/0020-m33-task-watchdog-on-iwdg3.md): watch the M33's threads with Zephyr's
  task watchdog on IWDG3, so Linux restarts a hung M33.

Decisions expected: boot chain and signing (phase 4), fuses and secure boot lock (end of week 7).
