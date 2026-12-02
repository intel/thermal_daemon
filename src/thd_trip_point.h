/*
 * thd_trip_point.h: thermal zone trip points class interface
 *
 * Copyright (C) 2012 Intel Corporation. All rights reserved.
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

#ifndef THD_TRIP_POINT_H
#define THD_TRIP_POINT_H

#include "thd_common.h"
#include "thd_sys_fs.h"
#include "thd_preference.h"
#include "thd_cdev.h"

#define __STDC_LIMIT_MACROS
#include <stdint.h>

#include <time.h>
#include <vector>
#include <algorithm>    // std::sort
#include <stdexcept>

typedef enum : uint8_t {
	CRITICAL, HOT, MAX, PASSIVE, ACTIVE, POLLING, INVALID_TRIP_TYPE
} trip_point_type_t;

typedef enum : uint8_t {
	PARALLEL,  // All associated cdevs are activated together
	SEQUENTIAL  // one after other once the previous cdev reaches its max state
} trip_control_type_t;

#define TRIP_PT_INVALID_TARGET_STATE	INT32_MAX

typedef enum : uint8_t {
	EQUAL, GREATER, LESSER, LESSER_OR_EQUAL, GREATER_OR_EQUAL
} trip_point_cdev_depend_rel_t;

/* Step control limits resolved from the cooling device range when applied */
#define STEP_LIMIT_NONE		(INT32_MAX - 1)	/* no limit: min_state */
#define STEP_LIMIT_FULL		(INT32_MAX - 2)	/* full limit: max_state */

/*
 * One point of a step control curve (a PSVT entry): at and above temp the
 * device is limited towards limit, interpolated with the next point. The
 * request moves by step * limit_coeff per sampling period towards a more
 * restrictive limit, by step * unlimit_coeff towards a less restrictive one.
 */
typedef struct {
	int temp;		/* millicelsius */
	int limit;		/* device state, or STEP_LIMIT_NONE/FULL */
	int step;		/* device state units */
	int limit_coeff;
	int unlimit_coeff;
	/* The full limit point after a last MAX entry: reached as PL1 max (no jump) */
	int max_entry;
} step_point_t;

class trip_pt_cdev_t{
public:
	cthd_cdev *cdev;
	int influence;
	int sampling_priod;
	time_t last_op_time;
	int target_state_valid;
	int target_state;
	pid_param_t pid_param;
	cthd_pid pid;
	int min_max_valid;
	int min_state;
	int max_state;
	std::vector<step_point_t> step_points;	/* sorted by temp */
	int step_request;
	bool step_active;
	int step_band;		/* curve point at or below the last temperature */
	int step_period_ms;
	long long step_last_ms;

	trip_pt_cdev_t() {
		cdev = nullptr;
		influence = 0;
		sampling_priod = 0;
		last_op_time = 0;
		target_state_valid = 0;
		target_state = 0;
		pid_param.valid = 0;
		pid_param.kp = 0;
		pid_param.ki = 0;
		pid_param.kd = 0;
		pid_param.mode = PID_ABSOLUTE;
		min_max_valid = 0;
		min_state = 0;
		max_state = 0;
		step_request = 0;
		step_active = false;
		step_band = -1;
		step_period_ms = 0;
		step_last_ms = 0;
	}

	trip_pt_cdev_t(const trip_pt_cdev_t& x) = default;

	~trip_pt_cdev_t() { }

	trip_pt_cdev_t& operator=(const trip_pt_cdev_t& x) = default;

    bool operator > (const trip_pt_cdev_t& other) const {
        return influence > other.influence;
    }

    bool operator < (const trip_pt_cdev_t& other) const {
        return influence < other.influence;
    }

} ;

#define DEFAULT_SENSOR_ID	0xFFFF

static bool trip_cdev_sort(trip_pt_cdev_t &cdev1, trip_pt_cdev_t &cdev2) {
	return (cdev1.influence > cdev2.influence);
}

class cthd_trip_point {
private:
	int index;
	trip_point_type_t type;
	unsigned int temp;
	unsigned int hyst;
	std::vector<trip_pt_cdev_t> cdevs;
	trip_control_type_t control_type;
	int zone_id;
	int sensor_id;
	bool trip_on;
	bool poll_on;
	bool temporary = false;
	/* Temporary trip: monotonic time after which the limit is no longer held */
	long long carry_hold_end_ms = 0;

	cthd_cdev *depend_cdev;
	int depend_cdev_state;
	trip_point_cdev_depend_rel_t depend_cdev_state_rel;
	int crit_trip_count;

	void step_control(trip_pt_cdev_t &cdev, unsigned int read_temp);

	bool check_duplicate(cthd_cdev *cdev, int *index) {
		for (unsigned int i = 0; i < cdevs.size(); ++i) {
			if (cdevs[i].cdev->get_cdev_type() == cdev->get_cdev_type()) {
				*index = i;
				return true;
			}
		}
		return false;
	}

public:
	static constexpr int default_influence = 0;
	static constexpr int consecutive_critical_events = 4;

	cthd_trip_point(int _index, trip_point_type_t _type, unsigned int _temp,
			unsigned int _hyst, int _zone_id, int _sensor_id,
			trip_control_type_t _control_type = PARALLEL);
	bool thd_trip_point_check(int id, unsigned int read_temp, int pref,
			bool *reset);

	void thd_trip_point_add_cdev(cthd_cdev &cdev, int influence,
			int sampling_period = 0, int target_state_valid = 0,
			int target_state =
			TRIP_PT_INVALID_TARGET_STATE, pid_param_t *pid_param = nullptr,
			int min_max_valid = 0, int min_state = 0, int max_state = 0);

	/* sampling_period in 0.1 s */
	void thd_trip_point_add_step_point(cthd_cdev &cdev,
			const step_point_t &point, int sampling_period);
	bool is_step_control() const {
		return cdevs.size() == 1 && cdevs[0].step_points.size();
	}
	const trip_pt_cdev_t *step_cdev() const {
		return is_step_control() ? &cdevs[0] : nullptr;
	}
	int get_trip_index() const {
		return index;
	}
	/*
	 * A temporary trip holding a power limit over a change of the adaptive
	 * target: request held while the sensor is at or above hold_temp, for
	 * at most carry_hold_ms; otherwise released by step * unlimit_coeff per
	 * sampling period (0.1 s). The trip is done once released.
	 */
	static const int carry_hold_ms = 60000;
	void carry_init(cthd_cdev &cdev, int hold_temp, int request, int step,
			int unlimit_coeff, int sampling_period);
	bool carry_finished() const {
		return temporary && cdevs.size() && !cdevs[0].step_active;
	}
	/* Close a curve ending with no limit (MAX): full limit 1 C above it */
	void step_points_finalize();

	void delete_cdevs() {
		cdevs.clear();
	}

	void thd_trip_cdev_state_reset(int force = 0);
	int thd_trip_point_value() {
		return temp;
	}
	void thd_trip_update_set_point(unsigned int new_value) {
		temp = new_value;
	}
	int thd_trip_point_add_cdev_index(int _index, int influence);
	void thd_trip_point_set_control_type(trip_control_type_t type) {
		control_type = type;
	}
	trip_point_type_t get_trip_type() {
		return type;
	}
	unsigned int get_trip_temp() const {
		return temp;
	}
	unsigned int get_trip_hyst() {
		return hyst;
	}
	void update_trip_temp(unsigned int _temp) {
		temp = _temp;
	}
	void update_trip_type(trip_point_type_t _type) {
		type = _type;
	}
	void update_trip_hyst(unsigned int _temp) {
		hyst = _temp;
	}
	int get_sensor_id() {
		return sensor_id;
	}
	unsigned int get_cdev_count() {
		return cdevs.size();
	}


	int is_target_valid(int &target_state) {
		target_state = 0;
		for (unsigned int i = 0; i < cdevs.size(); ++i) {
			trip_pt_cdev_t &cdev = cdevs[i];

			if (cdev.target_state_valid) {
				thd_log_debug("matched %d\n", cdev.target_state);
				target_state = cdev.target_state;
				return THD_SUCCESS;
			}
		}

		return THD_ERROR;
	}

	int set_first_target_invalid() {
		if (cdevs.size()) {
			trip_pt_cdev_t &cdev = cdevs[0];
			cdev.target_state_valid = 0;
			return THD_SUCCESS;
		}

		return THD_ERROR;
	}

	int set_first_target(int state) {
		if (cdevs.size()) {
			trip_pt_cdev_t &cdev = cdevs[0];
			cdev.target_state_valid = 1;
			cdev.target_state = state;
			return THD_SUCCESS;
		}

		return THD_ERROR;
	}

	cthd_cdev* get_first_cdev() {
		if (!cdevs.size())
			return nullptr;

		return cdevs[0].cdev;
	}

	void set_dependency(const std::string& cdev, const std::string& state_str);

#ifndef ANDROID
	trip_pt_cdev_t &get_cdev_at_index(unsigned int index) {
		if (index < cdevs.size())
			return cdevs[index];
		else
			throw std::invalid_argument("index");
	}
#endif

	void trip_cdev_add(trip_pt_cdev_t &trip_cdev) {
		int index;
		if (check_duplicate(trip_cdev.cdev, &index)) {
			cdevs[index].influence = trip_cdev.influence;
		} else
			cdevs.push_back(trip_cdev);

		std::sort(cdevs.begin(), cdevs.end(), trip_cdev_sort);
	}
	void trip_dump() {
		std::string _type_str;
		if (type == CRITICAL)
			_type_str = "critical";
		else if (type == MAX)
			_type_str = "max";
		else if (type == PASSIVE)
			_type_str = "passive";
		else if (type == ACTIVE)
			_type_str = "active";
		else if (type == POLLING)
			_type_str = "polling";
		else if (type == HOT)
			_type_str = "hot";
		else
			_type_str = "invalid";
		thd_log_info(
				"index %d: type:%s temp:%u hyst:%u zone id:%d sensor id:%d control_type:%d cdev size:%lu\n",
				index, _type_str.c_str(), temp, hyst, zone_id, sensor_id,
				control_type, (unsigned long) cdevs.size());

		if (depend_cdev) {
			thd_log_info("Depends on cdev %s:%d:%d\n",
					depend_cdev->get_cdev_type().c_str(), depend_cdev_state_rel,
					depend_cdev_state);
		}

		for (unsigned int i = 0; i < cdevs.size(); ++i) {
			thd_log_info("cdev[%u] %s, Sampling period: %d\n", i,
					cdevs[i].cdev->get_cdev_type().c_str(),
					cdevs[i].sampling_priod);
			if (cdevs[i].target_state_valid)
				thd_log_info("\t target_state:%d\n", cdevs[i].target_state);
			else
				thd_log_info("\t target_state:not defined\n");

			thd_log_info("min_max %d\n", cdevs[i].min_max_valid);

			if (cdevs[i].pid_param.valid)
				thd_log_info("\t pid: kp=%g ki=%g kd=%g\n",
						cdevs[i].pid_param.kp, cdevs[i].pid_param.ki,
						cdevs[i].pid_param.kd);
			for (const step_point_t &p : cdevs[i].step_points)
				thd_log_info("\t step: temp:%d limit:%s%d step:%d coeff:%d/%d\n",
						p.temp, p.limit == STEP_LIMIT_NONE ? "none " :
						p.limit == STEP_LIMIT_FULL ? "full " : "",
						(p.limit == STEP_LIMIT_NONE || p.limit == STEP_LIMIT_FULL) ?
						0 : p.limit, p.step, p.limit_coeff, p.unlimit_coeff);
			if (cdevs[i].min_max_valid) {
				thd_log_info("\t min_state:%d\n", cdevs[i].min_state);
				thd_log_info("\t max_state:%d\n", cdevs[i].max_state);
			}
		}
	}
};
#endif
