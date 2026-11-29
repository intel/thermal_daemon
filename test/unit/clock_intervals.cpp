/*
 * clock_intervals: interval checks on a fake monotonic clock.
 *
 *   clock_intervals sampling_period|condition_time
 *
 * clock_gettime() is wrapped at link time, so each check sets the
 * clock's second or makes the read fail. Exit status 0 when it passes.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */

#include "thd_trip_point.h"
#include "thd_gddv.h"
#include "thd_util.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

static time_t monotonic_sec;
static bool clock_failed;

extern "C" int __wrap_clock_gettime(clockid_t, struct timespec *ts) {
	if (clock_failed)
		return -1;
	ts->tv_sec = monotonic_sec;
	ts->tv_nsec = 0;
	return 0;
}

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "line %d: %s failed\n", __LINE__, #cond); \
		exit(1); \
	} \
} while (0)

class cthd_gddv_test {
public:
	static int compare_time(cthd_gddv &gddv, const condition &c) {
		return gddv.compare_time(c);
	}
};

class counting_cdev: public cthd_cdev {
public:
	int calls = 0;
	counting_cdev(): cthd_cdev(0, "") {
		set_max_state(1000);
		set_debounce_interval(0);
	}
	void set_curr_state(int state, int) override {
		curr_state = state;
		++calls;
	}
};

/* A trip with SamplingPeriod 2 writes its cdev at most every 2 s */
static void sampling_period() {
	counting_cdev cdev;
	cthd_trip_point trip(0, PASSIVE, 50000, 2000, 0, DEFAULT_SENSOR_ID);
	bool reset = false;
	auto activate = [&]() {
		trip.thd_trip_point_check(0, 60000, PREF_ENERGY_CONSERVE, &reset);
	};

	trip.thd_trip_point_add_cdev(cdev, 0, 2);
	/* The first second of the clock is a valid time */
	for (int i = 0; i < 20; ++i)
		activate();
	CHECK(cdev.calls == 1);
	monotonic_sec = 1;
	activate();
	CHECK(cdev.calls == 1);
	monotonic_sec = 2;
	activate();
	CHECK(cdev.calls == 2);

	/* A failed read neither acts nor forgets the last action */
	clock_failed = true;
	activate();
	CHECK(cdev.calls == 2);
	clock_failed = false;
	monotonic_sec = 3;
	activate();
	CHECK(cdev.calls == 2);
	monotonic_sec = 4;
	activate();
	CHECK(cdev.calls == 3);
}

/* A condition with FOR <= 10 holds for its first 10 s only */
static void condition_time() {
	cthd_gddv gddv;
	condition c{};

	monotonic_sec = 100;
	c.state_entry_time = thd_monotonic_sec();
	c.time = 10;
	c.time_comparison = ADAPTIVE_LESSER_OR_EQUAL;
	clock_failed = true;
	CHECK(cthd_gddv_test::compare_time(gddv, c) == THD_ERROR);
	clock_failed = false;
	CHECK(cthd_gddv_test::compare_time(gddv, c) == THD_SUCCESS);
	monotonic_sec += 10;
	CHECK(cthd_gddv_test::compare_time(gddv, c) == THD_SUCCESS);
	monotonic_sec += 1;
	CHECK(cthd_gddv_test::compare_time(gddv, c) == THD_ERROR);
}

int main(int argc, char *argv[]) {
	if (argc != 2) {
		fprintf(stderr, "usage: %s sampling_period|condition_time\n", argv[0]);
		return 2;
	}
	if (!strcmp(argv[1], "sampling_period"))
		sampling_period();
	else if (!strcmp(argv[1], "condition_time"))
		condition_time();
	else
		return 2;
	return 0;
}
