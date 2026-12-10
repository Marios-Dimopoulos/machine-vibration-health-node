# ADR-0013: Remove the RPMsg control interface and load rpmsg_char by an explicit alias

**Status:** Accepted
**Date:** 2026-12-10
**Phase:** 3

## Context

My M33 opens one channel, `rpmsg-raw`, and Linux's `rpmsg_char` turns it into `/dev/rpmsg0`.
`rpmsg_char` handles the name `rpmsg-raw` but only advertises the alias `rpmsg:rpmsg_chrdev`, so
udev cannot load it for my channel (kernel 6.6.129-stm32mp-r3.1, `drivers/rpmsg/rpmsg_char.c`,
lines 524 and 568).

It still gets loaded today, by accident: `virtio_rpmsg_bus` also creates a control device, udev
loads its driver `rpmsg_ctrl`, and `rpmsg_ctrl` depends on `rpmsg_char`. On my board, with no alias
file, `/dev/rpmsg0` appeared, and `lsmod` showed `rpmsg_char ... 1 rpmsg_ctrl` (2026-12-10).

The control device, `/dev/rpmsg_ctrl0`, "allows user-space programs to create endpoints with
specific service name, source and destination addresses" (`drivers/rpmsg/Kconfig`, lines 18-24).
I never need that: my channel is fixed. Keeping it leaves a way for a Linux program to talk to the
M33 outside my design, and my `/dev/rpmsg0` depends on how two modules happen to depend on each
other.

## Options considered

### Option A: Kernel config without rpmsg_ctrl, plus an alias file
- How it works: a config fragment in my layer sets `# CONFIG_RPMSG_CTRL is not set` (allowed: it
  depends only on `RPMSG` and `RPMSG_CHAR`, `Kconfig` line 20); a recipe installs
  `/etc/modprobe.d/rpmsg.conf` with `alias rpmsg:rpmsg-raw rpmsg_char`.
- Pros: the module is not in the image at all, so nobody can load it.
- Cons: a kernel rebuild.

### Option B: Blacklist rpmsg_ctrl, plus the same alias file
- How it works: the same `rpmsg.conf` also holds `blacklist rpmsg_ctrl`, so udev never loads it.
- Pros: no kernel change, one small file.
- Cons: the module stays in the image; root can still load it with `modprobe rpmsg_ctrl`.

## Decision

Option A. If a feature I do not use can be left out of the kernel, I leave it out instead of
hiding it. Option B's file, tested on my board on 2026-12-10, gave `/dev/rpmsg0` only,
with `rpmsg_char` loaded by the alias and no `rpmsg_ctrl`: the same end state Option A gives.

## Consequences

- `/dev/rpmsg0` no longer depends on `rpmsg_ctrl`; the alias file becomes required, and if it is
  missing, `/dev/rpmsg0` never appears.
- No Linux program can create its own endpoints toward the M33.
- One kernel config fragment and one recipe in my layer to maintain.

## Interview angle

I removed a kernel feature my design never uses, because on a security-focused node every unused
interface is attack surface, and I made the driver load explicitly instead of by accident.
