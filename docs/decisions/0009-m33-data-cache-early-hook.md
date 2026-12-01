# ADR-0009: Turn on the M33's data cache in my own early boot hook

**Status:** Accepted
**Date:** 2026-12-01
**Phase:** 3

## Context

My Zephyr app runs from DDR: code at `0x80100000`, data at `0x80a00000` (Zephyr's `ddr_code` and
`ddr_sys` for this board). The M33 has a data cache (DCACHE) on its system bus for exactly this
kind of external memory, and an instruction cache (ICACHE) on its code bus (RM0506 Rev 2, p. 735,
p. 755). Both are off after reset (p. 746, p. 760), and Zephyr v4.5.0 does not turn either on for
this chip. Read on the board: `ICACHE_CR = 0x00000004`, `DCACHE_CR = 0x00000000` (bit 0 EN = 0).

Without a cache, every instruction and every data access goes to DDR. Measured on 2026-12-01, the
same app with the DCACHE off and then on (SPI unchanged):

| | DCACHE off | DCACHE on |
|---|---|---|
| FFT of 3 axes, 256 points | 10.2 ms | 0.37 ms |
| interrupt to sampler running | 141 µs | 6 µs |
| storing one sample | 34 µs | 1 µs |

At 3200 Hz a sample arrives every 312.5 µs, so without the cache the sampling cannot keep up.

The DCACHE caches only what the M33's MPU marks cacheable (p. 760). Zephyr's MPU setup marks my
code and data regions cacheable (`arch/arm/core/mpu/arm_mpu_regions.c`), and my code is fetched over
the system bus, so the DCACHE alone speeds up both. The ICACHE only sees addresses `0x00000000` to
`0x1FFFFFFF` (p. 740); for code in DDR it needs an address remap and a re-linked image.

## Options considered

### Option A: Turn it on in `main()`
- How it works: set `DCACHE_CR` bit 0 at the start of `main()`, as in my test.
- Pros: the simplest.
- Cons: the boot and every driver's `init()` run before it, uncached; the cache setup hides in the
  app's start-up logic.

### Option B: My own early boot hook
- How it works: a small file in my app with `SYS_INIT(..., PRE_KERNEL_1, ...)` that calls ST's
  `LL_DCACHE_Enable(DCACHE)` (`stm32mp2xx_ll_dcache.h`, in Zephyr's `hal_stm32` module).
- Pros: on before any driver starts; all in my repo; uses ST's own function for this chip.
- Cons: I maintain it; no Zephyr cache API (clean/invalidate) unless I add ST's LL calls myself.

### Option C: Zephyr's STM32 cache driver
- How it works: `CONFIG_CACHE_STM32` (`drivers/cache/cache_stm32.c`), which turns the caches on at
  boot and offers clean/invalidate.
- Pros: the standard Zephyr way, with Zephyr's cache API.
- Cons: not usable on this chip without patching Zephyr: the SoC does not declare a data cache
  (no `CPU_HAS_DCACHE` in `soc/st/stm32/stm32mp2x/`), and the driver uses the name `DCACHE1`
  where ST's header for this chip uses `DCACHE` (`stm32mp215fxx_cm33.h`). The Zephyr tree is
  git-ignored and pinned, so the patch would live outside my repo and be lost on `west update`.

## Decision

Option B. It turns the cache on before everything else and keeps the whole change in my repo, with
ST's tested function; option C would be cleaner only once Zephyr supports this chip's cache itself.

## Consequences

- Easier: all my code and data run cached from the start of boot; the FFT and the sampling have
  the time budget that 3200 Hz needs.
- Harder: memory shared with Linux must not be cached, or the M33 can read data that Linux has
  already changed. When RPMsg enters my app, its shared memory (`0x81200000`, 1 MB) is marked
  non-cacheable in my overlay with `zephyr,memory-attr = <DT_MEM_ARM_MPU_RAM_NOCACHE>`, as Zephyr's
  own RPMsg sample does for its board (`samples/subsys/ipc/openamp_rsc_table/boards/scobc_v1_versal_rpu.overlay`).
- The ICACHE stays off: the DCACHE already covers my code, and the remap would change the memory
  layout that remoteproc loads.

## Interview angle

My FFT was 25 times slower than it should have been; I measured, found that the M33 ran from DDR
with its cache off, turned the data cache on before the drivers start, and kept the shared
memory with Linux uncached so both cores see the same data.
