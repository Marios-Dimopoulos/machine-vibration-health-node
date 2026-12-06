# ADR-0010: Sample at 3200 Hz through the ADXL345's FIFO with a watermark interrupt

**Status:** Accepted
**Date:** 2026-12-01
**Phase:** 3

## Context

The ADXL345 will run at 3200 Hz, its highest output data rate (bandwidth 1600 Hz, ADXL345 Rev. G,
p. 3, p. 4), so a new sample is ready every 312.5 µs. Today the app uses the sensor without its
FIFO (bypass mode): one DATA_READY interrupt and one 7-byte SPI read per sample, and the sensor
holds only the latest sample. If the M33 is late by more than one sample period, the next sample
overwrites the unread one (p. 20) and nothing in the app notices.

Measured on the board (2026-12-01, data cache on, SPI1 at 3.07 MHz), per sample: interrupt to
sampler running 5 µs (worst 18), SPI read 39 µs (worst 51), storing 1 µs (worst 6). At 3200 Hz
that is about 15 % of the CPU, leaving about 240 µs of slack per sample. Things outside the
sampler can take more than that: a long `printk` in the wrong place (7 ms measured once), other
interrupts (RPMsg's mailbox later), and DDR shared with Linux, which slows cache misses when the
A35 is busy (not measured).

A lost sample breaks the even spacing the FFT assumes, and makes the buffer take longer to fill,
so the rate measured from its fill time comes out low and every frequency label shifts. A buffer
with a lost sample must be recognised and thrown away.

## Options considered

### Option A: One interrupt per sample (bypass mode)
- How it works: as today; a lost sample detected from the cycle counter (two samples more than
  about 1.5 periods apart).
- Pros: already written; the simplest.
- Cons: about 240 µs of slack; the detection is my own inference, not the sensor's.

### Option B: FIFO in stream mode with a watermark interrupt
- How it works: the sensor keeps up to 32 samples (p. 21). FIFO_CTL (0x38) sets stream mode and a
  watermark of 16 samples (pp. 27-28); the watermark interrupt (INT_ENABLE / INT_MAP bit 1) goes to
  INT1. On each interrupt the sampler reads FIFO_STATUS (0x39, bits 5:0 = samples waiting, p. 28)
  and then every waiting sample with the same 7-byte burst read, one sample per read. INT_SOURCE
  (0x30) bit 0, Overrun, reports data lost because the FIFO was full (p. 20, p. 27).
- Pros: 5 ms of slack after the watermark (16 more samples); the sensor itself reports a loss;
  200 wake-ups per second instead of 3200.
- Cons: more code (FIFO set-up, a read loop, the overrun check); about the same CPU share, since
  the SPI reads still dominate.

### Option C: FIFO plus DMA for the reads
- How it works: as B, with the SPI DMA moving each burst.
- Pros: the least CPU time.
- Cons: Zephyr v4.5.0 does not list DMA as supported for this board, and with the M33's data
  cache on, every DMA transfer into DDR needs a cache invalidate before the CPU reads it. Not
  needed at about 15 % CPU.

## Decision

Option B. It costs about the same CPU as A but turns 240 µs of slack into 5 ms, and the sensor
reports a loss instead of the app guessing it, which matters more than the extra code.

## Consequences

- Easier: the sampler can be late by up to 5 ms without losing data, and any loss is reported.
- Each interrupt must empty the FIFO below the watermark: the watermark signal stays high while
  16 or more samples wait, so with INT1 on a rising edge no new interrupt would come.
- Above 1.6 MHz SPI, CS must go high between two FIFO reads so that a total delay of 5 µs passes
  before the next read and the next sample moves forward (p. 21); at 3.07 MHz that means CS high
  for at least about 2.4 µs. One SPI transfer per sample raises CS between reads; how long it stays
  high must be measured.
- A buffer during which the Overrun bit was set is marked bad and skipped by the FFT thread, and
  counted; so is a buffer that starts in a batch with an overrun, since its rate is measured from
  that batch's interrupt, before the loss.
- The rate is measured between watermark interrupts: each one marks the moment the FIFO reached
  16 samples, so the samples read between two of them are exactly the samples that arrived.
- Samples arrive in batches of about 16; the spacing between them still comes from the sensor's
  own clock, which is what the FFT needs.
- DMA (option C) can still be added on top later.

## Interview angle

At 3200 Hz the reads cost the same either way, so I used the sensor's FIFO for margin, not speed:
the M33 can be 5 ms late without losing data, and when it does lose data the sensor says so and
I throw that FFT window away instead of publishing a wrong spectrum.
