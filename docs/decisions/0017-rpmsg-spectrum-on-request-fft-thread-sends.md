# ADR-0017: Send one spectrum per request from Linux, from the FFT thread

**Status:** Accepted
**Date:** 2026-12-15
**Phase:** 3

## Context

The M33 produces one spectrum about every 0.63 s and sends it to Linux in 27 RPMsg messages
(about 12.5 KB). Two things have to be fixed: when it sends, and which of its threads sends.

When: the M33 learns Linux's endpoint address only from the first message Linux sends (OpenAMP's
`rpmsg_virtio.c`, lines 592-597), and only one Linux program at a time can have `/dev/rpmsg0`
open (`drivers/rpmsg/rpmsg_char.c`, line 143, kernel 6.6.129-stm32mp-r3.1), so that program both
writes to the M33 and reads the spectra. On Linux, every message that arrives is copied into a newly
allocated kernel buffer and added to the endpoint's queue, with no limit on the queue's length
(`rpmsg_char.c`, lines 101-121), and the slot goes back to the M33 at once
(`virtio_rpmsg_bus.c`, lines 767-768). The queue keeps growing even while no program has the file
open, because my channel uses its default endpoint, whose receive callback stays after `release`
(lines 186-189, 503); closing the file only empties the queue once (line 195). Confirmed on the
board (2026-12-15): a message that arrived while the file was closed was read after reopening it.
So if the M33 keeps sending while the Linux program has crashed, hangs or is paused, kernel memory
grows by about 20 KB/s, and the next program reads old spectra first.

Which thread: `rpmsg_send()` can wait. The M33 has 8 slots towards Linux, fewer than the 27
messages of a spectrum, so it waits for Linux to empty one: in 1 ms steps, up to 15 s, then it
returns `RPMSG_ERR_NO_BUFF` (`rpmsg_virtio.c`, lines 23-26 and 377-396). Ringing the doorbell can
wait too, while the IPCC channel is still occupied (Zephyr's `ipm_stm32_ipcc.c`, lines 176-180).
The M33 runs three threads: the sampler (priority 0), the FFT thread (5) and the link thread (6).
The FFT of one buffer takes about 4 ms of the 630 ms between buffers.

## Options considered

### Option A: `start` and `stop`
- How it works: Linux writes `start` and the M33 sends every spectrum until Linux writes `stop`.
- Pros: two commands, nothing to time.
- Cons: a program that ends without `stop` (a crash, a kill) leaves the M33 sending, and the kernel
  queue grows without limit.

### Option B: Keep-alive
- How it works: Linux repeats `start` every 2 s from the loop that reads; the M33 sends only while
  the last `start` is less than 5 s old.
- Pros: the stream stops by itself within 5 s of a crash, a hang or a pause.
- Cons: up to 5 s of spectra (about 100 KB) queue for nobody; two timers to tune; it proves the
  program reads only if `start` is sent from the reading loop.

### Option C: One spectrum per request
- How it works: Linux writes `next` after it has read a whole spectrum; the M33 sends one spectrum
  per `next`.
- Pros: at most one spectrum (about 12.5 KB) is ever queued for a program that stopped reading; no
  timers; a request proves that the previous spectrum was read.
- Cons: one small message from Linux per spectrum; a program slower than 0.63 s between requests
  gets fewer spectra (the M33 skips them, it does not pile them up).

## Decision

Option C. The stream is tied to the reading itself, so nothing that stops the program from reading
can make the kernel queue grow beyond one spectrum, whatever the cause. The rules:

- One command, `next` (with or without a trailing `\n`); any other message is ignored and reported
  on the M33 console. The test reply `hello` and the commands `start` and `stop` are removed.
- The link thread receives `next` and sets the flag `requested_spectrum`. After each FFT, the FFT
  thread gives the sample buffer back to the sampler and then, if `requested_spectrum` is set,
  clears it and sends that spectrum, part 0 first. The flag is shared by two threads, so it is
  read and cleared in one atomic step, and a request is never lost.
- Linux writes its first `next` when it wants spectra, and one more after each complete spectrum.
  To stop, it simply stops asking.
- The sender is the FFT thread: it already holds the spectrum and has about 625 ms per buffer to
  send it, and the sampler never sends, so it never waits on the link.
- The time to send one spectrum is measured with the cycle counter and printed like the FFT time.

## Consequences

- A crash, a hang or a pause of the Linux program leaves at most one spectrum queued; when a
  process dies, the kernel closes its files and that queue is emptied.
- A program that starts reading gets a fresh spectrum, part 0 first, not old data.
- In normal running no spectrum is skipped: the request for the next spectrum arrives well before
  the next FFT ends. A skipped spectrum shows on Linux as a jump in the spectrum number.
- If sending turns out to delay the FFT thread enough to cost buffers, the measurement shows it,
  and the sending moves to the link thread.
- Who decides to ask (a program at boot, the HAT button) is Linux's business; the M33 does not
  change for it.

## Interview angle

I found on the board that the kernel queues RPMsg messages without limit even with no reader, so I
made the receiver ask for each spectrum: credit-based flow control bounds the backlog to one
spectrum whatever happens to the Linux program, without timers.
