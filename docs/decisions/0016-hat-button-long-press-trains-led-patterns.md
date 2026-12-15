# ADR-0016: Train with a long press of the HAT button, and show the state with LED patterns

**Status:** Accepted
**Date:** 2026-12-15
**Phase:** 7

## Context

The HAT has one push button, SW1 on CN12 pin 18 (PB14), high when released and low when pressed
(a 47 kΩ pull-up and an RC debounce on the HAT), and one LED, D1 on CN12 pin 29 (PH13) (MB2059
schematic B-02, sheets 3 and 12 of 14). They are the device's whole local user interface.

The detection on Linux learns the spectrum of the healthy fan and alerts when it changes. Only a
person can say when the fan is healthy, so something has to start the learning. The board restarts
without anyone present: power cuts, every update and rollback (phase 5), the test rig's power cuts
(phase 6). A device that needs a person after each restart stops monitoring silently, and a device
that learns by itself may learn a faulty or stopped fan as normal.

The learned model is a file on the data partition (phase 5), and a power cut can come at any
moment, including while the model is being written.

## Options considered

### Option A: Nothing runs until a press; a second press ends training
- How it works: at boot the program waits for the button; one press starts training, a second
  press ends it, saves the model and starts the detection.
- Pros: the person decides everything, including how long the training lasts.
- Cons: after every restart the fan is unmonitored until someone presses. Two quick presses give a
  model of a few spectra (false alerts); a forgotten training never alerts and learns whatever
  happens as normal.

### Option B: Long press trains for a fixed time; the saved model is used at every boot
- How it works: a press of about 3 s starts a training of fixed length, after which the model is
  saved and the detection starts by itself. At boot, a saved model means the detection starts at
  once.
- Pros: one press when the fan is installed or repaired, then no attention needed. An accidental
  bump cannot discard a model, and a training can be neither too short nor forgotten.
- Cons: the training length is fixed in the program, not chosen at the device. Anyone at the
  device can retrain it.

### Option C: The button only works while no model exists
- How it works: as option B, but retraining means deleting the model file over SSH.
- Pros: no press can ever replace a model.
- Cons: every repair or new fan needs a PC and a login.

## Decision

Option B. The device has to keep monitoring through every restart without a person, and the only
input it really needs from a person is "the fan is healthy now", given once per fan. The rules:

- Linux (the A35) reads the button and drives the LED, because the program that holds the states
  needs the button's events.
- States: NO MODEL, TRAINING, DETECTING. At boot: `model.bin` on the data partition → DETECTING,
  otherwise NO MODEL. A long press (about 3 s, the pin low the whole time) starts TRAINING from any
  state, restarting it if it runs; a short press does nothing. TRAINING lasts a fixed time (5
  minutes to start with, tuned on the real fan), then DETECTING.
- The program sends `start` to the M33 when it enters TRAINING or DETECTING, and `stop` only when it
  shuts down. The stream does not stop between TRAINING and DETECTING.
- During TRAINING the model is kept in RAM only. At the end it is written to `model.tmp`, flushed
  with `fsync()`, and renamed to `model.bin`; `rename()` replaces an existing file atomically
  (Linux man-pages, rename(2)), so `model.bin` is always either the old model or the new one,
  complete. A leftover `model.tmp` is deleted at start-up.
- LED: off = the program is not running; slow blink (1 Hz) = NO MODEL; fast blink (about 5 Hz) =
  TRAINING; a short flash every 2 s = DETECTING, fan healthy; a double flash every 2 s = ALERT;
  steady on = FAULT (the device itself, e.g. no spectra from the M33 for a few seconds). Every
  normal state blinks, so a hung program freezes the LED as off or steady on and never looks
  healthy.

## Consequences

- After installation, the device monitors through restarts, updates and power cuts on its own.
- A power cut during training leaves the previous model (or none, which shows as NO MODEL), never a
  half-written one.
- The LED shows the current state: an alert ends when the spectrum returns to normal, and its
  history goes out over MQTT. The button has no acknowledge function.
- The 3 s hold makes a software debounce unnecessary: a bounce or a glitch never holds the pin low
  for 3 s.
- Physical access is trusted: whoever stands at the device can teach it a faulty fan as normal.
- Six LED patterns are near the limit of what a person tells apart; a new state would need another
  output.

## Interview angle

I designed the one-button interface around the unattended case: it keeps monitoring through every
reboot by itself, it cannot be misled by an accidental press or a power cut mid-save, and a hung
program can never look healthy on the LED.
