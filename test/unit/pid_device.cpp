#include "thd_trip_point.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>

class power_limit : public cthd_cdev {
public:
	int read_gap = 0;

	power_limit() : cthd_cdev(0, "") {
	}

	using cthd_cdev::get_curr_state;
	int get_curr_state(bool) override {
		return curr_state - read_gap;
	}

	void set_curr_state_raw(int state, int) override {
		curr_state = state;
	}

	void set_curr_state(int state, int) override {
		curr_state = state;
	}
};

static time_t elapsed = 100;

static void check_pid_restart(bool in_band) {
	power_limit pl1;
	pl1.set_min_state(41000000);
	pl1.set_max_state(32000000);
	pl1.set_curr_state(41000000, 0);
	pl1.set_inc_dec_value(-2000000);
	pl1.set_debounce_interval(-1);

	cthd_trip_point trip(0, PASSIVE, 52000, 2000, 0, 0);
	pid_param_t param = {};
	param.valid = param.gradual_release = param.time_scaled = 1;
	param.mode = PID_INCREMENTAL;
	param.kp = 16;
	param.kd = 500;
	param.set_point_offset = 500;
	trip.thd_trip_point_add_cdev(pl1, 0, 0, 0, 0, &param, 1, 41000000, 32000000);
	auto poll = [&](int temp) {
		bool reset;
		elapsed += 5;
		trip.thd_trip_point_check(0, temp, PREF_ENERGY_CONSERVE, &reset);
		return pl1.get_curr_state();
	};

	int first = poll(52050);
	assert(first == 41000000 - 16 * 550);
	if (in_band) {
		assert(poll(51050) == 41000000);
		assert(poll(49050) == 41000000);
		cthd_trip_point peer(0, PASSIVE, 52000, 2000, 1, 1);
		peer.thd_trip_point_add_cdev(pl1, 0, 0, 0, 0, &param, 1, 41000000, 35000000);
		bool reset;
		peer.thd_trip_point_check(1, 52050, PREF_ENERGY_CONSERVE, &reset);
		assert(pl1.get_curr_state() == first);
		peer.thd_trip_point_check(1, 48050, PREF_ENERGY_CONSERVE, &reset);
		assert(poll(52050) == first);
		return;
	}
	poll(55050);
	poll(55050);
	assert(poll(55050) == 32000000);
	assert(poll(46050) < 41000000);
	trip.thd_trip_cdev_state_reset();
	assert(pl1.get_curr_state() == 41000000);
	assert(poll(52050) == first);
}

extern "C" int __wrap_clock_gettime(clockid_t clock, struct timespec *ts) {
	assert(clock == CLOCK_BOOTTIME);
	ts->tv_sec = elapsed;
	ts->tv_nsec = 0;
	return 0;
}

static void check_large_delta(double kd) {
	power_limit pl1;
	pl1.set_min_state(41000000);
	pl1.set_max_state(32000000);
	pl1.set_curr_state(41000000, 0);
	pl1.set_debounce_interval(-1);
	pid_param_t param = {};
	param.valid = param.gradual_release = 1;
	param.mode = PID_INCREMENTAL;
	cthd_pid pid;
	pid.set_pid_mode(param.mode);
	pid.set_pid_param(0, 0, kd);
	pid.set_time_scaled(true);
	auto poll = [&](int temp, int active) {
		++elapsed;
		pl1.thd_cdev_set_state(52000, 52000, temp, 0, active, 0, 0,
				0, 0, &param, pid, false, 0, 0, 0);
		return pl1.get_curr_state();
	};

	poll(52000, 1);
	assert(poll(53024, 1) == 32000000);
	assert(poll(52000, 1) == 41000000);
	assert(poll(53024, 1) == 32000000);
	assert(poll(52000, 0) == 41000000);
}

// A cut with CutFromLastLimit at PL1 limit uW, the package drawing gap uW
// below PL1
static void check_cut_gap_at(int limit, int gap, bool from_power,
		int ppcc_step = 500000) {
	power_limit pl1;
	pl1.set_min_state(limit);
	pl1.set_max_state(limit / 3);
	pl1.set_curr_state(limit, 0);
	pl1.set_inc_dec_value(-500000);
	pl1.set_inc_value(-ppcc_step * 2);
	pl1.set_debounce_interval(-1);
	pl1.read_gap = gap;
	pid_param_t param = {};
	param.valid = param.gradual_release = param.time_scaled = 1;
	param.mode = PID_INCREMENTAL;
	param.kp = 25;
	param.backstop_offset = 0;
	param.cut_from_last_limit = true;
	cthd_trip_point trip(0, PASSIVE, 52000, 2000, 0, 0);
	trip.thd_trip_point_add_cdev(pl1, 0, 0, 0, 0, &param, 1, limit, limit / 3);
	bool reset;
	trip.thd_trip_point_check(0, 52050, PREF_ENERGY_CONSERVE, &reset);
	if (pl1.get_curr_state() != limit - (from_power ? gap : 0) - 25 * 50) {
		fprintf(stderr, "cut at %d, gap %d: PL1 %d\n", limit, gap,
				pl1.get_curr_state());
		exit(1);
	}
}

// A cut with CutFromLastLimit, the package drawing gap uW below PL1
static void check_cut_gap(int ppcc_step, int gap, bool from_power) {
	power_limit pl1;
	pl1.set_min_state(41000000);
	pl1.set_max_state(15000000);
	pl1.set_curr_state(41000000, 0);
	pl1.set_inc_dec_value(-500000);
	pl1.set_inc_value(-ppcc_step * 2);
	pl1.set_debounce_interval(-1);
	pl1.read_gap = gap;
	pid_param_t param = {};
	param.valid = param.gradual_release = param.time_scaled = 1;
	param.mode = PID_INCREMENTAL;
	param.kp = 25;
	param.backstop_offset = 0;
	param.cut_from_last_limit = true;
	cthd_trip_point trip(0, PASSIVE, 52000, 2000, 0, 0);
	trip.thd_trip_point_add_cdev(pl1, 0, 0, 0, 0, &param, 1, 41000000, 15000000);
	bool reset;
	trip.thd_trip_point_check(0, 52050, PREF_ENERGY_CONSERVE, &reset);
	if (pl1.get_curr_state() != 41000000 - (from_power ? gap : 0) - 25 * 50) {
		fprintf(stderr, "cut, step %d gap %d: PL1 %d\n", ppcc_step, gap,
				pl1.get_curr_state());
		exit(1);
	}
}

int main(int argc, char **argv) {
	if (argc > 1 && std::string(argv[1]) == "cut-gap") {
		// PPCC steps from 0.1 to 1 W, and none. At 41 W the margin is
		// 5 % of it, 2.05 W.
		for (int step : {100000, 150000, 500000, 1000000, 0}) {
			check_cut_gap(step, 300000, false);
			check_cut_gap(step, 900000, false);
			check_cut_gap(step, 2000000, false);
			check_cut_gap(step, 2100000, true);
			check_cut_gap(step, 7000000, true);
			// A power that can't be read (0): from the limit
			check_cut_gap(step, 41000000, false);
		}
		// At 8 W the margin is the 0.5 W minimum
		check_cut_gap_at(8000000, 400000, false);
		check_cut_gap_at(8000000, 600000, true);
		return 0;
	}
	if (argc > 1 && std::string(argv[1]) == "large-delta") {
		check_large_delta(2097152);
		check_large_delta(3000000);
		return 0;
	}
	check_pid_restart(argc > 1 && std::string(argv[1]) == "band-release");
}
