# ADR-0012: Read the RPMsg resource table fresh from DDR until Linux is ready

**Status:** Accepted
**Date:** 2026-12-09
**Phase:** 3

## Context

My M33 app runs from DDR with its data cache (DCACHE) on, turned on in my own early boot hook.
The DCACHE caches what the M33's MPU marks cacheable (RM0506 Rev 2, p. 760). Zephyr's MPU setup
marks my code region write-through, read-allocate and my data region write-back
(`MPU_CACHE_ATTRIBUTES_FLASH`, `MPU_CACHE_ATTRIBUTES_SRAM` in `arm_mpu_v8.h`, Zephyr v4.5.0).

For RPMsg, my `.elf` carries a resource table (88 bytes at `0x80124510`, in the code region, read
with `readelf -S`). Linux fills in the ring addresses before it starts the M33, while the cache is
still empty. But two fields are written by Linux after the M33 is already running, when its virtio
driver probes: `gfeatures` (the features Linux accepts, including name service) and then `status`
with `DRIVER_OK` (Linux 6.6: `finalize_features` in `drivers/virtio/virtio.c`, then
`virtio_device_ready` in `drivers/rpmsg/virtio_rpmsg_bus.c`). On the board, `rpmsg host is online`
comes 25 ms after `remote processor m33 is now up` (dmesg, 2026-12-09).

OpenAMP on the M33 waits for `DRIVER_OK` in a loop and reads `gfeatures`
(`rproc_virtio_wait_remote_ready`, `rproc_virtio_get_status`, `rproc_virtio_get_features` in
`remoteproc_virtio.c`). If the M33 has read the table before Linux wrote it, the read-allocate cache
keeps the old line, and the M33 can wait forever, or skip its channel announcements because it
sees no name service. Nothing invalidates that line today: OpenAMP's `RSC_TABLE_INVALIDATE` is
empty unless `VIRTIO_USE_DCACHE` is set (`remoteproc_virtio.h`), and even then it calls
`sys_cache_data_invd_range()`, which does nothing without `CONFIG_CACHE_MANAGEMENT` and
`CONFIG_DCACHE` (`include/zephyr/cache.h`). Zephyr's STM32 cache driver cannot provide them on
this chip: the SoC does not declare a data cache (no `CPU_HAS_DCACHE` in
`soc/st/stm32/stm32mp2x/`).

Doing nothing could still work most of the time, because the sampler and the FFT churn through
60 KB of buffers and push the line out of the cache. It would fail at random and silently.

## Options considered

### Option A: Invalidate the table's lines myself while waiting for Linux
- How it works: before handing over to OpenAMP, my code loops: invalidate the table's address
  range in the DCACHE, read `status`, and wait 1 ms if it is not `DRIVER_OK`. The DCACHE has an
  "invalidate range" command for this, a background task that is interruptible (RM0506 Rev 2,
  p. 763), with ST's functions `LL_DCACHE_SetStartAddress`, `LL_DCACHE_SetEndAddress` and
  `LL_DCACHE_COMMAND_INVALIDATE_BY_ADDR` (`stm32mp2xx_ll_dcache.h`). Linux writes `gfeatures`
  before `DRIVER_OK`, so once `DRIVER_OK` is read fresh, `gfeatures` is fresh too, and the line
  that then stays in the cache is correct.
- Pros: a few lines in my repo, with ST's functions; only the table's lines are touched; the
  rest of my code and data stay cached.
- Cons: it relies on Linux writing `gfeatures` before `DRIVER_OK` and not changing them while
  the app runs; it works around OpenAMP's own wait instead of through it.

### Option B: Link the resource table into the non-cacheable shared memory
- How it works: place the `.resource_table` section at `0x81200000`, which my app already marks
  non-cacheable.
- Pros: one simple rule, everything both cores write is uncached.
- Cons: needs a custom linker placement, and Linux's remoteproc would have to load part of the
  `.elf` into `ipc-shmem-1`, which I have not checked.

### Option C: Make the code region non-cacheable
- How it works: change the MPU attributes of the code region.
- Pros: no stale reads anywhere in the code region.
- Cons: my code is fetched through the DCACHE; without it, the FFT of 3 axes of 256 samples took
  10.2 ms instead of 0.37 ms (measured 2026-12-01).

### Option D: The full DCACHE invalidate
- How it works: invalidate the whole cache (`CACHEINV`) before each read of the table.
- Pros: one register bit.
- Cons: it also clears dirty lines (RM0506 Rev 2, p. 763), and my data region is write-back, so
  variables not yet written to DDR would be lost.

## Decision

Option A. It fixes exactly the two fields that change after the M33 starts, keeps every other
access cached, and needs no change to Linux or to the memory layout.

## Consequences

- Easier: the start-up handshake with Linux no longer depends on luck; the wait loop is the one
  place where the resource table and the cache meet.
- Harder: if Linux ever changes the table while the app runs (for example, a feature negotiated
  later), my code would not see it; a range invalidate parses the cache's whole tag memory each
  time (RM0506 Rev 2, p. 763), which matters only during the short wait at start-up.

## Interview angle

I turned the M33's data cache on for speed, so a resource table that Linux writes after the M33
starts could be read stale; I force fresh reads of just that table until Linux says it is ready,
instead of giving up the cache or hoping the line gets evicted.
