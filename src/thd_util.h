/*
 * thd_util.h: Common utility functions
 *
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
 * Author Name Andrew Gaul <andrew@gaul.org>
 *
 */

#ifndef THD_UTIL_H_
#define THD_UTIL_H_

#include <string>
#include <cstring>
#include <strings.h>
#include <ctime>

// Replacement for C++20 std::string::starts_with
bool starts_with(const std::string& s, const char *prefix)__attribute__((unused));

size_t thd_cmp_len(const char *param1, const char *param2);
int thd_strcmp_n(const char *param1, const char *param2);
int thd_strcasecmp_n(const char *param1, const char *param2);

// Safe integer parsing with validation
// Returns 0 on success, -1 on error
int parse_int_value(const std::string &str, int *result, int min_val, int max_val);

// Safe unsigned long long parsing with validation
// Returns 0 on success, -1 on error
int parse_ullong_value(const std::string &str, unsigned long long *result,
		unsigned long long min_val, unsigned long long max_val);

// Safe double parsing with validation
// Returns 0 on success, -1 on error
int parse_double_value(const std::string &str, double *result, double min_val, double max_val);

bool is_valid_thermal_object_name(const std::string &name);
bool is_valid_finite_value(double value, double min_val, double max_val);

int open_validated_xml_file(const std::string &filename, bool require_root_owner = true);

// systemd-like lookup of a configuration file: the first of TDRUNDIR,
// TDCONFDIR, TDLOCALDATADIR and TDDATADIR (highest to lowest priority)
// that contains name. Returns the full path, or an empty string.
std::string thd_find_config_file(const std::string &name);

// Seconds for intervals, on the boot time clock: a wall clock step can't
// stretch or cut them, and time suspended counts. Never 0 after a good
// read, so 0 can mean "not yet"; 0 if it fails.
time_t thd_interval_sec();

#endif /* THD_UTIL_H_ */
