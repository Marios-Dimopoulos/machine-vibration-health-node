#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/ipm.h>

#include <openamp/open_amp.h>
#include <metal/sys.h>
#include <metal/io.h>
#include <resource_table.h>
#include <addr_translation.h>

#include <stm32mp2xx_ll_dcache.h>

/*
 * RPMsg with Linux, on the M33's side. This file sets up the shared memory, the IPCC doorbell and
 * OpenAMP, in its own thread, then wakes OpenAMP each time Linux rings. The set-up follows
 * Zephyr's sample samples/subsys/ipc/openamp_rsc_table (v4.5.0), plus a wait for Linux that keeps
 * the resource table fresh in the data cache (ADR-0012).
 */

/*
 * Lowest priority of my threads (the sampler is 0, the FFT thread 5): RPMsg work is short and can
 * wait a few ms, the sampler must never be late. 2 KB of stack, twice the sample's 1 KB: RAM is
 * plentiful, and an overflow would corrupt memory without any message.
 */
#define RPMSG_THREAD_PRIORITY 6
#define RPMSG_STACK_SIZE 2048

/* The DCACHE's line is 32 bytes (RM0506 Rev 2, p. 756, Table 80). */
#define DCACHE_LINE_SIZE 32U

/* From my overlay: the 1 MB block shared with Linux, and the IPCC as the doorbell. */
#define SHM_NODE DT_CHOSEN(zephyr_ipc_shm)
#define SHM_START_ADDR DT_REG_ADDR(SHM_NODE)
#define SHM_SIZE DT_REG_SIZE(SHM_NODE)

static const struct device *const ipm = DEVICE_DT_GET(DT_CHOSEN(zephyr_ipc));

/* libmetal keeps pointers to these, so they must live as long as the program. */
static metal_phys_addr_t shm_physmap = SHM_START_ADDR;
static metal_phys_addr_t rsc_physmap;
static struct metal_io_region shm_io;
static struct metal_io_region rsc_io;

static void *rsc_table;
static struct rpmsg_virtio_device rvdev;
static struct rpmsg_device *rpdev;

/* Given by the doorbell interrupt, taken by the RPMsg thread. */
static K_SEM_DEFINE(doorbell_sem, 0, 1);

/*
 * Linux rang the doorbell. Runs in the interrupt, so it only wakes the RPMsg thread, like my INT1
 * handler wakes the sampler.
 */
static void doorbell_isr(const struct device *dev, void *user_data, uint32_t id,
			 volatile void *data)
{
	k_sem_give(&doorbell_sem);
}

/*
 * Called by OpenAMP when it has put something on a ring for Linux: ring Linux's doorbell. The IPCC
 * carries no data, only the ring's id (Zephyr's ipm_stm32_ipcc.c: "No data transmission, only
 * doorbell").
 */
static int notify_linux(void *priv, uint32_t id)
{
	ipm_send(ipm, 0, id, NULL, 0);
	return 0;
}

/*
 * Throw away the DCACHE's copy of the resource table, so the next read comes from DDR (ADR-0012).
 * "Invalidate range" drops every line whose address lies between the start and end addresses
 * (RM0506 Rev 2, p. 763). The registers ignore address bits 4:0 (p. 772), so the start is rounded
 * down to a line: otherwise the table's first line would be skipped. My code region is
 * write-through, so no unsaved data is lost.
 */
static void rsc_table_invalidate(size_t size)
{
	uint32_t start = (uint32_t)rsc_table & ~(DCACHE_LINE_SIZE - 1U);
	uint32_t end = ((uint32_t)rsc_table + size - 1U) & ~(DCACHE_LINE_SIZE - 1U);

	LL_DCACHE_SetStartAddress(DCACHE, start);
	LL_DCACHE_SetEndAddress(DCACHE, end);
	LL_DCACHE_SetCommand(DCACHE, LL_DCACHE_COMMAND_INVALIDATE_BY_ADDR);
	LL_DCACHE_StartCommand(DCACHE);
	while (LL_DCACHE_IsActiveFlag_BUSYCMD(DCACHE)) {
	}
	LL_DCACHE_ClearFlag_CMDEND(DCACHE);
}

/*
 * Wait until Linux's RPMsg driver is ready: it writes gfeatures, then DRIVER_OK into the status
 * byte, after the M33 has started. Each read is made fresh from DDR (ADR-0012); once DRIVER_OK is
 * seen, the cached copy is correct and OpenAMP can read the table normally.
 */
static void wait_for_linux(size_t rsc_size)
{
	struct fw_rsc_vdev *vdev_rsc = rsc_table_to_vdev(rsc_table);
	volatile uint8_t *status = &vdev_rsc->status;
	int64_t start = k_uptime_get();

	rsc_table_invalidate(rsc_size);
	printk("RPMsg: waiting for Linux, status 0x%02x\n", *status);

	while (!(*status & VIRTIO_CONFIG_STATUS_DRIVER_OK)) {
		k_msleep(1);
		rsc_table_invalidate(rsc_size);
	}

	printk("RPMsg: Linux ready after %d ms, status 0x%02x\n",
	       (int)(k_uptime_get() - start), *status);
}

/* Tell libmetal about the two memory areas, and switch the doorbell on. */
static int setup_memory_and_doorbell(size_t *rsc_size)
{
	struct metal_init_params metal_params = METAL_INIT_DEFAULTS;
	int size;

	if (metal_init(&metal_params) != 0) {
		printk("RPMsg: metal_init failed\n");
		return -1;
	}

	/* The shared memory: rings and slots. */
	metal_io_init(&shm_io, (void *)SHM_START_ADDR, &shm_physmap, SHM_SIZE, -1, 0,
		      addr_translation_get_ops(shm_physmap));

	/* The resource table, in my own .elf (section .resource_table). */
	rsc_table_get(&rsc_table, &size);
	*rsc_size = size;
	rsc_physmap = (uintptr_t)rsc_table;
	metal_io_init(&rsc_io, rsc_table, &rsc_physmap, size, -1, 0, NULL);

	if (!device_is_ready(ipm)) {
		printk("RPMsg: IPCC not ready\n");
		return -1;
	}
	ipm_register_callback(ipm, doorbell_isr, NULL);
	/* Without this, Linux rings and nothing happens on the M33, with no error. */
	if (ipm_set_enabled(ipm, 1) != 0) {
		printk("RPMsg: could not enable the IPCC\n");
		return -1;
	}

	return 0;
}

/*
 * Create the virtio device (the M33 is the "device" side, Linux the "driver"), set up its two
 * rings from the addresses Linux wrote into the table, and put RPMsg on top. As in the sample.
 */
static struct rpmsg_device *create_rpmsg_device(void)
{
	struct virtio_device *vdev;
	struct fw_rsc_vdev_vring *vring_rsc;

	vdev = rproc_virtio_create_vdev(VIRTIO_DEV_DEVICE, VDEV_ID, rsc_table_to_vdev(rsc_table),
					&rsc_io, NULL, notify_linux, NULL);
	if (vdev == NULL) {
		printk("RPMsg: could not create the virtio device\n");
		return NULL;
	}

	/* Returns at once: wait_for_linux() already saw DRIVER_OK. */
	rproc_virtio_wait_remote_ready(vdev);

	/* Ring 0 carries M33 -> Linux, ring 1 Linux -> M33 (OpenAMP's rpmsg_virtio.c, device role). */
	vring_rsc = rsc_table_get_vring0(rsc_table);
	if (rproc_virtio_init_vring(vdev, 0, vring_rsc->notifyid, (void *)vring_rsc->da, &rsc_io,
				    vring_rsc->num, vring_rsc->align) != 0) {
		printk("RPMsg: could not set up ring 0\n");
		goto failed;
	}

	vring_rsc = rsc_table_get_vring1(rsc_table);
	if (rproc_virtio_init_vring(vdev, 1, vring_rsc->notifyid, (void *)vring_rsc->da, &rsc_io,
				    vring_rsc->num, vring_rsc->align) != 0) {
		printk("RPMsg: could not set up ring 1\n");
		goto failed;
	}

	if (rpmsg_init_vdev(&rvdev, vdev, NULL, &shm_io, NULL) != 0) {
		printk("RPMsg: rpmsg_init_vdev failed\n");
		goto failed;
	}

	return rpmsg_virtio_get_rpmsg_device(&rvdev);

failed:
	rproc_virtio_remove_vdev(vdev);
	return NULL;
}

static void rpmsg_thread(void *p1, void *p2, void *p3)
{
	size_t rsc_size;

	if (setup_memory_and_doorbell(&rsc_size) != 0) {
		return;
	}

	wait_for_linux(rsc_size);

	rpdev = create_rpmsg_device();
	if (rpdev == NULL) {
		return;
	}
	printk("RPMsg: ready\n");

	/* Each doorbell from Linux: let OpenAMP look at ring 1, the one Linux sends on. */
	while (1) {
		k_sem_take(&doorbell_sem, K_FOREVER);
		rproc_virtio_notified(rvdev.vdev, VRING1_ID);
	}
}

K_THREAD_DEFINE(rpmsg_tid, RPMSG_STACK_SIZE, rpmsg_thread, NULL, NULL, NULL,
		RPMSG_THREAD_PRIORITY, 0, 0);
