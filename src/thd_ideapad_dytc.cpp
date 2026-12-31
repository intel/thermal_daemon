/*
 * thd_ideapad_dytc.cpp: Detect the Lenovo ideapad-laptop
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

#include <dirent.h>
#include <fstream>
#include <string>

#include "thd_ideapad_dytc.h"

bool ideapad_platform_profile_present(const char *base_path)
{
	DIR *dir = opendir(base_path);
	if (!dir)
		return false;

	bool found = false;
	struct dirent *entry;
	while (!found && (entry = readdir(dir)) != nullptr) {
		if (entry->d_name[0] == '.')
			continue;
		std::ifstream name_f(std::string(base_path) + "/" +
			entry->d_name + "/name");
		std::string name;
		if (std::getline(name_f, name) && name == "ideapad-laptop")
			found = true;
	}
	closedir(dir);

	return found;
}
