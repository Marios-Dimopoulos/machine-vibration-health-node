#include <math.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <arm_math.h>

#include "adxl345.h"
#include "linux_link.h"
#include "sampler.h"
#include "spectrum_message.h"
#include "status_led.h"
#include "timing.h"

/* Zephyr: a smaller number is a higher priority. main (the sampler) runs at 0. */
#define FFT_PRIORITY	5
#define FFT_STACK_SIZE	2048

/*
 * A real FFT of N samples gives bins 0 to N/2: 0 = the mean (0 Hz), N/2 = exactly fs/2. Bin k is
 * the frequency k x fs / N.
 */
#define SPECTRUM_BINS	(SAMPLES_PER_AXIS / 2 + 1)

/* All the floats of one spectrum (X, Y, Z: 3075), and the messages they need, rounded up (26). */
#define SPECTRUM_FLOATS	(3 * SPECTRUM_BINS)
#define DATA_MESSAGES	DIV_ROUND_UP(SPECTRUM_FLOATS, FLOATS_PER_MESSAGE)

/* Raw units to milli-g. */
#define MG_PER_RAW_UNIT	(1000.0f / ADXL345_RAW_UNITS_PER_G)

/*
 * Peaks reported per axis. After each one, PEAK_SPREAD bins on each side are erased: the Hann
 * window spreads one frequency over about 2 bins each way, so the next search finds a new peak.
 */
#define N_PEAKS		3
#define PEAK_SPREAD	3

/* The FFT's work arrays: static, so they are not on the thread's 2 KB stack. */
static arm_rfft_fast_instance_f32 fft;
static float hann[SAMPLES_PER_AXIS];
static float fft_in[SAMPLES_PER_AXIS];
static float fft_out[SAMPLES_PER_AXIS];

/*
 * The spectrum of the last good buffer: the amplitude in mg of bins 0 to N/2, for X, Y, Z (rows
 * 0, 1, 2). This is what goes to Linux (ADR-0014). It is separate from the sample buffer, so the
 * buffer can go back to the sampler before the spectrum is sent.
 */
static float spectrum_mg[3][SPECTRUM_BINS];

/* A copy of one axis's spectrum for the peak search, which erases each peak it finds. */
static float peak_search[SPECTRUM_BINS];

/* One peak of one axis, as whole numbers, since printk cannot print floats. */
struct peak {
	int freq_tenths_hz;	/* in tenths of a Hz */
	int amp_mg;	/* amplitude of that frequency, in milli-g */
};

/*
 * Once, at the start: the FFT's tables for SAMPLES_PER_AXIS, and the Hann weights, 0 at both ends
 * and 1 in the middle, so the two ends of a buffer meet without a jump. false if the FFT cannot be
 * set up.
 */
static bool fft_setup(void)
{
	/*
	 * CMSIS-DSP has tables only for 32, 64, ... 4096 samples. Any other SAMPLES_PER_AXIS gives an
	 * error here, and without this check every FFT would then run on missing tables and print
	 * garbage without any warning.
	 */
	if (arm_rfft_fast_init_f32(&fft, SAMPLES_PER_AXIS) != ARM_MATH_SUCCESS) {
		printk("FFT: no tables for SAMPLES_PER_AXIS = %d (must be 32, 64, ... 4096)\n",
		       SAMPLES_PER_AXIS);
		return false;
	}

	for (int i = 0; i < SAMPLES_PER_AXIS; i++) {
		hann[i] = 0.5f * (1.0f - cosf(2.0f * PI * i / SAMPLES_PER_AXIS));
	}
	return true;
}

/*
 * One axis of a buffer, from raw units to the amplitude in mg of each bin, 0 to N/2. The result is
 * written straight into axis_spectrum_mg, which is one row of spectrum_mg (not a copy).
 */
static void compute_spectrum(const int16_t *axis, float axis_spectrum_mg[SPECTRUM_BINS])
{
	float mean = 0.0f;

	/* The mean is gravity (and the sensor's offset): removed, or bin 0 would drown the rest. */
	for (int i = 0; i < SAMPLES_PER_AXIS; i++) {
		mean += axis[i];
	}
	mean /= SAMPLES_PER_AXIS;

	/* Raw units to floats (same values, room for decimals), mean removed, Hann window applied. */
	for (int i = 0; i < SAMPLES_PER_AXIS; i++) {
		fft_in[i] = ((float)axis[i] - mean) * hann[i];
	}

	/* The FFT (0 = forward). It uses fft_in as scratch space, so fft_in is garbage afterwards. */
	arm_rfft_fast_f32(&fft, fft_in, fft_out, 0);

	/*
	 * CMSIS-DSP packs the N/2 + 1 bins into N floats: fft_out[0] is bin 0 and fft_out[1] is bin
	 * N/2, both real numbers; then (real, imaginary) pairs for bins 1 to N/2 - 1
	 * (arm_rfft_fast_f32.c). So the size sqrt(re^2 + im^2) of bins 1 to N/2 - 1 first, then the
	 * two real ones on their own.
	 */
	arm_cmplx_mag_f32(&fft_out[2], &axis_spectrum_mg[1], SPECTRUM_BINS - 2);
	axis_spectrum_mg[0] = fabsf(fft_out[0]);
	axis_spectrum_mg[SPECTRUM_BINS - 1] = fabsf(fft_out[1]);

	/*
	 * Bin size to amplitude in mg: x 1 / N (the FFT's own scale), x 2 (the Hann window halves the
	 * signal on average), then raw units to mg. Bins 1 to N/2 - 1 get x 2 more: a real signal is
	 * split between a positive and a negative frequency, and only the positive half is kept, so
	 * they get x 4 / N in all, as before. Bins 0 and N/2 have no negative twin. Exact when the
	 * frequency sits on a bin; up to about 15 % low when it falls halfway between two bins.
	 */
	const float edge_scale = 1.0f / SAMPLES_PER_AXIS * 2.0f * MG_PER_RAW_UNIT;
	const float scale = 2.0f * edge_scale;

	arm_scale_f32(&axis_spectrum_mg[1], scale, &axis_spectrum_mg[1], SPECTRUM_BINS - 2);
	axis_spectrum_mg[0] *= edge_scale;
	axis_spectrum_mg[SPECTRUM_BINS - 1] *= edge_scale;
}

/*
 * The N_PEAKS strongest frequencies of one axis's spectrum, strongest first. fs is the buffer's
 * measured rate. It searches a copy, because the search erases each peak it finds.
 */
static void find_peaks(const float axis_spectrum_mg[SPECTRUM_BINS], float fs,
		       struct peak peaks[N_PEAKS])
{
	memcpy(peak_search, axis_spectrum_mg, sizeof(peak_search));

	for (int n = 0; n < N_PEAKS; n++) {
		/*
		 * The strongest of bins 1 to N/2 - 1 that is left: bin 0 is the removed mean, and bin
		 * N/2 sits at the edge, fs/2.
		 */
		float max_mg;
		uint32_t index;

		arm_max_f32(&peak_search[1], SPECTRUM_BINS - 2, &max_mg, &index);
		int bin = index + 1;

		/* Bin k is the frequency k x fs / N. */
		peaks[n].freq_tenths_hz = (int)(bin * fs / SAMPLES_PER_AXIS * 10.0f + 0.5f);
		peaks[n].amp_mg = (int)(max_mg + 0.5f);

		/* Erase this peak's hill, so the next search finds a different one. */
		for (int k = bin - PEAK_SPREAD; k <= bin + PEAK_SPREAD; k++) {
			if (k >= 1 && k < SPECTRUM_BINS - 1) {
				peak_search[k] = 0.0f;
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
 * Send spectrum_mg to Linux as 27 messages (ADR-0014): part 0 with the information, then parts 1
 * to 26 with the amplitudes. Returns 0, or the error of the first send that failed; the rest is
 * then not sent, since Linux throws away a spectrum with a missing part.
 */
static int send_spectrum(uint32_t spectrum_number, const struct spectrum_information *information)
{
	/*
	 * Static: a data message is 496 bytes and the stack only 2 KB. One is enough for all the
	 * parts, because linux_link_send() has copied the bytes out when it returns. The spare bytes
	 * are never written, so they stay 0.
	 */
	static struct spectrum_information_message information_message;
	static struct spectrum_data_message data_message;

	information_message.header.spectrum_number = spectrum_number;
	information_message.header.part_number = 0;
	information_message.information = *information;

	int ret = linux_link_send(&information_message, sizeof(information_message));

	if (ret != 0) {
		return ret;
	}

	/* The rows of a 2D array sit back to back in memory: X, Y, Z as one list of 3075 floats. */
	const float *all_floats = &spectrum_mg[0][0];

	data_message.header.spectrum_number = spectrum_number;
	for (int part = 1; part <= DATA_MESSAGES; part++) {
		/* This part's floats: the next 122, or what is left (25) in the last part. */
		int start = (part - 1) * FLOATS_PER_MESSAGE;
		int count = MIN(FLOATS_PER_MESSAGE, SPECTRUM_FLOATS - start);
		size_t data_bytes = count * sizeof(float);

		data_message.header.part_number = part;
		memcpy(data_message.amplitude_mg, &all_floats[start], data_bytes);

		ret = linux_link_send(&data_message, sizeof(data_message.header) + data_bytes);
		if (ret != 0) {
			return ret;
		}
	}
	return 0;
}

/*
 * The FFT thread: sleeps until a buffer is full, computes the spectrum of each axis and finds its
 * strongest frequencies, gives the buffer back, then sends the spectrum if Linux requested one. It
 * must give each buffer back before the sampler fills the other one, or samples are lost (counted
 * in dropped_samples_total).
 */
static void fft_thread(void *p1, void *p2, void *p3)
{
	struct sample_buffer *buf;
	/* The time of the three FFTs, over every buffer since start-up (timing.c). */
	struct timing_stats fft_stats;
	/* Buffers thrown away since start-up because the sampler marked them bad. */
	uint32_t bad_buffers_total = 0;
	/* The time to send one spectrum to Linux, over every spectrum sent (ADR-0017). */
	struct timing_stats send_stats;
	/*
	 * The number the next full buffer gets. Every buffer takes one, sent or not, so a spectrum
	 * Linux did not get shows there as a jump in the number (ADR-0014).
	 */
	uint32_t next_spectrum_number = 0;

	/* No FFT possible: LD3 steady on, as for the other start-up failures, and the thread ends. */
	if (!fft_setup()) {
		status_led_on();
		return;
	}
	timing_reset(&fft_stats);
	timing_reset(&send_stats);

	while (1) {
		k_msgq_get(&full_q, &buf, K_FOREVER);
		uint32_t spectrum_number = next_spectrum_number++;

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
		 * The guard cannot trigger with SAMPLES_PER_AXIS far above 16; it protects the division.
		 */
		if (buf->rate_samples == 0 || buf->rate_cycles == 0) {
			k_msgq_put(&free_q, &buf, K_NO_WAIT);
			continue;
		}
		float fs = buf->rate_samples * (float)sys_clock_hw_cycles_per_sec() / buf->rate_cycles;

		/*
		 * Time the three spectra and the peak searches with the CPU's cycle counter (300 MHz),
		 * so the time stays comparable with the earlier "FFT of 3 axes" figures.
		 */
		struct peak px[N_PEAKS], py[N_PEAKS], pz[N_PEAKS];
		uint32_t fft_start_cycles = k_cycle_get_32();

		compute_spectrum(buf->x, spectrum_mg[0]);
		compute_spectrum(buf->y, spectrum_mg[1]);
		compute_spectrum(buf->z, spectrum_mg[2]);
		find_peaks(spectrum_mg[0], fs, px);
		find_peaks(spectrum_mg[1], fs, py);
		find_peaks(spectrum_mg[2], fs, pz);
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

		/*
		 * Part 0's information, copied now: once the buffer is given back, the sampler may
		 * already be filling it again.
		 */
		struct spectrum_information information = {
			.sample_rate_hz = fs,
			.samples_per_axis = SAMPLES_PER_AXIS,
			.dropped_samples_total = buf->dropped_samples_total,
			.bad_buffers_total = bad_buffers_total,
		};

		/* Done: the sampler may fill it again. Given back before sending (ADR-0017). */
		k_msgq_put(&free_q, &buf, K_NO_WAIT);

		/*
		 * If the A35 requested a spectrum: atomic_clear() sets the flag back to 0 and returns
		 * its old value in one step, so taking the request can never erase a newer one.
		 */
		if (atomic_clear(&requested_spectrum)) {
			uint32_t send_start_cycles = k_cycle_get_32();
			int ret = send_spectrum(spectrum_number, &information);
			uint32_t send_cycles = k_cycle_get_32() - send_start_cycles;

			if (ret != 0) {
				printk("  spectrum %u: sending failed (OpenAMP error %d)\n",
				       spectrum_number, ret);
			} else {
				/* Includes any wait for a free slot towards Linux. */
				timing_add(&send_stats, send_cycles);
				struct timing_result send_avg_max = timing_summary(&send_stats);

				printk("  spectrum %u sent: %u us (since start-up: avg %u us, max %u us)\n",
				       spectrum_number, k_cyc_to_us_floor32(send_cycles),
				       send_avg_max.avg_us, send_avg_max.max_us);
			}
		}
	}
}

/* Created and started at boot. It waits in k_msgq_get until the sampler hands over a buffer. */
K_THREAD_DEFINE(fft_id, FFT_STACK_SIZE, fft_thread, NULL, NULL, NULL,
		FFT_PRIORITY, 0, 0);
