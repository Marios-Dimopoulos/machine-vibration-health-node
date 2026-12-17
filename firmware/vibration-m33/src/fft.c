#include <math.h>
#include <zephyr/kernel.h>
#include <arm_math.h>

#include "adxl345.h"
#include "linux_link.h"
#include "sampler.h"
#include "status_led.h"
#include "timing.h"

/* Zephyr: a smaller number is a higher priority. main (the sampler) runs at 0. */
#define FFT_PRIORITY	5
#define FFT_STACK_SIZE	2048

/*
 * A real FFT of N samples gives bins 0 to N/2: 0 = the mean, N/2 = exactly fs/2. CMSIS-DSP packs
 * those two into its first complex number, so N/2 numbers come out for N/2 + 1 bins.
 */
#define N_BINS		(N_SAMPLES / 2)

/*
 * Peaks reported per axis. After each one, PEAK_SPREAD bins on each side are erased: the Hann
 * window spreads one frequency over about 2 bins each way, so the next search finds a new peak.
 */
#define N_PEAKS		3
#define PEAK_SPREAD	3

/* The FFT's work arrays: static, so they are not on the thread's 2 KB stack. */
static arm_rfft_fast_instance_f32 fft;
static float hann[N_SAMPLES];
static float fft_in[N_SAMPLES];
static float fft_out[N_SAMPLES];
static float magnitude[N_BINS];

/* One peak of one axis, as whole numbers, since printk cannot print floats. */
struct peak {
	int freq_tenths_hz;	/* in tenths of a Hz */
	int amp_mg;	/* amplitude of that frequency, in milli-g */
};

/*
 * Once, at the start: the FFT's tables for N_SAMPLES, and the Hann weights, 0 at both ends and 1 in
 * the middle, so the two ends of a buffer meet without a jump. false if the FFT cannot be set up.
 */
static bool fft_setup(void)
{
	/*
	 * CMSIS-DSP has tables only for 32, 64, ... 4096 samples. Any other N_SAMPLES gives an error
	 * here, and without this check every FFT would then run on missing tables and print garbage
	 * without any warning.
	 */
	if (arm_rfft_fast_init_f32(&fft, N_SAMPLES) != ARM_MATH_SUCCESS) {
		printk("FFT: no tables for N_SAMPLES = %d (must be 32, 64, ... 4096)\n", N_SAMPLES);
		return false;
	}

	for (int i = 0; i < N_SAMPLES; i++) {
		hann[i] = 0.5f * (1.0f - cosf(2.0f * PI * i / N_SAMPLES));
	}
	return true;
}

/*
 * One axis of a buffer, from raw units to its N_PEAKS strongest frequencies, strongest first. fs is
 * the buffer's measured rate.
 */
static void find_peaks(const int16_t *axis, float fs, struct peak peaks[N_PEAKS])
{
	float mean = 0.0f;

	/* The mean is gravity (and the sensor's offset): removed, or bin 0 would drown the rest. */
	for (int i = 0; i < N_SAMPLES; i++) {
		mean += axis[i];
	}
	mean /= N_SAMPLES;

	/* Raw units to floats (same values, room for decimals), mean removed, Hann window applied. */
	for (int i = 0; i < N_SAMPLES; i++) {
		fft_in[i] = ((float)axis[i] - mean) * hann[i];
	}

	/* The FFT (0 = forward). It uses fft_in as scratch space, so fft_in is garbage afterwards. */
	arm_rfft_fast_f32(&fft, fft_in, fft_out, 0);

	/* The size of each bin, sqrt(re^2 + im^2). magnitude[0] mixes bins 0 and N/2: skipped. */
	arm_cmplx_mag_f32(fft_out, magnitude, N_BINS);

	for (int n = 0; n < N_PEAKS; n++) {
		/* The strongest of bins 1 to N/2 - 1 that is left. */
		float max;
		uint32_t index;

		arm_max_f32(&magnitude[1], N_BINS - 1, &max, &index);
		int bin = index + 1;

		/*
		 * Bin size to amplitude: x 2 / N (the FFT's own scale, one side only), x 2 again (the
		 * Hann window halves the signal on average), then raw units to mg. Exact when the
		 * frequency sits on a bin; up to about 15 % low when it falls halfway between two bins.
		 */
		float amp_raw_units = max * 4.0f / N_SAMPLES;

		/* Bin k is the frequency k x fs / N. */
		peaks[n].freq_tenths_hz = (int)(bin * fs / N_SAMPLES * 10.0f + 0.5f);
		peaks[n].amp_mg = (int)(amp_raw_units * 1000.0f / ADXL345_RAW_UNITS_PER_G + 0.5f);

		/* Erase this peak's hill, so the next search finds a different one. */
		for (int k = bin - PEAK_SPREAD; k <= bin + PEAK_SPREAD; k++) {
			if (k >= 1 && k < N_BINS) {
				magnitude[k] = 0.0f;
			}
		}
	}
}

/* One line per axis: its peaks, strongest first. */
static void print_peaks(char axis, const struct peak peaks[N_PEAKS])
{
	printk("  %c:", axis);
	for (int n = 0; n < N_PEAKS; n++) {
		printk(" %4d.%d Hz %3d mg", peaks[n].freq_tenths_hz / 10,
		       peaks[n].freq_tenths_hz % 10, peaks[n].amp_mg);
	}
	printk("\n");
}

/*
 * The FFT thread: sleeps until a buffer is full, finds the strongest frequencies of each
 * axis, gives the buffer back, then takes Linux's spectrum request if there is one. It must give
 * each buffer back before the sampler fills the other one, or samples are lost (counted in
 * dropped_samples_total).
 */
static void fft_thread(void *p1, void *p2, void *p3)
{
	struct sample_buffer *buf;
	/* The time of the three FFTs, over every buffer since start-up (timing.c). */
	struct timing_stats fft_stats;
	/* Buffers thrown away since start-up because the sampler marked them bad. */
	uint32_t bad_buffers_total = 0;

	/* No FFT possible: LD3 steady on, as for the other start-up failures, and the thread ends. */
	if (!fft_setup()) {
		status_led_on();
		return;
	}
	timing_reset(&fft_stats);

	while (1) {
		k_msgq_get(&full_q, &buf, K_FOREVER);

		/*
		 * Samples were lost while this buffer was filled (Overrun, a missed interrupt or a failed
		 * SPI read). The gap breaks the even spacing the FFT assumes and the measured rate, so its
		 * spectrum would be wrong: no FFT, just count it and give it back.
		 */
		if (buf->bad) {
			bad_buffers_total++;
			printk("buffer %c: bad (samples lost), skipped. Bad buffers %u\n",
			       buf->name, bad_buffers_total);
			k_msgq_put(&free_q, &buf, K_NO_WAIT);
			continue;
		}

		/*
		 * The real rate of this buffer, measured by the sampler between two watermark interrupts.
		 * The guard cannot trigger with N_SAMPLES far above 16; it protects the division.
		 */
		if (buf->rate_samples == 0 || buf->rate_cycles == 0) {
			k_msgq_put(&free_q, &buf, K_NO_WAIT);
			continue;
		}
		float fs = buf->rate_samples * (float)sys_clock_hw_cycles_per_sec() / buf->rate_cycles;

		/* Time the three FFTs with the CPU's cycle counter (300 MHz). */
		struct peak px[N_PEAKS], py[N_PEAKS], pz[N_PEAKS];
		uint32_t fft_start_cycles = k_cycle_get_32();

		find_peaks(buf->x, fs, px);
		find_peaks(buf->y, fs, py);
		find_peaks(buf->z, fs, pz);
		uint32_t cycles = k_cycle_get_32() - fft_start_cycles;

		timing_add(&fft_stats, cycles);
		struct timing_result fft_avg_max = timing_summary(&fft_stats);

		int fs_tenths_hz = (int)(fs * 10.0f + 0.5f);

		printk("buffer %c: %d.%d Hz, dropped samples %u, bad buffers %u\n",
		       buf->name, fs_tenths_hz / 10, fs_tenths_hz % 10, buf->dropped_samples_total,
		       bad_buffers_total);
		printk("  FFT of 3 axes: %u us (since start-up: avg %u us, max %u us)\n",
		       k_cyc_to_us_floor32(cycles), fft_avg_max.avg_us, fft_avg_max.max_us);
		printk("  sample: wake %u us (max %u), read %u us (max %u), store %u us (max %u)\n",
		       buf->wake.avg_us, buf->wake.max_us, buf->read.avg_us, buf->read.max_us,
		       buf->store.avg_us, buf->store.max_us);
		print_peaks('X', px);
		print_peaks('Y', py);
		print_peaks('Z', pz);
		status_led_toggle();

		/* Done: the sampler may fill it again. Given back before sending (ADR-0017). */
		k_msgq_put(&free_q, &buf, K_NO_WAIT);

		/*
		 * If the A35 requested a spectrum: atomic_clear() sets the flag back to 0 and returns
		 * its old value in one step, so taking the request can never erase a newer one.
		 */
		if (atomic_clear(&requested_spectrum)) {
			printk("  spectrum requested (sending comes in step 3)\n");
		}
	}
}

/* Created and started at boot. It waits in k_msgq_get until the sampler hands over a buffer. */
K_THREAD_DEFINE(fft_id, FFT_STACK_SIZE, fft_thread, NULL, NULL, NULL,
		FFT_PRIORITY, 0, 0);
