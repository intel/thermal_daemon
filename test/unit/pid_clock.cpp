#include "thd_pid.h"
#include <cstdio>
#include <cstdlib>

/* Not assert(): it would check nothing when built with -DNDEBUG */
#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
		exit(1); \
	} \
} while (0)

static time_t elapsed;
static time_t wall = 1000;

extern "C" time_t __wrap_time(time_t *value) {
	if (value)
		*value = wall;
	return wall;
}

extern "C" int __wrap_clock_gettime(clockid_t clock, struct timespec *ts) {
	CHECK(clock == CLOCK_BOOTTIME);
	ts->tv_sec = elapsed;
	ts->tv_nsec = 0;
	return 0;
}

int main() {
	cthd_pid pid;
	pid.set_pid_param(0, 1, 0);
	pid.set_target_temp(50000);
	CHECK(pid.pid_output(50001) == 0);
	elapsed += 4;
	wall -= 300;
	CHECK(pid.pid_output(50001) == 4);
	elapsed += 4;
	wall += 3600;
	CHECK(pid.pid_output(50001) == 8);
	pid.reset();
	CHECK(pid.pid_output(50001, 2) == 2);

	pid.reset();
	pid.set_pid_mode(PID_INCREMENTAL);
	pid.set_time_scaled(true);
	pid.set_pid_param(2, 0, 3);
	CHECK(pid.pid_output(50001) == 2);
	elapsed += 5;
	wall -= 300;
	CHECK(pid.pid_output(50003) == 36);
	elapsed += 4;
	wall += 3600;
	CHECK(pid.pid_output(50003) == 24);
}
