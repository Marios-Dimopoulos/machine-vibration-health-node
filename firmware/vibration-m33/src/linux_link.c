#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/ipm.h>

#include <openamp/open_amp.h>
#include <metal/sys.h>
#include <metal/io.h>
#include <resource_table.h>
#include <addr_translation.h>

#include <stm32mp2xx_ll_dcache.h>

#include "linux_link.h"
#include "spectrum_message.h"

/*
 * The link to Linux (RPMsg), on the M33's side. In its own thread, this file sets up the shared
 * memory, the IPCC doorbell and OpenAMP on the rings Linux prepared, opens my endpoint "rpmsg-raw",
 * then wakes OpenAMP each time Linux rings, and turns Linux's "next" into a spectrum request for
 * the FFT thread (ADR-0017). The set-up follows Zephyr's sample
 * samples/subsys/ipc/openamp_rsc_table (v4.5.0), plus a wait for Linux that keeps the resource
 * table fresh in the data cache (ADR-0012).
 */

/*
 * Lowest priority of my threads (the sampler is 0, the FFT thread 5): RPMsg work is short and can
 * wait a few ms, the sampler must never be late. 2 KB of stack, twice the sample's 1 KB: RAM is
 * plentiful, and an overflow would corrupt memory without any message.
 */
#define LINUX_LINK_PRIORITY 6
#define LINUX_LINK_STACK_SIZE 2048

/* The DCACHE's line is 32 bytes (RM0506 Rev 2, p. 756, Table 80). */
#define DCACHE_LINE_SIZE 32U

/* From my overlay: the 1 MB block shared with Linux, and the IPCC as the doorbell. */
#define SHARED_MEMORY_NODE DT_CHOSEN(zephyr_ipc_shm)
#define SHARED_MEMORY_START DT_REG_ADDR(SHARED_MEMORY_NODE)
#define SHARED_MEMORY_SIZE DT_REG_SIZE(SHARED_MEMORY_NODE)

static const struct device *const doorbell = DEVICE_DT_GET(DT_CHOSEN(zephyr_ipc));

/* libmetal keeps pointers to these, so they must live as long as the program. */
static metal_phys_addr_t shared_memory_physical = SHARED_MEMORY_START;
static metal_phys_addr_t resource_table_physical;
static struct metal_io_region shared_memory_io;
static struct metal_io_region resource_table_io;

static void *resource_table;
static struct rpmsg_virtio_device rpmsg_virtio_dev;
static struct rpmsg_device *rpmsg_dev;

/* My endpoint (my door). OpenAMP keeps a pointer to it, so it must live for the whole program. */
static struct rpmsg_endpoint endpoint;

/* Declared in linux_link.h for the FFT thread. Starts at 0: no spectrum requested. */
atomic_t requested_spectrum = ATOMIC_INIT(0);

/* Given by the doorbell interrupt, taken by the link thread. */
static K_SEM_DEFINE(doorbell_sem, 0, 1);

/*
 * Linux rang the doorbell. Runs in the interrupt, so it only wakes the link thread, like my INT1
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
	ipm_send(doorbell, 0, id, NULL, 0);
	return 0;
}

/*
 * Throw away the DCACHE's copy of the resource table, so the next read comes from DDR (ADR-0012).
 * "Invalidate range" drops every line whose address lies between the start and end addresses
 * (RM0506 Rev 2, p. 763). The registers ignore address bits 4:0 (p. 772), so the start is rounded
 * down to a line: otherwise the table's first line would be skipped. My code region is
 * write-through, so no unsaved data is lost.
 */
static void invalidate_resource_table(size_t size)
{
	uint32_t start = (uint32_t)resource_table & ~(DCACHE_LINE_SIZE - 1U);
	uint32_t end = ((uint32_t)resource_table + size - 1U) & ~(DCACHE_LINE_SIZE - 1U);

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
static void wait_for_linux(size_t resource_table_size)
{
	struct fw_rsc_vdev *virtio_dev_entry = rsc_table_to_vdev(resource_table);
	volatile uint8_t *status = &virtio_dev_entry->status;
	int64_t start = k_uptime_get();

	invalidate_resource_table(resource_table_size);
	printk("RPMsg: waiting for Linux, status 0x%02x\n", *status);

	while (!(*status & VIRTIO_CONFIG_STATUS_DRIVER_OK)) {
		k_msleep(1);
		invalidate_resource_table(resource_table_size);
	}

	printk("RPMsg: Linux ready after %d ms, status 0x%02x\n",
	       (int)(k_uptime_get() - start), *status);
}

/* Tell libmetal about the two memory areas, and switch the doorbell on. */
static int setup_memory_and_doorbell(size_t *resource_table_size)
{
	struct metal_init_params metal_params = METAL_INIT_DEFAULTS;
	int size;

	if (metal_init(&metal_params) != 0) {
		printk("RPMsg: metal_init failed\n");
		return -1;
	}

	/* The shared memory: rings and slots. */
	metal_io_init(&shared_memory_io, (void *)SHARED_MEMORY_START, &shared_memory_physical,
		      SHARED_MEMORY_SIZE, -1, 0, addr_translation_get_ops(shared_memory_physical));

	/* The resource table, in my own .elf (section .resource_table). */
	rsc_table_get(&resource_table, &size);
	*resource_table_size = size;
	resource_table_physical = (uintptr_t)resource_table;
	metal_io_init(&resource_table_io, resource_table, &resource_table_physical, size, -1, 0, NULL);

	if (!device_is_ready(doorbell)) {
		printk("RPMsg: IPCC not ready\n");
		return -1;
	}
	ipm_register_callback(doorbell, doorbell_isr, NULL);
	/* Without this, Linux rings and nothing happens on the M33, with no error. */
	if (ipm_set_enabled(doorbell, 1) != 0) {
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
	struct virtio_device *virtio_dev;
	struct fw_rsc_vdev_vring *virtio_ring_entry;

	virtio_dev = rproc_virtio_create_vdev(VIRTIO_DEV_DEVICE, VDEV_ID,
					      rsc_table_to_vdev(resource_table), &resource_table_io,
					      NULL, notify_linux, NULL);
	if (virtio_dev == NULL) {
		printk("RPMsg: could not create the virtio device\n");
		return NULL;
	}

	/* Returns at once: wait_for_linux() already saw DRIVER_OK. */
	rproc_virtio_wait_remote_ready(virtio_dev);

	/* Ring 0 carries M33 -> Linux, ring 1 Linux -> M33 (OpenAMP's rpmsg_virtio.c, device role). */
	virtio_ring_entry = rsc_table_get_vring0(resource_table);
	if (rproc_virtio_init_vring(virtio_dev, 0, virtio_ring_entry->notifyid,
				    (void *)virtio_ring_entry->da, &resource_table_io,
				    virtio_ring_entry->num, virtio_ring_entry->align) != 0) {
		printk("RPMsg: could not set up ring 0\n");
		rproc_virtio_remove_vdev(virtio_dev);
		return NULL;
	}

	virtio_ring_entry = rsc_table_get_vring1(resource_table);
	if (rproc_virtio_init_vring(virtio_dev, 1, virtio_ring_entry->notifyid,
				    (void *)virtio_ring_entry->da, &resource_table_io,
				    virtio_ring_entry->num, virtio_ring_entry->align) != 0) {
		printk("RPMsg: could not set up ring 1\n");
		rproc_virtio_remove_vdev(virtio_dev);
		return NULL;
	}

	if (rpmsg_init_vdev(&rpmsg_virtio_dev, virtio_dev, NULL, &shared_memory_io, NULL) != 0) {
		printk("RPMsg: rpmsg_init_vdev failed\n");
		rproc_virtio_remove_vdev(virtio_dev);
		return NULL;
	}

	return rpmsg_virtio_get_rpmsg_device(&rpmsg_virtio_dev);
}

/*
 * Is this message the command "next"? A message is bytes and a length, not a C string: there is
 * no '\0' at the end, so strcmp() would read past it. echo sends "next\n", so a trailing newline
 * is accepted too.
 */
static bool is_next_command(const char *data, size_t len)
{
	if (len == 5 && data[4] == '\n') {
		len = 4;
	}
	return len == 4 && memcmp(data, "next", 4) == 0;
}

/*
 * Called by OpenAMP for each message that arrives at my endpoint (my door). Before it calls me,
 * OpenAMP has stored the sender's address (src) as my endpoint's destination if it was still
 * unknown, so the spectra go back to it. The parameter list is OpenAMP's (rpmsg_ept_cb);
 * this_endpoint is the same object as my global endpoint.
 *
 * "next" only raises the request: the FFT thread sends the spectrum after its next FFT
 * (ADR-0017). Nothing is sent from here.
 */
static int endpoint_received(struct rpmsg_endpoint *this_endpoint, void *data, size_t len,
			     uint32_t src, void *priv)
{
	if (!is_next_command(data, len)) {
		printk("RPMsg: unknown message, %u bytes from 0x%x\n", (unsigned int)len, src);
		return RPMSG_SUCCESS;
	}

	atomic_set(&requested_spectrum, 1);
	return RPMSG_SUCCESS;
}

int linux_link_send(const void *data, size_t length)
{
	/*
	 * One call is one message: rpmsg_send() never splits, and it cuts anything longer than a slot
	 * without an error (OpenAMP's rpmsg_virtio.c, lines 527-528). So refuse it here instead.
	 */
	if (length > SPECTRUM_MESSAGE_MAX_BYTES) {
		return RPMSG_ERR_PARAM;
	}

	/*
	 * Safe from the FFT thread while the link thread handles a doorbell: OpenAMP takes its own
	 * lock inside each call. rpmsg_send() returns the bytes sent; callers only need 0 or the
	 * error.
	 */
	int ret = rpmsg_send(&endpoint, data, length);

	return (ret < 0) ? ret : 0;
}

static void linux_link_thread(void *p1, void *p2, void *p3)
{
	size_t resource_table_size;

	if (setup_memory_and_doorbell(&resource_table_size) != 0) {
		return;
	}

	wait_for_linux(resource_table_size);

	rpmsg_dev = create_rpmsg_device();
	if (rpmsg_dev == NULL) {
		return;
	}
	printk("RPMsg: ready\n");

	/*
	 * Open my door "rpmsg-raw". RPMSG_ADDR_ANY: OpenAMP picks my number, and Linux's number is
	 * unknown until Linux writes first. OpenAMP announces the door to Linux by itself; Linux loads
	 * rpmsg_char for the name "rpmsg-raw" (an alias my image ships, ADR-0013), which creates
	 * /dev/rpmsg0.
	 */
	if (rpmsg_create_ept(&endpoint, rpmsg_dev, "rpmsg-raw", RPMSG_ADDR_ANY, RPMSG_ADDR_ANY,
			     endpoint_received, NULL) != RPMSG_SUCCESS) {
		printk("RPMsg: could not open the door\n");
		return;
	}
	printk("RPMsg: door rpmsg-raw open at 0x%x\n", endpoint.addr);

	/* Each doorbell from Linux: let OpenAMP look at ring 1, the one Linux sends on. */
	while (1) {
		k_sem_take(&doorbell_sem, K_FOREVER);
		rproc_virtio_notified(rpmsg_virtio_dev.vdev, VRING1_ID);
	}
}

K_THREAD_DEFINE(linux_link_id, LINUX_LINK_STACK_SIZE, linux_link_thread, NULL, NULL, NULL,
		LINUX_LINK_PRIORITY, 0, 0);
