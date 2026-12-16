/*
 * cthd_cdev_rapl_restore.cpp: RAPL power limit restoration on exit
 *	using RAPL
 * Copyright (C) 2026 Intel Corporation. All rights reserved.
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

#include "thd_cdev_rapl.h"
#include "thermald.h"
#include <vector>
#include <mutex>
#include <cstdlib>

// Global registry of RAPL devices that need restoration on exit
namespace {
	struct rapl_restore_info {
		std::string sysfs_path;
		int constraint_index;
		unsigned long long power_limit;
		int time_window;
		int enable_status;
		int pl2_index;
		unsigned long long pl2_power_limit;
		int pl2_time_window;
		bool pl2_limit_modified;
		bool pl2_window_modified;
	};

	std::vector<rapl_restore_info> restore_registry;
	std::mutex registry_mutex;
	bool atexit_registered = false;

	// Called by atexit() - restores all RAPL power limits
	void restore_rapl_limits() {
		std::vector<rapl_restore_info> registry_copy;
		{
			std::lock_guard<std::mutex> lock(registry_mutex);
			registry_copy = restore_registry;
		}

		thd_log_info("Restoring %zu RAPL power limits on exit\n",
			registry_copy.size());

		for (const auto& info : registry_copy) {
			csys_fs sysfs(info.sysfs_path);

			// Restore PL1 power limit
			std::ostringstream power_limit_path;
			power_limit_path << "constraint_" << info.constraint_index << "_power_limit_uw";
			if (sysfs.exists(power_limit_path.str())) {
				sysfs.write(power_limit_path.str(), std::to_string(info.power_limit));
				thd_log_info("  Restored PL1=%llu uW for %s\n",
					info.power_limit, info.sysfs_path.c_str());
			}

			// Restore time window
			std::ostringstream time_window_path;
			time_window_path << "constraint_" << info.constraint_index << "_time_window_us";
			if (sysfs.exists(time_window_path.str())) {
				sysfs.write(time_window_path.str(), info.time_window);
				thd_log_info("  Restored PL1 time window=%d for %s\n",
					info.time_window, info.sysfs_path.c_str());
			}

			// Restore PL2 power limit and time window only if modified by thermald
			if (info.pl2_index >= 0) {
				if (info.pl2_limit_modified) {
					std::ostringstream pl2_limit_path;
					pl2_limit_path << "constraint_" << info.pl2_index << "_power_limit_uw";
					if (sysfs.exists(pl2_limit_path.str())
							&& sysfs.write(pl2_limit_path.str(),
								std::to_string(info.pl2_power_limit)) >= 0) {
						thd_log_info("  Restored PL2=%llu uW for %s\n",
							info.pl2_power_limit, info.sysfs_path.c_str());
					}
				}

				if (info.pl2_window_modified && info.pl2_time_window >= 0) {
					std::ostringstream pl2_window_path;
					pl2_window_path << "constraint_" << info.pl2_index << "_time_window_us";
					if (sysfs.exists(pl2_window_path.str())
							&& sysfs.write(pl2_window_path.str(),
								info.pl2_time_window) >= 0) {
						thd_log_info("  Restored PL2 time window=%d for %s\n",
							info.pl2_time_window, info.sysfs_path.c_str());
					}
				}
			}

			// Restore enable status
			if (sysfs.exists("enabled")) {
				sysfs.write("enabled", info.enable_status);
				thd_log_info("  Restored PL1 enabled=%d for %s\n",
					info.enable_status, info.sysfs_path.c_str());
			}
		}
	}
}

// Register a RAPL device for restoration on exit
void cthd_sysfs_cdev_rapl::register_for_restoration() {
	std::lock_guard<std::mutex> lock(registry_mutex);

	// Register atexit handler on first call
	if (!atexit_registered) {
		if (std::atexit(restore_rapl_limits) != 0) {
			thd_log_warn("Failed to register RAPL power limit restoration handler\n");
			return;
		}
		atexit_registered = true;
		thd_log_info("Registered RAPL power limit restoration handler\n");
	}

	const std::string sysfs_path = cdev_sysfs.get_base_path();
	for (const auto &existing : restore_registry) {
		if (existing.sysfs_path == sysfs_path
			&& existing.constraint_index == constraint_index) {
			return;
		}
	}

	std::ostringstream power_limit_path;
	power_limit_path << "constraint_" << constraint_index << "_power_limit_uw";

	unsigned long long power_limit = 0;
	const int read_power_ret = cdev_sysfs.read(power_limit_path.str(), &power_limit);
	const int time_window = rapl_read_time_window();
	const int enable_status = rapl_read_enable_status();
	if (read_power_ret <= 0 || time_window < 0 || enable_status < 0) {
		thd_log_warn(
			"Failed to read initial RAPL state for %s, skipping restoration registration\n",
			sysfs_path.c_str());
		return;
	}

	rapl_restore_info info;
	info.sysfs_path = sysfs_path;
	info.constraint_index = constraint_index;
	info.power_limit = power_limit;
	info.time_window = time_window;
	info.enable_status = enable_status;
	info.pl2_index = -1;
	info.pl2_power_limit = 0;
	info.pl2_time_window = -1;
	info.pl2_limit_modified = false;
	info.pl2_window_modified = false;

	if (pl2_index >= 0) {
		std::ostringstream pl2_limit_path;
		pl2_limit_path << "constraint_" << pl2_index << "_power_limit_uw";
		unsigned long long pl2_limit = 0;
		if (cdev_sysfs.read(pl2_limit_path.str(), &pl2_limit) > 0) {
			info.pl2_index = pl2_index;
			info.pl2_power_limit = pl2_limit;

			std::ostringstream pl2_window_path;
			pl2_window_path << "constraint_" << pl2_index << "_time_window_us";
			int pl2_window = 0;
			if (cdev_sysfs.read(pl2_window_path.str(), &pl2_window) > 0)
				info.pl2_time_window = pl2_window;
		}
	}

	restore_registry.push_back(info);

	thd_log_info("Registered RAPL %s: PL1=%llu uW, window=%d us, PL2=%llu uW, enable=%d\n",
		sysfs_path.c_str(), info.power_limit, info.time_window,
		info.pl2_power_limit, info.enable_status);
}

void cthd_sysfs_cdev_rapl::mark_pl2_modified(bool limit, bool window) {
	std::lock_guard<std::mutex> lock(registry_mutex);
	const std::string sysfs_path = cdev_sysfs.get_base_path();

	for (auto &info : restore_registry) {
		if (info.sysfs_path == sysfs_path
				&& info.constraint_index == constraint_index) {
			if (limit)
				info.pl2_limit_modified = true;
			if (window)
				info.pl2_window_modified = true;
			return;
		}
	}
}
