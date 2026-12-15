# ADR-0015: Start and stop the spectrum stream from Linux, and send it from the FFT thread

**Status:** Superseded by ADR-0017
**Date:** 2026-12-15
**Phase:** 3

## Context

The M33 produces one spectrum about every 0.63 s and sends it to Linux in 27 RPMsg messages. Two
things have to be fixed: when it sends, and which of its threads does the sending.

When: the M33 learns Linux's endpoint address only from the first message Linux sends (OpenAMP's
`rpmsg_virtio.c`, lines 592-597), so Linux always writes first. Only one Linux program at a time
can have `/dev/rpmsg0` open (`drivers/rpmsg/rpmsg_char.c`, line 143), so that program both
writes the commands and reads the spectra.

Which thread: `rpmsg_send()` can wait. The M33 has 8 slots towards Linux, fewer than the 27
messages of a spectrum, so it waits for Linux to empty one: in 1 ms steps, up to 15 s, then it
returns `RPMSG_ERR_NO_BUFF` (`rpmsg_virtio.c`, lines 23-26 and 377-396). Ringing the doorbell can
wait too, while the IPCC channel is still occupied (Zephyr's `ipm_stm32_ipcc.c`, lines 176-180).
The M33 runs three threads: the sampler (priority 0), the FFT thread (5) and the link thread (6).
The FFT of one buffer takes about 4 ms of the 630 ms between buffers.

## Options considered

### Option A: Send from the first message on, all the time
- How it works: after Linux's first message, the M33 sends every spectrum.
- Pros: one command at most; nothing to keep track of.
- Cons: when the Linux program exits, the M33 keeps sending to nobody, and the next program first
  reads old spectra.

### Option B: `start` and `stop`, sent by the FFT thread
- How it works: Linux writes `start` (send spectra) or `stop` (stop sending); the link thread
  receives them and sets a flag. After each FFT, the FFT thread gives the sample buffer back to the
  sampler and, if the flag says so, sends the spectrum.
- Pros: spectra flow only while a program listens; the data is already in the FFT thread, and it
  has about 625 ms per buffer to send it.
- Cons: if sending stalls, the FFT thread stalls with it, and the next full buffer waits.

### Option C: `start` and `stop`, sent by the link thread
- How it works: the FFT thread passes each spectrum to the link thread through a queue, and the
  link thread sends it.
- Pros: a stall on the link never reaches the FFT thread.
- Cons: a second 12.3 KB spectrum array, a copy per spectrum, and a link thread that waits on two
  things (the doorbell and new spectra).

## Decision

Option B. The FFT thread already holds the spectrum and has a large time margin, so the simplest
design is enough until a measurement says otherwise; the sampler never sends, so it never waits on
the link. The rules:

- Commands are text: `start` and `stop`, each with or without a trailing `\n`. A repeated
  `start` changes nothing; an unknown command is ignored and reported on the M33 console. The test
  reply `hello` is removed: the answer to `start` is the stream itself.
- After `start`, the first message sent is part 0 of the next complete spectrum.
- The FFT thread hands the sample buffer back before sending, so the sampler always has a buffer
  to fill.
- The time to send one spectrum is measured with the cycle counter and printed like the FFT time.

## Consequences

- If the Linux program ends without `stop`, the M33 keeps sending until the next `start`; the next
  program resynchronizes on part 0, so its spectra stay correct.
- The flag is shared by two threads; OpenAMP's own calls are safe from both, because each takes
  OpenAMP's lock.
- If sending turns out to delay the FFT thread enough to cost buffers, the measurement shows it,
  and the sending moves to the link thread.
- Who decides to send `start` (a program at boot, the HAT button, a test) is Linux's business; the
  M33 does not change for it.

## Interview angle

I kept the real-time sampler out of anything that can wait on the other core, chose the simplest
sender that fits a 600 ms margin, and made the sending time a printed measurement, so the choice
can be checked instead of assumed.
