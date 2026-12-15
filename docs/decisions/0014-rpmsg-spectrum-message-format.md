# ADR-0014: Send the full spectrum over RPMsg in labelled messages

**Status:** Accepted
**Date:** 2026-12-15
**Phase:** 3

## Context

The M33 computes an FFT of 2048 samples per axis (X, Y, Z) about every 0.63 s (2048 samples at the
measured 3243-3246 Hz), and the spectrum has to reach Linux, where the anomaly detection will run
(phase 7). The detection method is not designed yet: it starts simple and will be tuned on the real
fan.

What the link allows: an RPMsg slot is 512 bytes, of which 16 are RPMsg's own header, so one
message carries at most 496 bytes (`MAX_RPMSG_BUF_SIZE` in Linux's
`drivers/rpmsg/virtio_rpmsg_bus.c`, `RPMSG_BUFFER_SIZE` in OpenAMP's `rpmsg_virtio.h`). My
firmware gives each direction 8 slots. On Linux, `/dev/rpmsg0` returns one whole message per
`read()` (`drivers/rpmsg/rpmsg_char.c`, lines 235-244, kernel 6.6.129-stm32mp-r3.1).

The M33 and the Linux program run independently: either can restart while the other keeps going,
so the Linux program may start reading in the middle of a spectrum.

## Options considered

### Option A: Only the strongest peaks
- How it works: the 3 strongest peaks per axis (frequency and amplitude) in one message, as the
  M33 console prints them now.
- Pros: one small message per spectrum; nothing to reassemble.
- Cons: Linux can never see what is not in the top 3, such as a new small frequency or a raised
  noise band, and any change of method needs new M33 firmware.

### Option B: The full spectrum as raw floats, placed by counting
- How it works: all bins of the 3 axes, back to back, split into messages; Linux counts messages
  to know which bins each one holds.
- Pros: no overhead.
- Cons: a Linux program that starts mid-spectrum, an M33 restart or one lost message shifts every
  later spectrum (Y data read as X, two spectra glued together), with nothing to show it.

### Option C: The full spectrum in labelled messages, with an information message first
- How it works: every message starts with my 8-byte header, then data. Part 0 of each spectrum
  carries the information needed to use it; parts 1 to 26 carry the floats.
- Pros: Linux can check every message, resynchronize after any restart, count lost spectra, and
  compute the bin frequencies without assuming the M33's settings.
- Cons: 27 messages per spectrum and a few bytes of headers.

## Decision

Option C. Linux makes the decisions and needs everything the M33 measured, and a format that is
wrong without any error would make the detection learn nonsense. The format:

- Byte order and number format: little-endian, floats in IEEE 754 single precision, as both cores
  use (`readelf -h zephyr.elf`: "little endian", hard-float ABI; Linux on the A35 is aarch64).
- Header, in every message (8 bytes): spectrum number (`uint32`, counts up from 0 at each M33
  start), part number (`uint8`, 0 to 26), 3 spare bytes set to 0, so the floats start on a 4-byte
  boundary.
- Part 0, information: sample rate (`float`, Hz, as measured for this buffer), samples per axis
  (`uint32`, 2048 today), dropped samples since start-up (`uint32`), bad buffers since start-up
  (`uint32`).
- Parts 1 to 26, data: the amplitudes in mg (`float`) of bins 0 to 1024 of X, then Y, then Z:
  3075 floats, 122 per message ((496 - 8) / 4); part p holds floats from (p - 1) × 122, and the
  last part holds 25. Bin k is k × fs / N Hz, computed by Linux.

I keep the information in its own message, rather than in the spare bytes (a whole-Hz rate loses
the measured decimals, and 6-bit counters wrap within a second when samples are being dropped) or
at the end of the last data message (Linux would need N to find the information that holds N).

## Consequences

- Linux keeps each message only if its part number is the expected one, and otherwise throws away
  the half-built spectrum and waits for a part 0; it reads with a 496-byte buffer.
- A jump in the spectrum number shows a missing spectrum; together with the bad-buffer total, it
  tells a buffer the M33 skipped from a message lost on the way. A drop back to 0 shows an M33
  restart.
- 27 messages, about 12.5 KB, every 0.63 s: assumed easy for the link, still to be measured.
- The M33 does not need to change when the detection method changes.

## Interview angle

I sent the raw measurement, not a conclusion, so the detection can evolve on Linux alone, and I
labelled every message so that a restart on either side can never silently corrupt the data.
