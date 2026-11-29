#include "thd_rapl_power_meter.h"
#include <cassert>
#include <cstdio>
#include <vector>

static std::string root;
static long long elapsed_ms = 100900;
static long long suspended_ms;
static time_t wall = 100;
// The clock read of a sample, counted from 0, that fails, or -1
static int fail_read = -1, clock_read;

// The sweep: samples with one suspend and one scheduling delay, each in
// the gap before one of the meter's clock or energy reads.
struct gap {
	int sample;
	int read;
};
static const gap nowhere = { -2, 0 };
static const gap everywhere = { -1, 0 };
static const int samples = 6;
static const domain_type types[2] = { CORE, PACKAGE };
static const char *names[2] = { "core", "package" };
static const long long watts[2] = { 10, 30 };

static bool sweep;
static std::string energy_path[2];
static long long awake_ns;
static long long energy_nj[2];
static int sample_no, read_no;
static bool energy_read;
static gap suspend_at, delay_at;
static long long suspend_ms, delay_ms, delayed_ms;
static bool restart;
static int reads[samples];
// Boot time of the sample (its read before the energy), and per domain
// the energy read and the time suspended when it was read
static long long stamp_ms[samples];
static unsigned long energy_uj[samples][2];
static long long suspended_at[samples][2];

static void awake(long long ns) {
	awake_ns += ns;
	for (int i = 0; i < 2; ++i)
		energy_nj[i] += watts[i] * ns;
}

// Each read takes cost_ns; the events of its gap happen first.
static void next_read(long long cost_ns) {
	if (!sweep)
		return;
	if ((delay_at.sample == sample_no && delay_at.read == read_no)
			|| (delay_at.sample == everywhere.sample
					&& sample_no < samples - 1)) {
		awake(delay_ms * 1000000);
		delayed_ms += delay_ms;
	}
	if (suspend_at.sample == sample_no && suspend_at.read == read_no) {
		suspended_ms += suspend_ms;
		if (restart)
			energy_nj[0] = energy_nj[1] = 0;
	}
	++read_no;
	awake(cost_ns);
}

// Redirect discovery to the fixture before the meter reads any domains.
extern "C" bool __wrap__ZN7csys_fs6existsEv(csys_fs *fs) {
	fs->update_path(root);
	return true;
}

extern "C" int __real__ZN7csys_fs4readERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEEPm(
		csys_fs *fs, const std::string &path, unsigned long *value);

// The sweep writes the energy file as the meter reads it.
extern "C" int __wrap__ZN7csys_fs4readERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEEPm(
		csys_fs *fs, const std::string &path, unsigned long *value) {
	for (int i = 0; sweep && i < 2; ++i) {
		if (path != energy_path[i])
			continue;
		next_read(40000);
		energy_read = true;
		energy_uj[sample_no][i] = energy_nj[i] / 1000;
		suspended_at[sample_no][i] = suspended_ms;
		std::ofstream(path) << energy_uj[sample_no][i];
	}
	return __real__ZN7csys_fs4readERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEEPm(
			fs, path, value);
}

extern "C" time_t __wrap_time(time_t *value) {
	if (value)
		*value = wall;
	return wall;
}

extern "C" int __wrap_clock_gettime(clockid_t clock, struct timespec *ts) {
	if (clock_read++ == fail_read)
		return -1;
	next_read(300);
	// Boot time is 0.5 ms ahead, as after a suspend, so that it rounds to
	// milliseconds apart from monotonic time.
	long long ns = (elapsed_ms + (clock == CLOCK_BOOTTIME ? suspended_ms : 0))
			* 1000000 + awake_ns + (clock == CLOCK_BOOTTIME ? 500000 : 0);

	if (sweep && clock == CLOCK_BOOTTIME && !energy_read)
		stamp_ms[sample_no] = ns / 1000000;
	ts->tv_sec = ns / 1000000000;
	ts->tv_nsec = ns % 1000000000;
	return 0;
}

// The plain average, as the meter computed it before samples restarted:
// the energy change over boot time between the sample stamps.
struct plain_domain {
	unsigned long long counter;
	int half_way;
	unsigned int power;
};

static bool plain_sample(plain_domain &d, unsigned long uj, long long elapsed) {
	const unsigned long long range = 1000000, threshold = range / 2;
	unsigned long long counter = d.counter, diff = 0;

	d.counter = uj / 1000;
	if (d.half_way && d.counter < threshold) {
		diff = range - counter;
		counter = 0;
		d.half_way = 0;
	} else if (d.counter > threshold)
		d.half_way = 1;
	if (counter)
		d.power = (d.counter - counter + diff) * 1000 / elapsed;
	return counter;
}

// Failed cases: 0, an energy interval with no suspend reads other than the
// plain average; 1, one with a suspend reads neither that nor the last
// power; 2, a suspend between samples, 5 ms over the delays, is missed.
static int failed[3];

static void sweep_case() {
	const char *what[3] = { "awake interval changed",
			"suspended interval misread", "suspend not restarted" };
	unsigned int power[samples][2];
	plain_domain plain[2] = { };
	int fail[3] = { };

	energy_nj[0] = 500000000;
	energy_nj[1] = 1000000000;
	delayed_ms = 0;
	sweep = true;
	cthd_rapl_power_meter m(PACKAGE | CORE);
	m.rapl_start_measure_power();
	for (sample_no = 0; sample_no < samples; ++sample_no) {
		read_no = 0;
		energy_read = false;
		awake(1000000000);
		m.rapl_measure_power();
		reads[sample_no] = read_no;
		for (int i = 0; i < 2; ++i)
			power[sample_no][i] = m.rapl_action_get_last_power(types[i]);
	}
	sweep = false;

	auto flag = [&](int f, int k, int i) {
		if (fail[f]++)
			return;
		if (failed[f]++ < 3)
			printf("%s: suspend %lld ms at sample %d read %d restart %d,"
					" delay %lld ms at sample %d read %d: sample %d %s"
					" reads %u uW, plain %u uW\n", what[f], suspend_ms,
					suspend_at.sample, suspend_at.read, restart, delay_ms,
					delay_at.sample, delay_at.read, k, names[i],
					power[k][i], plain[i].power * 1000);
	};
	for (int k = 0; k < samples; ++k) {
		long long elapsed = k ? stamp_ms[k] - stamp_ms[k - 1] : 1;
		bool restarted = k;

		assert(!k || elapsed >= 500);
		for (int i = 0; i < 2; ++i) {
			bool kept = plain_sample(plain[i], energy_uj[k][i], elapsed);
			unsigned int got = power[k][i];
			unsigned int last = k ? power[k - 1][i] : 0;
			bool suspend = k && suspended_at[k][i] != suspended_at[k - 1][i];

			restarted = restarted && got == last;
			if (!suspend && kept && got != plain[i].power * 1000)
				flag(0, k, i);
			if (suspend && got != plain[i].power * 1000 && got != last)
				flag(1, k, i);
		}
		if (suspend_at.sample == k && !suspend_at.read
				&& suspend_ms > delayed_ms + 5 && !restarted)
			flag(2, k, 1);
	}
}

int main(int argc, char **argv) {
	assert(argc == 2);
	root = std::string(argv[1]) + "/";
	energy_path[0] = root + "pkg/core/energy_uj";
	energy_path[1] = root + "pkg/energy_uj";
	cthd_rapl_power_meter meter(PACKAGE);
	meter.rapl_start_measure_power();
	auto sample = [&](int energy_uj) {
		std::ofstream(root + "pkg/energy_uj") << energy_uj;
		clock_read = 0;
		meter.rapl_measure_power();
		return meter.rapl_action_get_last_power(PACKAGE);
	};

	assert(sample(1000000) == 0);
	elapsed_ms += 1250;
	wall += 2;
	assert(sample(51000000) == 40000000);
	elapsed_ms += 100;
	assert(sample(52000000) == 40000000);
	elapsed_ms += 400;
	wall -= 300;
	assert(sample(61000000) == 20000000);

	// A failed first boot time read skips the sample; a failed monotonic
	// or second boot time read leaves no upper bound, so the next sample
	// averages over a suspend as before.
	int uj = 61000000;
	for (int f = 0; f < 3; ++f) {
		unsigned int last = f ? 30000000 : 20000000;

		elapsed_ms += 1000;
		fail_read = f;
		assert(sample(uj += 40000000) == (f ? 40000000 : last));
		fail_read = -1;
		suspended_ms += 1000;
		elapsed_ms += 1000;
		assert(sample(uj += 10000000) == (f ? 5000000 : last));
		suspended_ms += 1000;
		elapsed_ms += 1000;
		assert(sample(uj += 20000000) == (f ? 5000000 : last));
		elapsed_ms += 1000;
		assert(sample(uj += 30000000) == 30000000);
	}

	// A counter lower without a wrap (reset) restarts the sample: the
	// last power is kept, and the next sample reads normally.
	elapsed_ms += 1000;
	assert(sample(uj += 30000000) == 30000000);
	elapsed_ms += 1000;
	assert(sample(5000000) == 30000000);
	elapsed_ms += 1000;
	assert(sample(25000000) == 20000000);
	uj = 25000000;

	// Every suspend gap of samples 1 to 3 and before 4, every delay gap of
	// samples 0 to 4 or all of them, a counter kept or restarted.
	suspend_at = delay_at = nowhere;
	sweep_case();
	int n = reads[1], cases = 0;
	std::vector<gap> suspend_gaps, delay_gaps = { nowhere, everywhere };
	for (int k = 0; k < 5; ++k)
		for (int r = 0; r < n; ++r) {
			if ((k && k < 4) || (k == 4 && !r))
				suspend_gaps.push_back( { k, r });
			delay_gaps.push_back( { k, r });
		}
	for (gap s : suspend_gaps)
		for (long long s_ms : { 0, 1, 2, 3, 4, 5, 6, 10, 100, 400, 1000, 60000,
				999000 })
			for (bool r : { false, true })
				for (gap d : delay_gaps)
					for (long long d_ms : { 1, 2, 3, 100, 600, 1500 }) {
						if ((d.sample == nowhere.sample && d_ms > 1)
								|| (r && !s_ms))
							continue;
						suspend_at = s;
						suspend_ms = s_ms;
						restart = r;
						delay_at = d;
						delay_ms = d.sample == nowhere.sample ? 0 : d_ms;
						sweep_case();
						++cases;
					}
	printf("%d reads a sample, %d cases: %d change an awake interval, %d"
			" misread a suspended one, %d miss a suspend\n", n, cases,
			failed[0], failed[1], failed[2]);
	fflush(stdout);
	assert(!failed[0] && !failed[1] && !failed[2]);
}
