# ADR-0020: Watch the M33's threads with a task watchdog on IWDG3, so Linux restarts a hung M33

**Status:** Accepted
**Date:** 2026-12-21
**Phase:** 3

## Context

Phase 3 ends with a proof: I kill the M33 firmware, and Linux detects it and restarts it. Today a
hung or crashed M33 goes unnoticed: Zephyr halts in place, `/dev/rpmsg0` stays, and the spectra
simply stop. My firmware runs no watchdog (`# CONFIG_WATCHDOG is not set` in its build).

Linux is already prepared for a watchdog on the M33:
- ST's device tree gives the M33's node `interrupts = <GIC_SPI 4 IRQ_TYPE_LEVEL_HIGH>`
  (`stm32mp211.dtsi`, line 2864, ST's Linux 6.6.129), and the board file enables the node.
- `stm32_rproc` registers that interrupt at probe (`stm32_rproc.c` lines 1135-1151; my boot log
  shows `stm32-rproc 0.m33: wdg irq registered`). When it fires, `stm32_rproc_wdg()` calls
  `rproc_report_crash()` (lines 558-563), and remoteproc stops, reloads and starts the M33.
- Recovery is on: `/sys/class/remoteproc/remoteproc0/recovery` reads `enabled` (2026-12-21).

The hardware path (RM0506 Rev 2):
- IWDG3 and IWDG4 are the watchdogs of CPU2, the M33 (p. 869).
- Any IWDG timeout is sent to the EXTI, which routes it to the CPUs (p. 870).
- On the A35's GIC, SPI 4 is "IWDG3_RST, Independent watchdog 3 reset through EXTI" and SPI 6 is
  IWDG4's (Table 188, p. 1446).
- An IWDG runs on the LSI, about 32 kHz, independent of the CPU clock (Table 610, p. 3270;
  p. 885). Writing `0xCCCC` to `IWDG_KR` starts it, and `0xAAAA` reloads its counter (p. 3280).
- A timeout resets the whole system only if `IWDG3_SYSRSTEN` or `IWDG4_SYSRSTEN` is set; both are
  0 after reset (`RCC_IWDGC2CFGSETR`, p. 1027-1028).

IWDG3 is called the M33's "secure" watchdog (p. 869), but the access rules are set at boot by
OP-TEE's resource isolation. In my build, IWDG3 is non-secure, unprivileged and open to any core
(`RIFPROT(STM32MP21_RIFSC_IWDG3_ID, ..., RIF_NSEC, RIF_NPRIV, ..., RIF_CFDIS)`,
`stm32mp215f-dk-ca35tdcid-rif.dtsi` line 90, OP-TEE 4.0.0-stm32mp-r3.1). Its non-secure address is
`0x44030000` (p. 185, Table 9 p. 188).

Zephyr v4.5.0 describes only IWDG4 for this chip family, disabled, and gives its clock as the RCC
register at offset `0x894` (`stm32mp2_m33.dtsi`, line 311). On the MP21 that offset is
`RCC_IWDG1CFGR`, the A35's secure watchdog; IWDG3's is `0x89C` and IWDG4's `0x8A0` (p. 1121-1123).

A watchdog only proves what feeds it. My firmware's two important threads run at very different
rates:
- The sampler wakes every 5 ms, or every 500 ms on its timeout when INT1 is loose.
- The FFT thread gets a buffer every 632 ms, or one bad buffer every 32 s with INT1 loose (the
  FIFO's 32 samples per 500 ms wake: 2048 / 32 x 0.5 s).

## Options considered

### Option A: IWDG3 behind Zephyr's task watchdog, each thread checks in
- How it works:
  - Zephyr's task watchdog (`subsys/task_wdt`) keeps one deadline per thread ("channel"): the
    sampler with 2 s, the FFT thread with 60 s. Each check-in moves that thread's deadline and
    reloads the hardware watchdog.
  - A kernel timer fires at the earliest deadline; a thread past its deadline is stuck, and my
    callback prints which one and halts the M33 with interrupts off.
  - IWDG3 is the hardware fallback. It is no longer fed, so after its timeout the EXTI raises GIC
    SPI 4 and Linux restarts the M33.
  - The hardware timeout is `CONFIG_TASK_WDT_MIN_TIMEOUT` (2 s, the shortest channel) plus
    `CONFIG_TASK_WDT_HW_FALLBACK_DELAY` (2 s, room for the LSI's inaccuracy): 4 s.
- Pros:
  - Catches one stuck thread, not only a frozen M33.
  - Catches every fatal error too, since a halted M33 stops feeding.
  - Linux stays exactly as ST ships it.
  - The task watchdog is Zephyr's own, not code I have to write and test.
- Cons:
  - My overlay must describe IWDG3 itself, with the right clock register, because Zephyr does not.
  - Whether Zephyr's IWDG driver works on IWDG3 is not tested yet.
  - A stuck FFT thread is noticed only after up to 60 s.

### Option B: IWDG4, and Linux listens on GIC SPI 6
- How it works: the same task watchdog on IWDG4, the instance Zephyr knows, plus a change in my
  layer's device-tree patch that moves the M33 node's interrupt from SPI 4 to SPI 6.
- Pros: closer to Zephyr's own board files.
- Cons:
  - Zephyr's IWDG4 node has the wrong clock register for the MP21, so it needs a fix in my overlay
    anyway.
  - It changes ST's wiring on the Linux side, a difference to carry through every kernel update.

### Option C: one feeder thread for the hardware watchdog
- How it works: a low-priority thread reloads IWDG3 every second, with no per-thread checks.
- Pros: the least code.
- Cons: it only proves that the scheduler runs. A sampler or FFT thread stuck forever stays hidden
  while the feeder keeps going.

### Option D: no hardware watchdog; Linux treats silence as a crash
- How it works: when no spectrum comes for a while, Linux stops and starts the M33 through
  remoteproc.
- Pros: nothing to add to the firmware.
- Cons:
  - Silence also has hardware causes (a loose INT1 wire gives only bad buffers), so Linux would
    restart the M33 for faults that a restart cannot fix.
  - The reader, not the M33, would decide about the M33's health, and only while it runs.

## Decision

Option A. Per-thread deadlines are the only option that notices one stuck thread, and IWDG3 is the
watchdog that ST already wired to Linux's crash handling, so the Linux side needs no change. The
deadlines are set above the worst normal interval, hardware faults included (sampler 500 ms → 2 s,
FFT thread 32 s → 60 s), so a broken wire is reported in `bad_buffers_total` and never causes
restarts. The watchdog starts only after a successful start-up: a missing sensor leaves LD3 steady
on and the M33 waiting, instead of restarting it forever.

## Consequences

- Easier: phase 3's proof 1 becomes a test I can run: block a thread on purpose, and remoteproc
  must restart the M33 within 60 s plus 4 s.
- Easier: any fatal error on the M33 (hard fault, stack overflow) now ends in a restart by Linux
  instead of a silent halt.
- Harder: my overlay carries an IWDG3 node that Zephyr does not provide, with the clock register
  checked against RM0506, and every Zephyr update must be checked against it.
- Harder: an IWDG cannot be stopped once started. A deliberate `echo stop` must not end in a
  false "crash": the manual says the M33's reset `C2RST` also resets IWDG3 (p. 869), but whether
  remoteproc's stop uses it has to be tested.
- Harder: while debugging the M33 with a debugger, a halted core stops feeding, so the watchdog
  must be paused when halted (IWDG3 can be frozen in CPU2 debug, Table 610).
- Forecloses: Zephyr's default reaction to a late thread, `sys_reboot()` from inside the M33. A
  late thread always goes through Linux.

## Interview angle

I put a per-thread task watchdog in front of the hardware watchdog because a watchdog only proves
what feeds it, and I routed the timeout through the IWDG that the SoC already wires to Linux's
remoteproc, so the A35 restarts a hung M33 without my writing any Linux code.
