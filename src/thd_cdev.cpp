/*
 * thd_cdev.cpp: thermal cooling class implementation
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

/*
 * This is parent class for all cooling devices. Most of the functions
 * are implemented in interface file except set state.
 * set_state uses the interface to get the current state, max state and
 * set the device state.
 * When state = 0, it causes reduction in the cooling device state
 * when state = 1, it increments cooling device state
 * When increments, it goes step by step, unless it finds that the temperature
 * can't be controlled by previous state with in def_poll_interval, otherwise
 * it will increase exponentially.
 * Reduction is always uses step by step to reduce ping pong affect.
 *
 */

#include "thd_cdev.h"
#include "thd_engine.h"
#include "thd_util.h"

// Clamp to cdev min state or trip specific min if valid
int cthd_cdev::thd_clamp_state_min(int _state, int temp_min_state, int temp_max_state)
{
	if (min_state <= max_state) {
		int _min_state = min_state;

		if (temp_min_state && temp_min_state > min_state)
			_min_state = temp_min_state;

		if (_state < _min_state)
			_state = _min_state;

		thd_log_debug("def_min_state:%d curr_min_state:%d _state:%d\n", min_state, temp_min_state, _state);
		return _state;
	}

	int _min_state = min_state;

	if (temp_min_state && temp_min_state < min_state)
		_min_state = temp_min_state;

	if (_state > _min_state)
		_state = _min_state;

	thd_log_debug("def_max_state:%d curr_max_state:%d _state:%d\n", max_state, temp_max_state, _state);

 	return _state;
}

// Clamp to cdev max state or trip specific max if valid
int cthd_cdev::thd_clamp_state_max(int _state, int temp_min_state, int temp_max_state)
{
	if (min_state <= max_state) {
		int _max_state = max_state;

		if (temp_max_state && temp_max_state < max_state)
			_max_state = temp_max_state;

		if (_state > _max_state)
			_state = _max_state;

		thd_log_debug("def_max_state:%d curr_max_state:%d _state:%d\n", max_state, temp_max_state, _state);
		return _state;
	}

	int _max_state = max_state;

	if (temp_max_state && temp_max_state > max_state)
		_max_state = temp_max_state;

	if (_state < _max_state)
		_state = _max_state;

	thd_log_debug("def_max_state:%d curr_max_state:%d _state:%d\n", min_state, temp_min_state, _state);

	return _state;
}

int cthd_cdev::thd_cdev_exponential_controller(int set_point, int target_temp,
		int temperature, int state, int zone_id, int temp_min_state, int temp_max_state) {

	int control = state;
	int _curr_state, _max_state, _state;

	_max_state = get_max_state();

	if (state) {
		// Get the latest state, which for some devices read the state from the hardware
		_curr_state = get_curr_state(true);
		// Clamp the current state to min_state, as we start from min to max for
		// activation of a cooling device
		_curr_state = thd_clamp_state_min(_curr_state, temp_min_state, temp_max_state);
		thd_log_debug(
				"thd_cdev_set_%d:curr state %d max state %d temp_min:%d temp_max:%d\n",
				index, _curr_state, _max_state, temp_min_state, temp_max_state);

		if (inc_val)
			_state = _curr_state + inc_val;
		else
			_state = _curr_state + inc_dec_val;

		if (trend_increase) {
			// This means this is a repeat call for activation
			if (curr_pow == 0)
				base_pow_state = _curr_state;

			if (curr_pow < default_max_exponent)
				++curr_pow;

			if (inc_val)
				_state = base_pow_state + int_2_pow(curr_pow) * inc_val;
			else
				_state = base_pow_state + int_2_pow(curr_pow) * inc_dec_val;

			// Check for the overflow exhaust the valid range
			if (((inc_val < 0) && (base_pow_state < _state))
					|| ((inc_val > 0) && (base_pow_state > _state)))
				_state = max_state;

			thd_log_info(
					"cdev index:%d consecutive call, increment exponentially state %d (min %d max %d) (%d:%d)\n",
					index, _state, min_state, _max_state, base_pow_state, curr_pow);

		} else {
			curr_pow = 0;
		}

		// Make sure that the state is not beyond max_state
		_state = thd_clamp_state_max(_state, temp_min_state, temp_max_state);

		trend_increase = true;
		thd_log_debug("op->device:%s %d\n", type_str.c_str(), _state);
		_state = step_bound(_state);
		set_curr_state(_state, control);
	} else {
		// Get the latest state, which is not the latest from the hardware but last set state to the device
		_curr_state = get_curr_state();
		//_curr_state = thd_clamp_state_max(_curr_state);
		_curr_state = thd_clamp_state_max(_curr_state, temp_min_state, temp_max_state);

		thd_log_debug("thd_cdev_set_%d:curr state %d max state %d\n", index,
				_curr_state, _max_state);

		curr_pow = 0;
		trend_increase = false;

		if (auto_down_adjust == false) {
    			int step = dec_val;

			// Fallback when dec_val is not provided: pick sign by range direction.
			if (!step)
				step = (min_state <= max_state) ? inc_dec_val : -inc_dec_val;

			// Normalize sign so "reduce cooling" always moves toward min_state.
			if (min_state <= max_state && step < 0)
				step = -step;
			else if (min_state > max_state && step > 0)
				step = -step;

			_state = _curr_state - step;

			// Keep state inside allowed bounds (with temp overrides).
			_state = thd_clamp_state_min(_state, temp_min_state, temp_max_state);
			_state = thd_clamp_state_max(_state, temp_min_state, temp_max_state);

			thd_log_info("op->device:%s %d\n", type_str.c_str(), _state);
			_state = step_bound(_state);
			set_curr_state(_state, control);
		} else {
			// Force to effective min, then ensure full range clamp.
			_state = min_state;
			_state = thd_clamp_state_min(_state, temp_min_state, temp_max_state);
			_state = thd_clamp_state_max(_state, temp_min_state, temp_max_state);

			thd_log_debug("op->device: force min %s %d\n", type_str.c_str(), _state);
			_state = step_bound(_state);
			set_curr_state(_state, control);
		}
	}

	thd_log_info(
			"Set : threshold:%d, temperature:%d, cdev:%d(%s), curr_state:%d, max_state:%d\n",
			set_point, temperature, index, type_str.c_str(), get_curr_state(),
			max_state);

	thd_log_debug("<<thd_cdev_set_state %d\n", state);

	return THD_SUCCESS;
}

static bool sort_clamp_values_asc(const zone_trip_limits_t& limit_1,
		const zone_trip_limits_t& limit_2) {
	return (limit_1.target_value < limit_2.target_value);
}

static bool sort_clamp_values_dec(const zone_trip_limits_t& limit_1,
		const zone_trip_limits_t& limit_2) {
	return (limit_1.target_value > limit_2.target_value);
}

static bool sort_min_max_values_asc(const zone_trip_limits_t& limit_1,
		const zone_trip_limits_t& limit_2) {
	return (limit_1._min_state < limit_2._min_state);
}

static bool sort_min_max_values_dec(const zone_trip_limits_t& limit_1,
		const zone_trip_limits_t& limit_2) {
	return (limit_1._max_state > limit_2._max_state);
}

/*
 * How the state is set?
 * If the state set is called before debounce interval, then simply return
 * success.
 * It is possible that same cdev is used by two trips in the same zone or
 * different zone. So if one trip activated a cdev (state = 1), even if the
 * other trip calls for deactivation (state = 0), the trip shouldn't be
 * deactivated. This is implemented by adding each activation to push the
 * zone, trip and target_value to a list if not present and remove on
 * call for deactivation. After deleting from the list if the list still
 * has members, that means that this device is still under activation from
 * some other trip. So in this case simply return without changing the state
 * of cdev.
 *
 * Special handling when a target value is passed:
 *
 * In addition a zone trip can call for a particular target value for this
 * cdev (When it doesn't want the exponential or pid control to use, this
 * is true when multiple trips wants to use the cdev with different state
 * values. They way we support this:
 * When a valid target value is set then we push to the list, sorted using
 * increasing target values. The passed target value is set, no check is
 * done here to check the state higher/lower than the current state. This
 * is done during trip_point_check class.
 * When off is called for device, then we check if the zone in our list,
 * if yes, we remove this zone and set the next higher value state from
 * the list. If this is the current zone is the last then we remove
 * the zone and set the state to minimum state.
 */

int cthd_cdev::thd_cdev_set_state(int set_point, int target_temp,
		int temperature, int hard_target, int state, int zone_id, int trip_id,
		int target_state_valid, int target_value, pid_param_t *pid_param,
		cthd_pid &pid, bool force, int min_max_valid, int _min_state,
		int _max_state) {

	time_t tm;
	long long ret;
	bool cut_only = false;

	if (!state && in_min_state() && zone_trip_limits.size() == 0) {
		// This means that the there is no device in activated state
		// There are no entries in the list, cdev is min state and
		// there is a call for deactivation.
		return THD_SUCCESS;
	}

	tm = thd_interval_sec();

	thd_log_debug(
			">>thd_cdev_set_state temperature %d:%d index:%d state:%d :zone:%d trip_id:%d target_state_valid:%d target_value :%d force:%d min_state:%d max_state:%d\n",
			target_temp, temperature, index, state, zone_id, trip_id,
			target_state_valid, target_value, force, _min_state, _max_state);

	if (state) {
		bool found = false;
		bool first_entry = false;

		if (zone_trip_limits.size() == 0) {
			first_entry = true;
		} else {
			// Search for the zone and trip id in the list
			for (unsigned int i = 0; i < zone_trip_limits.size(); ++i) {
				if (zone_trip_limits[i].zone == zone_id
						&& zone_trip_limits[i].trip == trip_id) {
					found = true;
					break;
				}
			}
		}

		// If not found in the list add to the list
		if (!found) {
			zone_trip_limits_t limit;

			limit.zone = zone_id;
			limit.trip = trip_id;
			limit.target_state_valid = target_state_valid;
			limit.target_value = target_value;
			/* Only for the opt-in PID behaviour (ITMT), see below */
			limit.pid = pid_param && pid_param->valid
					&& pid_param->gradual_release;

			// Cap the trip min max limits to actual cooling device trips
			// Here min_state and max_state are for cooling device and
			// _min_state and _max_state are defined for per trip
			// in thermal table
			if (min_max_valid) {
				if (_min_state == TRIP_PT_INVALID_TARGET_STATE || !_min_state)
					_min_state = min_state;

				if (_max_state == TRIP_PT_INVALID_TARGET_STATE || !_max_state)
					_max_state = max_state;
			} else {
				_max_state = 0;
				_min_state = 0;
			}

			limit._max_state = _max_state;
			limit._min_state = _min_state;
			limit._min_max_valid = min_max_valid;

			thd_log_info("Added zone %d trip %d clamp_valid %d clamp %d _min:%d _max:%d\n",
					limit.zone, limit.trip, limit.target_state_valid,
					limit.target_value, limit._min_state, limit._max_state);
			zone_trip_limits.push_back(limit);

			if (target_state_valid) {
				if (min_state < max_state) {
					std::sort(zone_trip_limits.begin(), zone_trip_limits.end(),
							sort_clamp_values_asc);
				} else {
					std::sort(zone_trip_limits.begin(), zone_trip_limits.end(),
							sort_clamp_values_dec);
				}
			}

			// Target state and min_max_valid or mutually exclusive
			// in thermal tables. So no need to consolidate min/max with
			// target
			// The table will be ordered so that most restrictive is the
			// first entry
			if (min_max_valid) {
				if (min_state > max_state) {
					std::sort(zone_trip_limits.begin(), zone_trip_limits.end(),
							sort_min_max_values_dec);
				} else {
					std::sort(zone_trip_limits.begin(), zone_trip_limits.end(),
							sort_min_max_values_asc);
				}
			}
		}

		zone_trip_limits_t limit;

		/* The below check to keep static analysis happy. There is no way
		 * zone_trip_limits.size() == 0.
		 * The above !found case ensures at least size == 1
		 */
		unsigned int zone_trips_size = zone_trip_limits.size();

		if (!zone_trips_size)
			zone_trips_size = 1;

		limit = zone_trip_limits[zone_trips_size - 1];
		target_state_valid = limit.target_state_valid;

		target_value = limit.target_value;
		_max_state = limit._max_state;
		_min_state = limit._min_state;

		zone_trip_limits_t *self = find_zone_trip_limit(zone_id, trip_id);

		if (self && self->pid && pid_param)
			self->hot = temperature
					> target_temp - pid_param->set_point_offset;

		/*
		 * A gradual release PID limit owned by another trip: that trip's
		 * PID drives the state, and releases it. This trip only cuts,
		 * while above its set point, within its own range. The owner
		 * doesn't release past the state it asked for (pid_arbitrate()).
		 */
		if (limit.pid && (limit.zone != zone_id || limit.trip != trip_id)) {
			if (!self || !self->pid || !self->hot) {
				thd_log_debug("PID limit owned by [%d: %d]: ignore\n",
						limit.zone, limit.trip);
				return THD_SUCCESS;
			}
			cut_only = true;
			_max_state = self->_max_state;
			_min_state = self->_min_state;
		}

		if (!first_entry && target_state_valid
				&& cmp_current_state(
						map_target_state(target_state_valid, target_value))
						<= 0) {
			thd_log_debug("Already more constraint\n");
			return THD_SUCCESS;
		}

		if (!force && !cut_only && last_state == state && state
			&& (!tm || (tm - last_action_time) <= debounce_interval)) {
			thd_log_debug(
				"Ignore: delay < debounce interval : %d, %d, %d, %d, %d\n",
				set_point, temperature, index, get_curr_state(), max_state);
			return THD_SUCCESS;
		}
	} else {
		thd_log_debug("zone_trip_limits.size() %zu\n", (size_t)zone_trip_limits.size());
		if (zone_trip_limits.size() > 0) {
			int length = zone_trip_limits.size();
			int _target_state_valid = 0;
			int i;
			int erased = 0;
			zone_trip_limits_t limit;

			/*
			 * Erase this trip's entry wherever it is. Only the last one
			 * is the active limit; an entry left behind before it would
			 * become the active limit later, of a trip no longer active.
			 */
			for (i = length - 1; i >= 0; --i) {
				limit = zone_trip_limits[i];

				if (limit.zone == zone_id && limit.trip == trip_id) {
					_target_state_valid = limit.target_state_valid;
					zone_trip_limits.erase(zone_trip_limits.begin() + i);
					thd_log_info("Erased  [%d: %d %d\n", zone_id, trip_id,
							target_value);
					erased = (i == length - 1);
					break;
				}
			}

			/*
			 * The next limit is a PID one: its trip's PID takes over
			 * from the current state at its next call.
			 */
			if (erased && zone_trip_limits.size()
					&& zone_trip_limits.back().pid) {
				thd_log_debug("PID limit [%d: %d] takes over\n",
						zone_trip_limits.back().zone,
						zone_trip_limits.back().trip);
				return THD_SUCCESS;
			}

			if (zone_trip_limits.size()) {
				limit = zone_trip_limits[zone_trip_limits.size() - 1];
				target_value = limit.target_value;
				target_state_valid = limit.target_state_valid;
				_max_state = limit._max_state;
				_min_state = limit._min_state;
				zone_id = limit.zone;
				trip_id = limit.trip;
				// If the above loop caused erase of last control
				// then the next one in the line will be activated.
				// If not erased, this means that the previous
				// lower control is still active.
				if (!erased)
				{
					thd_log_debug(
							"Currently active limit by [%d: %d %d %d]: ignore\n",
							zone_id, trip_id, target_state_valid, target_value);
					return THD_SUCCESS;
				}

			} else if (_target_state_valid){
				// If the deleted entry has a target then on deactivation
				// set the state to min_state
				target_value = get_min_state();
			} else if (force) {
				thd_log_info("forced to min_state\n");
				target_state_valid = 1;
				target_value = get_min_state();
			}
		} else {
			if (force) {
				thd_log_info("forced to min_state\n");
				target_state_valid = 1;
				target_value = get_min_state();
			} else {
				target_state_valid = 0;
			}
		}
	}

	time_t prev_action_time = last_action_time;
	int prev_state = last_state;

	if (tm)
		last_action_time = tm;
	last_state = state;

	curr_state = get_curr_state();
	if (curr_state == get_min_state()) {
		control_begin();
		curr_pow = 0;
		trend_increase = false;
	}

	if (target_state_valid) {
		target_value = step_bound(target_value);
		set_curr_state_raw(target_value, state);
		curr_state = target_value;
		ret = THD_SUCCESS;
		thd_log_info("Set : %d, %d, %d, %d, %d\n", set_point, temperature,
				index, get_curr_state(), max_state);
	} else if (hard_target) {
		ret = get_max_state();
		set_curr_state_raw(ret, state);
		thd_log_info("Set max : %d, %d, %d, %d, %d\n", set_point, temperature,
				index, get_curr_state(), max_state);
		ret = THD_SUCCESS;

	} else if (pid_param && pid_param->valid) {
		pid.set_target_temp(target_temp - pid_param->set_point_offset);
		bool inverted = (get_min_state() > get_max_state());

		if (pid_param->mode == PID_INCREMENTAL) {
			/*
			 * Incremental PID: same formula as absolute (Kp*e + Ki*∫e + Kd*de/dt)
			 * but anchored to curr_state instead of min_state.
			 *
			 * Active (state=1):
			 *   new_state = curr_state - pid_output   (inverted range)
			 *   new_state = curr_state + pid_output   (normal range)
			 *   → power limit keeps decreasing each poll while temp > target
			 *
			 * Deactivating (state=0):
			 *   Restore to min_state (no restriction) and reset PID.
			 *   This avoids leaving the power limit partially reduced
			 *   after the trip threshold is no longer exceeded.
			 *
			 *   With gradual_release, keep running the PID instead, so
			 *   the limit is released in proportion to the (negative)
			 *   error, never made more restrictive. Called each poll
			 *   below the trip until the device is back at min_state.
			 */
			if (state == 0 && pid_param->gradual_release) {
				ret = pid.pid_output(temperature, 0);
				if (inverted)
					ret = -ret;
				if ((inverted && ret < 0) || (!inverted && ret > 0))
					ret = 0;
				ret += get_curr_state();
			} else if (state == 0) {
				ret = get_min_state();
			} else {
				ret = pid.pid_output(temperature, 0);
				if (inverted)
					ret = -ret;
				/*
				 * With gradual release, release from the current limit:
				 * stepping from the measured power (e.g. near idle)
				 * would limit further while asked to release. With
				 * cut_from_last_limit, cut from the current limit too,
				 * unless the power read is clearly below it: a load held
				 * at PL1 reads a few hundred mW below it. Clearly: by 5 %
				 * of the limit, at least 0.5 W. A power that can't be
				 * read (0) cuts from the limit.
				 */
				if (pid_param->gradual_release)
					ret = pid_gradual_bound(ret, inverted, set_point,
							target_temp - pid_param->set_point_offset,
							temperature, pid, *pid_param);
				if (pid_param->gradual_release
						&& (inverted ? ret >= 0 : ret <= 0))
					ret += get_curr_state();
				else if (pid_param->gradual_release
						&& pid_param->cut_from_last_limit) {
					long long last = get_curr_state();
					long long now = get_curr_state(true);
					long long margin = llabs(last) / 20;

					if (margin < 500000)
						margin = 500000;
					ret += (now > 0 && (inverted ? last - now : now - last) > margin)
							? now : last;
				} else
					ret += get_curr_state(true);
			}
		} else if (state == 0) {
			/*
			 * Absolute PID, trip cleared: restore min_state, as the
			 * incremental PID does. Its integral restarts with the
			 * current state each time, so running it here held the
			 * limit until the zone was reset.
			 */
			ret = get_min_state();
		} else {
			/* Absolute PID: output is the desired offset from min_state */
			int initial_val = get_curr_state(true) - get_min_state();
			if (inverted)
				initial_val = -initial_val;
			ret = pid.pid_output(temperature, initial_val);
			if (inverted)
				ret = -ret;
			ret += get_min_state();
		}

		/*
		 * Clamp to the trip's own range (ITMT PL1 min/max, XML
		 * TargetMinState/TargetMaxState): never less limited than
		 * _min_state, never more limited than _max_state. The latter is
		 * applied last, as the default controller does, so an entry whose
		 * PL1 minimum is above the device range (e.g. 28 W with PL1 at
		 * most 20 W) doesn't limit at all.
		 */
		if (state && _min_state && _max_state) {
			if (inverted) {
				if (ret > _min_state)
					ret = _min_state;
				if (ret < _max_state)
					ret = _max_state;
			} else {
				if (ret < _min_state)
					ret = _min_state;
				if (ret > _max_state)
					ret = _max_state;
			}
		}

		/* Clamp to valid state range (handles both normal and inverted) */
		if (get_min_state() < get_max_state()) {
			if (ret > get_max_state())
				ret = get_max_state();
			if (ret < get_min_state())
				ret = get_min_state();
		} else {
			if (ret < get_max_state())
				ret = get_max_state();
			if (ret > get_min_state())
				ret = get_min_state();
		}
		if (state && pid_param->gradual_release) {
			int arbitrated = (int) ret;

			if (!pid_arbitrate(&arbitrated, zone_id, trip_id, cut_only)) {
				/* Not a cut: the owner's PID drives the state */
				last_action_time = prev_action_time;
				last_state = prev_state;
				return THD_SUCCESS;
			}
			ret = arbitrated;
		}

		bool releasing = (state == 0 && pid_param->gradual_release
				&& ret != get_min_state());

		ret = step_bound(ret);
		set_curr_state_raw(ret, releasing ? 1 : state);
		thd_log_info("Set pid(%s%s): set_pt:%d temp:%d cdev:%d(%s) state:%d max:%d\n",
				pid_param->mode == PID_INCREMENTAL ? "inc" : "abs",
				inverted ? ",inv" : "",
				set_point, temperature, index, type_str.c_str(),
				get_curr_state(), max_state);
		ret = THD_SUCCESS;

		if (state == 0 && !releasing)
			pid.reset();

	} else if (pid_enable) {
		/* Cdev-level PID (enabled via enable_pid() / XML <PidControl> in
		 * <CoolingDevice> section).  Same Fix 1 + incremental logic as
		 * the trip-level PID branch above. */
		pid_ctrl.set_target_temp(target_temp);
		bool inverted = (get_min_state() > get_max_state());

		if (pid_ctrl.get_pid_mode() == PID_INCREMENTAL) {
			if (state == 0) {
				ret = get_min_state();
			} else {
				ret = pid_ctrl.pid_output(temperature, 0);
				if (inverted)
					ret = -ret;
				ret += get_curr_state(true);
			}
		} else if (state == 0) {
			/* As for a trip PID: restore min_state when cleared */
			ret = get_min_state();
		} else {
			int initial_val = get_curr_state(true) - get_min_state();
			if (inverted)
				initial_val = -initial_val;
			ret = pid_ctrl.pid_output(temperature, initial_val);
			if (inverted)
				ret = -ret;
			ret += get_min_state();
		}

		if (get_min_state() < get_max_state()) {
			if (ret > get_max_state())
				ret = get_max_state();
			if (ret < get_min_state())
				ret = get_min_state();
		} else {
			if (ret < get_max_state())
				ret = get_max_state();
			if (ret > get_min_state())
				ret = get_min_state();
		}

		ret = step_bound(ret);
		set_curr_state_raw(ret, state);
		thd_log_info("Set pid_cdev(%s%s): set_pt:%d temp:%d cdev:%d(%s) state:%d max:%d\n",
				pid_ctrl.get_pid_mode() == PID_INCREMENTAL ? "inc" : "abs",
				inverted ? ",inv" : "",
				set_point, temperature, index, type_str.c_str(),
				get_curr_state(), max_state);
		ret = THD_SUCCESS;

		/* Cleared: the next activation starts from new samples */
		if (state == 0)
			pid_ctrl.reset();
	} else {
		if (state)
			ret = thd_cdev_exponential_controller(set_point, target_temp,
					temperature, state, zone_id, _min_state, _max_state);
		else
			ret = thd_cdev_exponential_controller(set_point, target_temp,
					temperature, state, zone_id, 0, 0);

	}
	if (curr_state == get_max_state()) {
		control_end();
	}

	return ret;
}

zone_trip_limits_t *cthd_cdev::find_zone_trip_limit(int zone_id, int trip_id) {
	for (zone_trip_limits_t &limit : zone_trip_limits) {
		if (limit.zone == zone_id && limit.trip == trip_id)
			return &limit;
	}

	return nullptr;
}

/*
 * Arbitrate a gradual release PID state between the trips limiting this
 * device: the most limiting request applies.
 * The trip owning the limit (cut_only false) doesn't release past the
 * last state another PID trip above its set point asked for.
 * Another trip (cut_only true) records the state it asks for; it is
 * applied only if it limits more than the current state.
 * Return false when the state must not be changed.
 */
bool cthd_cdev::pid_arbitrate(int *state, int zone_id, int trip_id,
		bool cut_only) {
	zone_trip_limits_t *self = find_zone_trip_limit(zone_id, trip_id);

	if (cut_only) {
		if (self)
			self->request = *state;

		return cmp_current_state(*state) > 0;
	}

	for (const zone_trip_limits_t &limit : zone_trip_limits) {
		if (&limit == self || !limit.pid || !limit.hot || !limit.request)
			continue;

		bool more = (min_state > max_state) ? limit.request < *state
				: limit.request > *state;

		if (more) {
			thd_log_debug("PID limit [%d: %d] holds %d\n", limit.zone,
					limit.trip, limit.request);
			*state = limit.request;
		}
	}
	if (self)
		self->request = *state;

	return true;
}

/*
 * Bounds for a gradual release PID's change of state "delta" (already in
 * state direction, + = more cooling unless "inverted"):
 *
 * - Guard: while the temperature is above the set point, never release.
 *   The derivative term reacts to a falling temperature, which must not
 *   raise the limit while still too hot. Off with
 *   allow_raise_above_set_point.
 * - Backstop: at or above the trip temperature + backstop_offset (1 C by
 *   default), cool at least as hard
 *   as the default controller: the step doubled on each consecutive call.
 *   The PID's integral part is slow, this bounds the overshoot after a fast
 *   rise. Off with a backstop_offset of 0.
 */
long long cthd_cdev::pid_gradual_bound(long long delta, bool inverted, int trip_temp,
		int set_point, int temperature, cthd_pid &pid, const pid_param_t &param) {
	/* > 0: more cooling */
	long long cool = inverted ? -delta : delta;

	if (!param.allow_raise_above_set_point && temperature > set_point && cool < 0)
		cool = 0;

	if (param.backstop_offset && temperature >= (long long) trip_temp + param.backstop_offset) {
		/* The default controller's step: inc_val if set, else inc_dec_val */
		long long step = inc_val ? llabs(inc_val) : llabs(inc_dec_val);

		if (!step)
			step = 1;
		long long boost = step << pid.boost_pow;

		if (pid.boost_pow < 20)
			++pid.boost_pow;
		if (boost > INT_MAX / 2)
			boost = INT_MAX / 2;
		if (cool < boost)
			cool = boost;
	} else {
		pid.boost_pow = 0;
	}

	if (cool > INT_MAX / 2)
		cool = INT_MAX / 2;

	return inverted ? -cool : cool;
}

/*
 * Step control (see cthd_trip_point::step_control): each step trip keeps
 * its own request, the most restrictive one is applied. While another trip
 * controls this device through thd_cdev_set_state(), only limit further.
 */
int cthd_cdev::thd_cdev_set_step_request(int zone_id, int trip_id,
		int request, bool active) {
	bool found = false;

	for (auto it = step_requests.begin(); it != step_requests.end(); ++it) {
		if (it->zone == zone_id && it->trip == trip_id) {
			if (active)
				it->request = request;
			else
				step_requests.erase(it);
			found = true;
			break;
		}
	}
	if (!found && active)
		step_requests.push_back({zone_id, trip_id, request});

	bool inverted = (get_min_state() > get_max_state());
	int state = get_min_state();

	for (const step_request_t &r : step_requests) {
		if ((inverted && r.request < state) || (!inverted && r.request > state))
			state = r.request;
	}

	if (zone_trip_limits.size() && cmp_current_state(state) <= 0)
		return THD_SUCCESS;

	if (state == get_curr_state())
		return THD_SUCCESS;

	if (in_min_state())
		control_begin();

	set_curr_state_raw(state, state != get_min_state());
	curr_state = state;
	thd_log_info("Set step: zone:%d trip:%d request:%d cdev:%d(%s) state:%d\n",
			zone_id, trip_id, request, index, type_str.c_str(),
			get_curr_state());

	if (curr_state == get_max_state())
		control_end();

	return THD_SUCCESS;
}

/*
 * Not less limited than the most restrictive step request: other control
 * (the default controller, a PID, target states) can only limit further
 * while a step trip, e.g. a power limit carried over a target change,
 * holds the device.
 */
int cthd_cdev::step_bound(int state) {
	if (step_requests.empty())
		return state;

	bool inverted = (get_min_state() > get_max_state());
	int most = get_min_state();

	for (const step_request_t &r : step_requests) {
		if ((inverted && r.request < most) || (!inverted && r.request > most))
			most = r.request;
	}
	if ((inverted && state > most) || (!inverted && state < most))
		state = most;

	return state;
}

bool cthd_cdev::active_limit_source(int *zone_id, int *trip_id) {
	bool inverted = (get_min_state() > get_max_state());
	int best = get_min_state();
	bool found = false;

	for (const step_request_t &r : step_requests) {
		if ((inverted && r.request < best) || (!inverted && r.request > best)) {
			best = r.request;
			*zone_id = r.zone;
			*trip_id = r.trip;
			found = true;
		}
	}
	if (!found && zone_trip_limits.size()) {
		*zone_id = zone_trip_limits.back().zone;
		*trip_id = zone_trip_limits.back().trip;
		found = true;
	}

	return found;
}

int cthd_cdev::thd_cdev_set_min_state(int zone_id, int trip_id) {
	trend_increase = false;
	cthd_pid unused;
	thd_cdev_set_state(0, 0, 0, 0, 0, zone_id, trip_id, 1, min_state, nullptr,
			unused, true, 0, 0, 0);

	return THD_SUCCESS;
}
