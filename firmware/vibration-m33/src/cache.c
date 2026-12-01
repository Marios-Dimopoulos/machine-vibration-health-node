#include <zephyr/init.h>
#include <stm32mp2xx_ll_dcache.h>

/*
 * The M33's data cache, on before any driver starts (ADR-0009). My code and data live in DDR, and
 * without the cache every access goes to DDR: the FFT was 27 times slower. The DCACHE is off after
 * reset (RM0506 Rev 2, p. 760) and Zephyr does not turn it on for this chip. It caches what the MPU
 * marks cacheable, which in Zephyr's setup is my code and data (p. 760).
 */
static int dcache_enable(void)
{
	/* After reset the DCACHE invalidates itself (p. 760); wait until that is done. */
	while (LL_DCACHE_IsActiveFlag_BUSY(DCACHE)) {
	}
	LL_DCACHE_Enable(DCACHE);
	return 0;
}

/* Called by Zephyr during boot: first level after the CPU setup, first in that level. */
SYS_INIT(dcache_enable, PRE_KERNEL_1, 0);
