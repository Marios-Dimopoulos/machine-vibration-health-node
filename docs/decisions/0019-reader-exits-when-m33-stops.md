# ADR-0019: The spectrum reader exits when the M33 stops, and systemd starts it again

**Status:** Accepted
**Date:** 2026-12-20
**Phase:** 3

## Context

My program `vibration-reader` asks the M33 for spectra through `/dev/rpmsg0`. In phase 7 it grows
into the detection daemon, which runs for months without anyone watching it. The M33 firmware can
stop while the program runs: I stop it through remoteproc to load a new firmware, or it crashes.

When the M33 stops, the kernel removes the channel and the file with it: rpmsg_char clears the
endpoint and wakes the waiting program (`rpmsg_chrdev_eptdev_destroy()`, `rpmsg_char.c` lines
76-91, ST's Linux 6.6.129). `poll()` then returns `POLLERR` (lines 298-299), and `read()` fails
with `EPIPE` (lines 210-211). The open file never works again, even after the M33 is back: a new
`/dev/rpmsg0` appears only when the M33 announces its channel again, and it has to be opened anew.

Tested on the board (2026-12-20): with the reader running, I stopped the M33; the reader printed
`read /dev/rpmsg0: Broken pipe` and exited with status 1. After I started the M33 again, nothing
started the reader. If I keep that, the board silently stops monitoring after every M33 restart.

## Options considered

### Option A: exit with a clear message, and let systemd start the program again
- How it works: on `EPIPE` the reader prints that the M33 stopped and exits. In phase 7 a udev rule
  tags `/dev/rpmsg0` for systemd, and the service is bound to that device: systemd starts it when
  the file appears and stops it when the file goes away (`man systemd.device`: device units for
  devices udev tags `systemd`, `SYSTEMD_WANTS` starts a unit when the device appears;
  `man systemd.unit`: `BindsTo=`).
- Pros: the program stays small, with no code to wait for the M33. Each start is fresh, with
  nothing left from before. The rule "run only while the M33 runs" is written in one place, the
  service file, where systemd's tools show it (`systemctl status`).
- Cons: until phase 7 nothing starts the reader again: I start it by hand. It depends on udev and
  systemd behaving as their manuals say, not yet tested on this board. Whatever the program holds
  in memory is lost at each M33 restart.

### Option B: the program waits for the M33 to come back
- How it works: on `EPIPE` the reader closes the file, tries to open `/dev/rpmsg0` again every
  second or so, and goes on when it succeeds.
- Pros: works without systemd, also now while I run it by hand. Keeps what the program holds in
  memory.
- Cons: more code in the program, and a reconnect loop of my own to get right and test. The
  program still needs systemd in phase 7 for crashes, so the restart logic would exist twice. A
  program that waits forever looks healthy to systemd while it monitors nothing.

## Decision

Option A. Starting a program fresh is the simplest and most reliable recovery, and systemd already
does it, so writing a reconnect loop in C would duplicate it. Nothing important is lost: the
detection daemon is planned to keep its trained model in a file, not only in memory.

## Consequences

- Easier: the reader's code stays a straight line: open, loop, exit on an error it cannot fix.
  Stopping the M33 to load a new firmware needs no step on the Linux side once systemd handles it.
- Easier: what happens at an M33 stop is visible from outside, in the journal and in
  `systemctl status`, not hidden inside the program.
- Harder: until phase 7 I restart the reader by hand after each M33 restart.
- Harder: a training run in progress when the M33 stops is lost and has to be started again.
- Forecloses: the program never keeps running across an M33 restart; anything that must survive
  one has to be saved to a file.

## Interview angle

I let the program fail fast with a clear message and gave the restart to systemd, bound to the
device file, because a supervisor restarting a simple program is more reliable than a reconnect
loop I would have to write and test myself.
