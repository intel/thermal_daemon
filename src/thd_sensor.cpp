/*
 * thd_sensor.h: thermal sensor class implementation
 *
 * Copyright (C) 2013 Intel Corporation. All rights reserved.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License version
 * 2 or later as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
 * 02110-1301, USA.
 *
 *
 * Author Name <Srinivas.Pandruvada@linux.intel.com>
 *
 */

#include "thd_sensor.h"
#include "thd_engine.h"

cthd_sensor::cthd_sensor(int _index, std::string control_path,
		std::string _type_str, int _type) :
		index(_index), type(_type), sensor_sysfs(std::move(control_path)), sensor_active(
				false), type_str(std::move(_type_str)), async_capable(false), virtual_sensor(
				false), thresholds(0), scale(1) {

}

int cthd_sensor::sensor_update() {
	if (type == SENSOR_TYPE_THERMAL_SYSFS) {
		if (sensor_sysfs.exists("type")) {
			sensor_sysfs.read("type", type_str);
			thd_log_info("sensor_update: type %s\n", type_str.c_str());
		} else
			return THD_ERROR;

		if (sensor_sysfs.exists("temp")) {
			return THD_SUCCESS;
		} else {
			thd_log_msg("sensor id %d: No temp sysfs for reading temp\n",
					index);
			return THD_ERROR;
		}
	}
	if (type == SENSOR_TYPE_RAW) {
		if (sensor_sysfs.exists("")) {
			return THD_SUCCESS;
		} else {
			thd_log_msg("sensor id %d %s: No temp sysfs for reading raw temp\n",
					index, sensor_sysfs.get_base_path().c_str());
			return THD_ERROR;
		}
	}
	return THD_SUCCESS;
}

unsigned int cthd_sensor::read_temperature() {
	csys_fs sysfs;
	int temp, ret;

	thd_log_debug("read_temperature sensor ID %d\n", index);
	temp = 0;  // Initialize before read
	if (type == SENSOR_TYPE_THERMAL_SYSFS)
		ret = sensor_sysfs.read("temp", &temp);
	else
		ret = sensor_sysfs.read("", &temp);
	if (ret < 0 || temp < 0)
		temp = 0;
	thd_log_debug("Sensor %s :temp %u\n", type_str.c_str(), temp);
	return (unsigned int)temp / scale;
}

void cthd_sensor::enable_uevent() {
	csys_fs cdev_sysfs("/sys/class/thermal/");
	std::ostringstream policy_sysfs;

	policy_sysfs << "thermal_zone" << index << "/policy";
	if (cdev_sysfs.exists(policy_sysfs.str().c_str())) {
		cdev_sysfs.write(policy_sysfs.str(), "user_space");
	}
}

int cthd_sensor::set_threshold(int index, int temp) {
	if (type != SENSOR_TYPE_THERMAL_SYSFS)
		return THD_ERROR;

	std::ostringstream tcdev;
	std::ostringstream thres;
	int status = 0;

	if (thd_engine->get_poll_interval())
		return THD_SUCCESS;

	if (!async_capable) {
		return THD_ERROR;
	}
	tcdev << "trip_point_" << index << "_temp";
	thres << temp;
	if (sensor_sysfs.exists(tcdev.str().c_str())) {
		status = sensor_sysfs.write(tcdev.str(), thres.str());
	}
	thd_log_debug("cthd_sensor::set_threshold: status %d\n", status);

	if (status > 0) {
		enable_uevent();
		return THD_SUCCESS;
	} else
		return THD_ERROR;

}

/*
 * Some firmware starts sampling an INT340X sensor only when an alert
 * temperature is set (PAT1, auxiliary trip 1), e.g. SEN1 on the ASUS
 * ExpertBook B7402FEA. Until then the sensor reads 0 C. Set the alert if the
 * sensor reads 0 C and has none. This is needed in polling mode too, where
 * set_threshold() doesn't write the trips.
 */
#define SENSOR_IDLE_TEMP	1000
#define SENSOR_ALERT_TRIP	"trip_point_1_temp"
#define SENSOR_ALERT_UNSET	(-273000)

int cthd_sensor::start_idle_sensor(int temp) {
	int alert = 0;

	if (type != SENSOR_TYPE_THERMAL_SYSFS || virtual_sensor || temp <= 0)
		return THD_ERROR;

	if (read_temperature() >= SENSOR_IDLE_TEMP)
		return THD_SUCCESS;

	if (!sensor_sysfs.exists(SENSOR_ALERT_TRIP)
			|| sensor_sysfs.read(SENSOR_ALERT_TRIP, &alert) < 0
			|| alert > SENSOR_ALERT_UNSET)
		return THD_ERROR;

	if (sensor_sysfs.write(SENSOR_ALERT_TRIP, std::to_string(temp)) <= 0) {
		thd_log_info("Sensor %s reads 0 C, unable to set its alert\n",
				type_str.c_str());
		return THD_ERROR;
	}

	thd_log_info("Sensor %s reads 0 C, set its alert to %d to start it\n",
			type_str.c_str(), temp);

	return THD_SUCCESS;
}

void cthd_sensor::sensor_poll_trip(bool status) {
	if (status)
		thd_engine->thd_engine_poll_enable(index);
	else
		thd_engine->thd_engine_poll_disable(index);
}

void cthd_sensor::sensor_fast_poll(bool status) {
	if (status)
		thd_engine->thd_engine_fast_poll_enable(index);
	else
		thd_engine->thd_engine_fast_poll_disable(index);
}
