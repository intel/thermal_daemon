/*
 * thd_sys_fs.cpp: sysfs class implementation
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

#include "thd_sys_fs.h"
#include "thd_common.h"
#include "thd_util.h"
#include <stdlib.h>
#include <errno.h>
#include <limits.h>
#include <vector>

namespace {
int open_validated_sysfs_write_fd(const std::string &path) {
	char resolved_path[PATH_MAX];

	if (realpath(path.c_str(), resolved_path) == nullptr)
		return -errno;

	if (!starts_with(resolved_path, "/sys/"))
		return -EPERM;

	int fd = ::open(resolved_path, O_WRONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return -errno;

	return fd;
}
}

csys_fs::~csys_fs() {
	for (auto &entry : fd_cache)
		close(entry.second);
}


int csys_fs::get_cached_fd(const std::string &full_path) {
	auto it = fd_cache.find(full_path);
	if (it != fd_cache.end())
		return it->second;

	int fd = ::open(full_path.c_str(), O_RDONLY | O_NOFOLLOW);
	if (fd >= 0)
		fd_cache[full_path] = fd;
	return fd;
}

int csys_fs::check_non_symbolic_path(const std::string& path)
{
	struct stat stat;

	if (lstat(path.c_str(), &stat) == -1) {
		return -errno;
	}

	if (S_ISLNK(stat.st_mode))
		return THD_ERROR;

	return THD_SUCCESS;
}

int csys_fs::write(const std::string &path, const std::string &buf) {
	std::string p = base_path + path;
	int fd = open_validated_sysfs_write_fd(p);
	if (fd < 0) {
		thd_log_info("sysfs write failed %s\n", path.c_str());
		return fd;
	}
	int ret = ::write(fd, buf.c_str(), buf.size());
	if (ret < 0) {
		ret = -errno;
		thd_log_info("sysfs write failed %s\n", path.c_str());
	}
	close(fd);

	return ret;
}

int csys_fs::write(const std::string &path, unsigned int position, unsigned
long long data) {
	std::string p = base_path + path;
	int fd = open_validated_sysfs_write_fd(p);
	if (fd < 0) {
		thd_log_info("sysfs write failed %s\n", path.c_str());
		return fd;
	}
	if (::lseek(fd, position, SEEK_CUR) == -1) {
		thd_log_info("sysfs write failed %s\n", path.c_str());
		close(fd);
		return -errno;
	}
	int ret = ::write(fd, &data, sizeof(data));
	if (ret < 0)
		thd_log_info("sysfs write failed %s\n", path.c_str());
	close(fd);

	return ret;
}

int csys_fs::write(const std::string &path, unsigned int data) {
	std::ostringstream os;
	os << data;
	return csys_fs::write(path, os.str());
}

int csys_fs::read(const std::string &path, char *buf, int len) {
	if (!buf)
		return -EINVAL;

	std::string p = base_path + path;
	int fd = get_cached_fd(p);
	size_t curr_len = len;
	off_t offset = 0;
	if (fd < 0) {
		thd_log_info("sysfs read failed %s\n", p.c_str());
		return -errno;
	}
	while (curr_len > 0) {
		ssize_t ret = ::pread(fd, buf, curr_len, offset);
		if (ret <= 0 || ret > len || ret >= INT_MAX) {
			thd_log_info("sysfs read failed %s\n", p.c_str());
			return -1;
		}
		buf += (int) ret;
		offset += ret;
		curr_len -= ret;
	}

	return len;
}

int csys_fs::read(const std::string &path, unsigned int position, char *buf,
		int len) {
	std::string p = base_path + path;
	int fd = get_cached_fd(p);
	if (fd < 0) {
		thd_log_info("sysfs read failed %s\n", p.c_str());
		return -errno;
	}
	int ret = ::pread(fd, buf, len, position);
	if (ret < 0)
		thd_log_info("sysfs read failed %s\n", p.c_str());

	return ret;
}

int csys_fs::read(const std::string &path, int *ptr_val) {
	std::string p = base_path + path;
	char str[16];

	int fd = get_cached_fd(p);
	if (fd < 0) {
		thd_log_info("sysfs open failed %s\n", p.c_str());
		return -errno;
	}
	int ret = ::pread(fd, str, sizeof(str) - 1, 0);
	if (ret > 0) {
		str[ret] = '\0';

		if (parse_int_value(std::string(str), ptr_val, INT_MIN, INT_MAX) != 0) {
			thd_log_error("sysfs parse failed for path: %s\n", p.c_str());
			return -EINVAL;
		}
	} else
		thd_log_info("sysfs read failed %s\n", p.c_str());

	return ret;
}

int csys_fs::read(const std::string &path, unsigned long *ptr_val) {
	std::string p = base_path + path;
	char str[32];

	int fd = get_cached_fd(p);
	if (fd < 0) {
		thd_log_info("sysfs read failed %s\n", p.c_str());
		return -errno;
	}
	int ret = ::pread(fd, str, sizeof(str) - 1, 0);
	if (ret > 0) {
		str[ret] = '\0';
		*ptr_val = atol(str);
	} else
		thd_log_info("sysfs read failed %s\n", p.c_str());

	return ret;
}

int csys_fs::read(const std::string &path, unsigned long long *ptr_val) {
	if (!ptr_val)
		return -EINVAL;

	std::string p = base_path + path;
	char str[64];

	int fd = get_cached_fd(p);
	if (fd < 0) {
		int err = -errno;
		thd_log_info("sysfs read failed %s\n", p.c_str());
		return err;
	}
	ssize_t ret = ::pread(fd, str, sizeof(str) - 1, 0);
	if (ret < 0) {
		int err = -errno;
		thd_log_info("sysfs read failed %s\n", p.c_str());
		return err;
	}
	if (ret == 0) {
		thd_log_error("sysfs parse failed for path: %s\n", p.c_str());
		return -EINVAL;
	}
	if (ret >= static_cast<ssize_t>(sizeof(str) - 1)) {
		thd_log_error("sysfs value too long for path: %s\n", p.c_str());
		return -EINVAL;
	}
	str[ret] = '\0';

	if (parse_ullong_value(std::string(str, static_cast<size_t>(ret)),
			ptr_val, 0, ULLONG_MAX) != 0) {
		thd_log_error("sysfs parse failed for path: %s\n", p.c_str());
		return -EINVAL;
	}

	return static_cast<int>(ret);
}

int csys_fs::read(const std::string &path, std::string &buf) {
	std::string p = base_path + path;
	int ret = 0;

#ifndef ANDROID
	try {
#endif
		int ret = check_non_symbolic_path(p);
		if (ret == THD_ERROR) {
			thd_log_info("sysfs read failed [path is symbolic link] %s\n", p.c_str());
			return -EINVAL;
		}

		std::ifstream f(p.c_str(), std::fstream::in);
		if (f.fail()) {
			thd_log_info("sysfs read failed %s\n", p.c_str());
			return -EINVAL;
		}
		f >> buf;
		if (f.bad()) {
			f.close();
			thd_log_info("sysfs read failed %s\n", p.c_str());
			return -EIO;
		}
		f.close();
#ifndef ANDROID
	} catch (...) {
		thd_log_info("csys_fs::read exception %s\n", p.c_str());

		ret = -EIO;
	}
#endif
	return ret;
}

bool csys_fs::exists(const std::string &path) {
	struct stat s;

	return (bool) (stat((base_path + path).c_str(), &s) == 0);
}

size_t csys_fs::size(const std::string &path) {
	struct stat s;

	if (stat((base_path + path).c_str(), &s) == 0)
		return s.st_size;

	return 0;
}

int csys_fs::create(int flags, mode_t mode) {
	mode_t _mode = mode | O_NOFOLLOW;

	thd_log_debug("create :%s\n", base_path.c_str());

	if (base_path.empty() || base_path.front() != '/') {
		thd_log_debug("Invalid base_path:%s\n", base_path.c_str());
		return -1;
	}

	std::istringstream path(base_path.c_str());
	std::vector < std::string > tokens;
	std::string token;

	while (std::getline(path, token, '/')) {
		tokens.push_back(token);
	}

	std::ostringstream _path;

	for (const auto &word : tokens) {
		if (word.empty())
			continue;
		_path << "/" << word;
		int ret = check_non_symbolic_path(_path.str());
		if (ret == THD_ERROR) {
			thd_log_info("path :%s is symbolic link\n", _path.str().c_str());
			return -1;
		}
	}

	int fd = ::open(base_path.c_str(), flags, _mode);
	if (fd < 0) {
		thd_log_info("sysfs create failed %s\n", base_path.c_str());
		return -errno;
	}
	close(fd);
	return 0;
}

bool csys_fs::exists() {
	return csys_fs::exists("");
}

mode_t csys_fs::get_mode(const std::string &path) {
	struct stat s;

	if (stat((base_path + path).c_str(), &s) == 0)
		return s.st_mode;
	else
		return 0;
}

int csys_fs::read_symbolic_link_value(const std::string &path, char *buf,
		int len) {
	std::string p = base_path + path;
	int ret = ::readlink(p.c_str(), buf, len);
	if (ret < 0) {
		*buf = '\0';
		thd_log_info("read_symbolic_link %s\n", path.c_str());
		return -errno;
	}
	buf[ret] = '\0';
	return 0;
}
