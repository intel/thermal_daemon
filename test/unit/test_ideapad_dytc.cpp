/*
 * test_ideapad_dytc.cpp: Standalone unit test for
 * ideapad_platform_profile_present()
 *
 * Build and run with:
 *   g++ -I src -o /tmp/test_ideapad_dytc \
 *       test/unit/test_ideapad_dytc.cpp src/thd_ideapad_dytc.cpp
 *   /tmp/test_ideapad_dytc
 *
 * Copyright (C) Intel Corporation. All rights reserved.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License version
 * 2 or later as published by the Free Software Foundation.
 */

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>

#include "thd_ideapad_dytc.h"

namespace {

int failures = 0;

void check(bool condition, const char *what)
{
	if (!condition) {
		std::cerr << "FAIL: " << what << "\n";
		++failures;
	} else {
		std::cout << "ok: " << what << "\n";
	}
}

void write_file(const std::string &path, const char *contents)
{
	std::ofstream out(path);
	out << contents;
}

void make_handler(const std::string &root, const char *handler,
	const char *name)
{
	std::string dir = root + "/" + handler;
	mkdir(dir.c_str(), 0755);
	write_file(dir + "/name", name);
}

} // namespace

int main()
{
	char root_template[] = "/tmp/thd_ideapad_test_XXXXXX";
	char *root = mkdtemp(root_template);
	if (!root) {
		std::cerr << "mkdtemp failed\n";
		return 1;
	}
	std::string base(root);

	check(!ideapad_platform_profile_present((base + "/missing").c_str()),
		"missing root is not a match");
	check(!ideapad_platform_profile_present(base.c_str()),
		"empty root is not a match");

	make_handler(base, "platform-profile-0", "lenovo-others\n");
	check(!ideapad_platform_profile_present(base.c_str()),
		"other handler names are not a match");

	// sysfs "name" files are newline-terminated; getline strips it.
	make_handler(base, "platform-profile-1", "ideapad-laptop\n");
	check(ideapad_platform_profile_present(base.c_str()),
		"ideapad-laptop handler is detected");

	std::string named = base + "/no-name-file";
	mkdir(named.c_str(), 0755);
	check(ideapad_platform_profile_present(base.c_str()),
		"handler without a name file does not break the scan");

	if (failures) {
		std::cerr << failures << " check(s) failed\n";
		return 1;
	}
	std::cout << "all checks passed\n";
	return 0;
}
