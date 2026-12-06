# ADR-0011: Use the ADXL345's ±4 g, 10-bit mode when sampling at 3200 Hz

**Status:** Accepted
**Date:** 2026-12-06
**Phase:** 3

## Context

The ADXL345 will sample at 3200 Hz (rate code 1111, ADXL345 Rev. G, Table 7, p. 13). At 3200 Hz
and 1600 Hz, in full-resolution mode or ±2 g, 10-bit mode, the lowest bit of every output value
is always 0; in ±4 g, ±8 g and ±16 g, 10-bit mode it is valid (p. 32).

In ±2 g, 10-bit mode one raw unit is 3.9 mg (256 per g); in ±4 g, 10-bit mode it is 7.8 mg (128
per g) (p. 3). With the lowest bit stuck at 0, ±2 g gives steps of 2 raw units, 7.8 mg, so at
3200 Hz both modes give the same 7.8 mg steps. They differ in how the values are written and in
range: on the Z axis gravity already takes 1 g, so ±2 g leaves 1 g for vibration before the values
clip, and clipping would add frequencies to the spectrum that are not there.

My test object is a small 5 V fan (Waveshare Fan-4010-5V), whose vibration should stay far below
1 g.

## Options considered

### Option A: ±2 g, 10-bit (DATA_FORMAT = 0x00, as today)
- How it works: no change; values come out in even raw units only, one step = 2 raw units.
- Pros: no code change; enough range for a fan.
- Cons: every value carries a bit that is always 0, so a raw unit no longer is the sensor's real
  step; only 1 g of headroom on Z.

### Option B: ±4 g, 10-bit (DATA_FORMAT range bits = 01, p. 27)
- How it works: every bit valid, one raw unit = one real step = 7.8 mg; the conversion to mg uses
  128 raw units per g.
- Pros: every raw unit is a real step of the sensor, with no bit that is always 0; 3 g of headroom
  on Z.
- Cons: two changes (the register value and the conversion constant); the extra range is more
  than the fan needs.

## Decision

Option B. Both modes measure equally finely at 3200 Hz, and I prefer data where every bit carries
information and one raw unit is the sensor's real step; the extra headroom comes for free.

## Consequences

- DATA_FORMAT becomes 0x01 and the conversion to mg uses 128 raw units per g; forgetting the
  second would print every amplitude 2 times too small.
- Raw values are half the size of today's for the same acceleration, and consecutive values are
  possible.
- Vibration up to about 3 g on Z is measured without clipping.
- Below 3200 Hz and 1600 Hz, ±2 g would again resolve twice as finely (3.9 mg, every bit valid,
  p. 32); going back to a lower rate is a reason to reconsider the range.

## Interview angle

At the ADXL345's top rate the lowest bit of the ±2 g mode is always 0, so ±2 g and ±4 g resolve
exactly the same 7.8 mg; I chose ±4 g so that every bit of the data is real, and got 3 g of
headroom on top.
