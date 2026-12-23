/*
 * engine_preference: the engine thread follows the user preference.
 *
 * Runs the engine thread with a 1 s poll interval and one zone that
 * counts its polls. DISABLE must stop the polls, and ENERGY_CONSERVE sent
 * after more than a poll interval must start them again. The preference is
 * wrapped at link time instead of read from TDRUNDIR. Exit status 0 when
 * it passes.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */

#include "thd_engine.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <unistd.h>

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "line %d: %s failed\n", __LINE__, #cond); \
		_exit(1); \
	} \
} while (0)

static std::atomic<int> preference(PREF_ENERGY_CONSERVE);
static std::atomic<int> polls(0);

extern "C" int __wrap__ZN15cthd_preference14get_preferenceEv(cthd_preference *) {
	return preference;
}

class counting_zone: public cthd_zone {
public:
	counting_zone(): cthd_zone(0, "") {}
	void read_zone_temp() override { ++polls; }
	int read_trip_points() override { return THD_SUCCESS; }
	int read_cdev_trip_points() override { return THD_SUCCESS; }

protected:
	int zone_bind_sensors() override { return THD_SUCCESS; }
};

/* As SetCurrentPreference does over D-Bus */
static void set_preference(int pref) {
	preference = pref;
	thd_engine->send_message(PREF_CHANGED, 0, nullptr);
}

static bool polled_within(int seconds) {
	int before = polls;

	for (int i = 0; i < seconds * 10 && polls == before; ++i)
		usleep(100000);
	return polls != before;
}

int main() {
	thd_engine = std::unique_ptr<cthd_engine>(new cthd_engine(""));
	/* Ignore an installed thermal-conf.xml */
	thd_engine->set_config_file("/dev/null");
	thd_engine->thd_parse_features();

	/* true: skip the checks for unsupported platforms */
	CHECK(thd_engine->thd_engine_init(true) == THD_SUCCESS);
	thd_engine->add_zone(std::unique_ptr<cthd_zone>(new counting_zone()));
	thd_engine->set_poll_interval(1);
	CHECK(thd_engine->thd_engine_start() == THD_SUCCESS);
	CHECK(polled_within(5));

	set_preference(PREF_DISABLED);
	usleep(500000);
	CHECK(!polled_within(3));

	set_preference(PREF_ENERGY_CONSERVE);
	CHECK(polled_within(5));

	/* The engine thread is detached: leave without the destructors */
	_exit(0);
}
