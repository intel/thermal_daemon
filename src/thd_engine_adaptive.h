/*
 * cthd_engine_adaptive.cpp: Adaptive thermal engine
 *
 * Copyright (C) 2013 Intel Corporation. All rights reserved.
 * Copyright 2020 Google LLC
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
 * Author Name Matthew Garrett <mjg59@google.com>
 *
 */

#ifndef THD_ENGINE_ADAPTIVE_H_
#define THD_ENGINE_ADAPTIVE_H_

#ifndef ANDROID
#include <libevdev/libevdev.h>
#include <upower.h>
#endif

#include <set>

#include "thd_engine_default.h"
#include "thd_cpu_default_binding.h"
#include "thd_adaptive_types.h"


#include "thd_itmt_pid_config.h"

/* A power limit held over a change of the adaptive target */
typedef struct {
	cthd_cdev *cdev;
	int zone_index;
	int sensor_id;
	int hold_temp;		/* millicelsius: held at or above */
	int request;		/* device state */
	int step;		/* release per sampling period: step * unlimit_coeff */
	int unlimit_coeff;
	int sampling_period;	/* 0.1 s */
} power_limit_carry_t;

class cthd_engine_adaptive: public cthd_engine_default {
	cthd_itmt_pid_config itmt_pid_config;
	std::vector<power_limit_carry_t> carries;
	int carry_trip_index = 1000;

	void carry_capture();
	void carry_apply();

protected:
	int policy_active;
	int fallback_id;
	std::string int3400_path;
	int passive_def_only;
	int passive_def_processed;
	int power_slider;
	int int3400_installed;
	static const int ZONE_SOURCE_NONE = -3;
	static const int ZONE_SOURCE_DEFAULT = -2;
	static const int ZONE_SOURCE_TOP = -1;
	int zone_source_policy = ZONE_SOURCE_NONE;
	uint64_t zone_source_target = 0;
	bool notify_platform_active = false;
	unsigned int notify_platform_arg = 0;
	device_set_t devices_at_init;
	int current_matched_target;

	unsigned int get_keep_alive_imok_arg() override {
		return notify_platform_active ? notify_platform_arg : 1U;
	}

	int set_itmt_target(struct adaptive_target &target);
	int install_passive(struct psv *psv);
	int install_psvt(struct psvt *psvt);
	void add_zone_devices(const std::string& zone, device_set_t& devices,
			int depth = 0);
	void await_entry(const std::string& zone, const std::string& cdev);
	static void read_awaited_entries();
	int install_itmt(struct itmt_entry *itmt_entry);
	void psvt_consolidate();
	void set_trip(const std::string& device, const std::string& argument);
	void set_int3400_target(struct adaptive_target &target);
	void set_notify_platform(struct adaptive_target &target);
	void execute_target(struct adaptive_target &target);
	bool has_active_sub_policies() const;
	bool any_sub_policy_matched();
	bool is_zone_target(const struct adaptive_target &target) const;
	bool policy_has_zone_target(
			const std::vector<struct adaptive_target> &targets,
			uint64_t target_id, bool require_table);
	void install_passive_default();
	int install_virtual_sensor(const struct vsensor &vs,
			const std::vector<struct vspt_entry> &vspts);
	std::set<std::string> virt_sensor_names;
	int set_int3400_base_path();

public:
	 static const int itmt_hyst = 2000;
#ifndef ANDROID
	cthd_engine_adaptive() :
			cthd_engine_default("63BE270F-1C11-48FD-A6F7-3AF253FF3E2D"), policy_active(
					0), fallback_id(-1), int3400_path(""), passive_def_only(
					0), passive_def_processed(0), power_slider(75),
					int3400_installed(0), current_matched_target(-1) {
	}
#else
	cthd_engine_adaptive() :
			cthd_engine_default("63BE270F-1C11-48FD-A6F7-3AF253FF3E2D"), policy_active(
					0), fallback_id(-1), passive_def_only(
					0), passive_def_processed(0) {
	}
#endif

	~cthd_engine_adaptive() override {
	}
	ppcc_t* get_ppcc_param(const std::string& name) override {
		return gddv.get_ppcc_param(name);
	}

	int search_idsp(const std::string& name) override
	{
		return gddv.search_idsp(name);
	}

	int set_oem_condition(int index, int value) override
	{
		return gddv.set_oem_override(index, value);
	}

	int clear_oem_conditions() override
	{
		gddv.clear_oem_overrides();
		return THD_SUCCESS;
	}

	int thd_engine_init(bool ignore_cpuid_check, bool adaptive) override;
	int thd_engine_start() override;
	void update_engine_state() override;
	void update_power_slider();
};

int thd_engine_create_adaptive_engine(bool ignore_cpuid_check, bool test_mode);
#endif /* THD_ENGINE_ADAPTIVE_H_ */
