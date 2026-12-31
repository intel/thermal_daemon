/*
 * thd_ideapad_dytc.h: Detect the Lenovo ideapad-laptop
 * platform-profile handler (DYTC) under a sysfs platform-profile root
 * Copyright (C) Intel Corporation. All rights reserved.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License version
 * 2 or later as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
 * 02110-1301, USA.
 */

#ifndef THD_IDEAPAD_DYTC_H_
#define THD_IDEAPAD_DYTC_H_

/*
 * Return true when any handler under base_path (the live sysfs root is
 * "/sys/class/platform-profile") reports the name "ideapad-laptop" in
 * its "name" file. A missing or unreadable root returns false. Taking
 * the root as a parameter keeps the scan testable with fixture trees.
 */
bool ideapad_platform_profile_present(const char *base_path);

#endif /* THD_IDEAPAD_DYTC_H_ */
