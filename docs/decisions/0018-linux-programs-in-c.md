# ADR-0018: Write the Linux programs on the board in C

**Status:** Accepted
**Date:** 2026-12-19
**Phase:** 3

## Context

On Linux, a program of my own has to read the spectra the M33 sends over RPMsg. In phase 3 it
receives and checks them; in phase 7 the same program grows into the detection daemon: it learns
the healthy spectrum, compares each new one with it, sends alerts over MQTT with TLS, and drives
the HAT's button and LED. The language I pick now is the daemon's language, since a reader in one
language replaced later by a daemon in another would be work done twice.

The forces:

- The messages are defined in `firmware/vibration-m33/src/spectrum_message.h`, in standard C with
  fixed-size types and `_Static_assert` size checks, so that a program on Linux can use the same
  file. Both cores are little-endian with IEEE 754 floats (`readelf -h zephyr.elf`: "little
  endian", hard-float ABI; Linux on the A35 is aarch64).
- My image installs only what I list (`vibration-image.bb`: `IMAGE_INSTALL` is
  `packagegroup-core-boot` plus my own list), with a 512 MB rootfs, and has no Python today. In
  phase 5 the rootfs becomes read-only with dm-verity, and in phase 8 every package goes into the
  SBOM and the CVE report.
- What the daemon needs exists as C libraries in my Yocto layers: MQTT with TLS in `libmosquitto`
  (`meta-networking`, `mosquitto_2.0.22.bb`) and GPIO in `libgpiod` (`meta-oe`,
  `libgpiod_2.1.3.bb`). The Python equivalents exist too (`python3-paho-mqtt_2.0.0.bb`,
  `python3-gpiod_2.1.3.bb` in `meta-python`, on top of `python3_3.12.12.bb`).
- My layer already builds a C program into the image: `recipes-apps/vibration-hello` calls the
  cross-compiler directly and installs the binary.

## Options considered

### Option A: C
- How it works: a C program, cross-compiled by a recipe in my layer like `vibration-hello`. It
  includes `spectrum_message.h` and reads each message straight into its structs.
- Pros: one definition of the message format for both sides, checked by the same size asserts at
  build time. Adds only a small binary and the C libraries it links to. Linux system programming
  in C (`open`, `read`, `write`, `errno`, `poll()`, signals) is what embedded Linux work uses.
- Cons: more code than Python, especially for the statistics in phase 7; memory and buffer
  handling by hand, so mistakes can corrupt memory instead of raising an exception.

### Option B: Python
- How it works: a Python script, with the interpreter added to the image. It unpacks each
  message with `struct.unpack("<IB3x...", ...)`.
- Pros: faster to write and change; the statistics take fewer lines; errors raise exceptions with
  a traceback.
- Cons: the message layout is written a second time in another language, and nothing checks
  that it still matches the C header when one of them changes. Adds the interpreter, its standard
  library and the bindings to the image (size not measured), all to verify, update and list in
  the CVE report.

## Decision

Option A. A second copy of the message layout in another language can drift from the M33's
without any error, which is exactly what the shared header and its size checks prevent, and
keeping the image to what the node needs suits a device whose rootfs is verified and patched.
Python stays off the board: on my PC for tools such as plotting a saved spectrum, and on the test
rig.

## Consequences

- The Linux program includes the M33's `spectrum_message.h`; a change in the message format is a
  change to one file, and both builds check it.
- Each program is a recipe in my layer, cross-compiled by Yocto and listed in the image.
- The phase 7 statistics, MQTT and GPIO code are written in C against `libmosquitto` and
  `libgpiod`.
- Memory errors are possible and silent; the program needs careful bounds checks, and compiler
  warnings turned on.

## Interview angle

I wrote the Linux side in C so that both cores share one header for the message format, checked at
compile time, and the device image carries no interpreter it does not need.
