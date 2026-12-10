/*
 * rapl_cdev: unit checks for parse_ullong_value(), csys_fs::read(ullong*),
 * and cthd_sysfs_cdev_rapl > INT_MAX PL1 handling and restoration.
 *
 *   rapl_cdev <dir> parse-ullong|high-boot-pl1|normal-boot-pl1|dynamic-fallback|dptf-ppcc
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */

#include "thd_cdev_rapl.h"
#include "thd_engine_default.h"
#include "thd_rapl_power_meter.h"
#include "thd_util.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <unistd.h>
#include <vector>

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "line %d: %s failed\n", __LINE__, #cond); \
		write_log_ptr = nullptr; \
		mock_ppcc_dir = nullptr; \
		exit(1); \
	} \
} while (0)

/* POD/pointer globals only: atexit(restore_rapl_limits) runs after main(). */
static char test_root[PATH_MAX];
static size_t test_root_len;
static std::vector<std::string> *write_log_ptr;
static const char *mock_ppcc_dir;
static unsigned int mock_power_uw;

static constexpr const char *ppcc_sysfs_path =
	"/sys/bus/pci/devices/0000:00:04.0/power_limits/";

extern "C" int __wrap__ZN7csys_fs5writeERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEES7_(
		csys_fs *fs, const std::string &path, const std::string &buf) {
	std::string full = fs->get_base_path() + path;
	if (!test_root_len || std::strncmp(full.c_str(), test_root, test_root_len) != 0)
		return -EPERM;
	std::ofstream out(full, std::ios::trunc);
	if (!out || !(out << buf).flush())
		return -EIO;
	if (write_log_ptr)
		write_log_ptr->push_back(path + "=" + buf);
	return buf.empty() ? 1 : static_cast<int>(buf.size());
}

extern "C" int __wrap__ZN7csys_fs5writeERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEEj(
		csys_fs *fs, const std::string &path, unsigned int data) {
	return __wrap__ZN7csys_fs5writeERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEES7_(
			fs, path, std::to_string(data));
}

extern "C" bool __real__ZN7csys_fs6existsERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE(
		csys_fs *fs, const std::string &path);

extern "C" bool __wrap__ZN7csys_fs6existsERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE(
		csys_fs *fs, const std::string &path) {
	if (mock_ppcc_dir) {
		if (path == ppcc_sysfs_path)
			return true;
		if (fs->get_base_path() == ppcc_sysfs_path)
			fs->update_path(mock_ppcc_dir);
	}
	return __real__ZN7csys_fs6existsERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE(
			fs, path);
}

extern "C" unsigned int __wrap__ZN21cthd_rapl_power_meter21rapl_action_get_powerE11domain_type(
		cthd_rapl_power_meter *, domain_type) {
	return mock_power_uw;
}

class test_cdev_rapl : public cthd_sysfs_cdev_rapl {
	bool use_real_ppcc;

protected:
	bool read_ppcc_power_limits() override {
		return use_real_ppcc ? cthd_sysfs_cdev_rapl::read_ppcc_power_limits() : false;
	}

public:
	test_cdev_rapl(unsigned int idx, int pkg, const std::string &path,
			bool real_ppcc = false)
		: cthd_sysfs_cdev_rapl(idx, pkg, path), use_real_ppcc(real_ppcc) {}
	unsigned long long saved_pl1() const { return power_on_constraint_0_pwr; }
	bool dynamic_phy_max() const { return dynamic_phy_max_enable; }
};

static bool has_write(const std::vector<std::string> &w, const char *entry) {
	return std::find(w.begin(), w.end(), entry) != w.end();
}

static void write_file(const std::string &path, const std::string &data) {
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	CHECK(out.is_open() && out.write(data.data(), static_cast<std::streamsize>(data.size())));
}

static unsigned long long read_ullong(const std::string &dir, const std::string &name) {
	csys_fs fs(dir);
	unsigned long long val = 0;
	CHECK(fs.read(name, &val) > 0);
	return val;
}

static void poll_exp(test_cdev_rapl &cdev, cthd_pid &pid,
		std::vector<std::string> &writes, int temp, int active) {
	writes.clear();
	CHECK(cdev.thd_cdev_set_state(92500, 92500, temp, 0, active, 0, 0,
			0, 0, nullptr, pid, false, 0, 0, 0) == THD_SUCCESS);
}

static void send_target(test_cdev_rapl &cdev, std::vector<std::string> &writes,
		const char *code, const char *arg) {
	struct adaptive_target t = {};
	t.code = code;
	t.argument = arg;
	writes.clear();
	cdev.set_adaptive_target(t);
}

static void check_parse_ullong(const std::string &dir) {
	unsigned long long val = 0;
	const struct { const char *s; unsigned long long expect; } ok[] = {
		{ "0", 0ULL }, { "4090000000\n", 4090000000ULL },
		{ "+4090000000", 4090000000ULL }, { "4095875000", 4095875000ULL },
		{ "32767875000", 32767875000ULL },
		{ " \t\v4090000000 \v\f\r\n", 4090000000ULL },
	};
	for (const auto &c : ok)
		CHECK(parse_ullong_value(c.s, &val, 0, ULLONG_MAX) == 0 && val == c.expect);
	CHECK(parse_ullong_value(std::to_string(ULLONG_MAX), &val, 0, ULLONG_MAX) == 0
			&& val == ULLONG_MAX);
	CHECK(parse_ullong_value("100", &val, 100, 200) == 0 && val == 100);
	CHECK(parse_ullong_value("200", &val, 100, 200) == 0 && val == 200);
	CHECK(parse_ullong_value("99", &val, 100, 200) == -1
			&& parse_ullong_value("201", &val, 100, 200) == -1
			&& parse_ullong_value("150", &val, 200, 100) == -1
			&& parse_ullong_value("0", nullptr, 0, ULLONG_MAX) == -1);
	val = 777ULL;
	for (const char *bad : { "", "   \t\n", "+", "+ 1", "-1", "-0", "\v-1", "\f-1",
			"0x10", "4090000000abc", "18446744073709551616" })
		CHECK(parse_ullong_value(bad, &val, 0, ULLONG_MAX) == -1 && val == 777ULL);
	CHECK(parse_ullong_value(std::string("4090\0abc", 8), &val, 0, ULLONG_MAX) == -1
			&& parse_ullong_value(std::string("123\0", 4), &val, 0, ULLONG_MAX) == -1);

	csys_fs fs(dir);
	write_file(dir + "ok_4090w", "4090000000\n");
	write_file(dir + "ok_32kw", "32767875000\n");
	write_file(dir + "ok_max", std::to_string(ULLONG_MAX) + "\n");
	write_file(dir + "len62", std::string(61, ' ') + "1");
	CHECK(fs.read("ok_4090w", &val) > 0 && val == 4090000000ULL);
	CHECK(fs.read("ok_32kw", &val) > 0 && val == 32767875000ULL);
	CHECK(fs.read("ok_max", &val) > 0 && val == ULLONG_MAX);
	CHECK(fs.read("len62", &val) == 62 && val == 1ULL);

	const struct { const char *name; std::string data; } bad_files[] = {
		{ "empty", "" }, { "neg", "-1\n" }, { "junk", "4090000000abc\n" },
		{ "ovf", "18446744073709551616\n" }, { "nul", std::string("123\0" "456", 7) },
		{ "len63", std::string(62, ' ') + "1" }, { "long", std::string(64, '1') },
	};
	for (const auto &f : bad_files) {
		write_file(dir + f.name, f.data);
		val = 888ULL;
		CHECK(fs.read(f.name, &val) == -EINVAL && val == 888ULL);
	}
	CHECK(::symlink((dir + "ok_4090w").c_str(), (dir + "sym_pl1").c_str()) == 0);
	val = 888ULL;
	CHECK(fs.read("sym_pl1", &val) == -ELOOP && val == 888ULL);
	CHECK(fs.read("missing_file", &val) == -ENOENT && val == 888ULL);
	CHECK(fs.read("ok_4090w", static_cast<unsigned long long *>(nullptr)) == -EINVAL);
}

static void check_high_boot_pl1(const std::string &dir, std::vector<std::string> &writes) {
	std::string domain;
	CHECK(csys_fs(dir).read("name", domain) == 0);
	bool is_pkg0 = (domain == "package-0");

	test_cdev_rapl cdev(0, 0, dir);
	cthd_pid pid;
	writes.clear();
	CHECK(cdev.update() == THD_SUCCESS && writes.empty());
	CHECK(cdev.get_min_state() == 95000000 && cdev.get_max_state() == 47500000);
	CHECK(cdev.get_curr_state() == 95000000 && cdev.get_phy_max_state() == 95000000);
	CHECK(cdev.in_min_state() && !cdev.in_max_state() && cdev.saved_pl1() == 4090000000ULL
			&& cdev.dynamic_phy_max() == is_pkg0);
	CHECK(read_ullong(dir, "constraint_0_power_limit_uw") == 4090000000ULL);

	/* 2-step exponential throttle + multi-step linear release without premature restore */
	cdev.set_debounce_interval(-1);
	mock_power_uw = 150000000;
	poll_exp(cdev, pid, writes, 95000, 1);
	CHECK(has_write(writes, "constraint_0_time_window_us=1000000"));
	CHECK(has_write(writes, "constraint_0_power_limit_uw=90250000"));
	CHECK(cdev.get_curr_state() == 90250000 && !cdev.in_min_state());

	poll_exp(cdev, pid, writes, 95000, 1);
	CHECK(!has_write(writes, "constraint_0_time_window_us=1000000"));
	CHECK(has_write(writes, "constraint_0_power_limit_uw=80750000"));
	CHECK(cdev.get_curr_state() == 80750000 && !cdev.in_min_state());

	for (int expect : { 85500000, 90250000 }) {
		poll_exp(cdev, pid, writes, 85000, 0);
		CHECK(has_write(writes, ("constraint_0_power_limit_uw=" + std::to_string(expect)).c_str()));
		CHECK(!has_write(writes, "constraint_0_power_limit_uw=4090000000")
				&& !has_write(writes, "constraint_0_time_window_us=7995392")
				&& !has_write(writes, "enabled=0"));
		CHECK(cdev.get_curr_state() == expect && !cdev.in_min_state()
				&& read_ullong(dir, "constraint_0_power_limit_uw")
					== static_cast<unsigned long long>(expect));
	}

	poll_exp(cdev, pid, writes, 85000, 0);
	CHECK(has_write(writes, "constraint_0_time_window_us=7995392"));
	CHECK(has_write(writes, "constraint_0_power_limit_uw=4090000000"));
	CHECK(!has_write(writes, "constraint_0_power_limit_uw=95000000") && !has_write(writes, "enabled=0"));
	CHECK(cdev.get_curr_state() == 95000000 && cdev.in_min_state());
	CHECK(read_ullong(dir, "constraint_0_power_limit_uw") == 4090000000ULL
			&& read_ullong(dir, "enabled") == 1ULL);

	/* get_curr_state(true): live power capped at min_state on package-0 only */
	auto state_at = [&](unsigned int pwr) { mock_power_uw = pwr; return cdev.get_curr_state(true); };
	if (!is_pkg0) {
		CHECK(state_at(60000000) == 95000000 && state_at(150000000) == 95000000);
		return;
	}
	CHECK(state_at(0) == 95000000 && state_at(150000000) == 95000000);
	CHECK(state_at(60000000) == 60000000 && state_at(3000000000U) == 95000000);

	/* PID_INCREMENTAL with 150 W live power on 95 W TDP must throttle < 95 W */
	cthd_pid inc_pid;
	pid_param_t pp = {};
	pp.valid = 1;
	pp.kp = 1000.0;
	pp.mode = PID_INCREMENTAL;
	inc_pid.set_pid_param(pp.kp, 0.0, 0.0);
	inc_pid.set_pid_mode(pp.mode);
	mock_power_uw = 150000000;
	writes.clear();
	CHECK(cdev.thd_cdev_set_state(92500, 92500, 95000, 0, 1, 0, 0,
			0, 0, &pp, inc_pid, false, 0, 0, 0) == THD_SUCCESS);
	CHECK(cdev.get_curr_state() == 92500000
			&& has_write(writes, "constraint_0_power_limit_uw=92500000")
			&& !has_write(writes, "constraint_0_power_limit_uw=4090000000"));
	writes.clear();
	CHECK(cdev.thd_cdev_set_state(92500, 92500, 85000, 0, 0, 0, 0,
			0, 0, &pp, inc_pid, false, 0, 0, 0) == THD_SUCCESS);
	CHECK(cdev.get_curr_state() == 95000000
			&& has_write(writes, "constraint_0_power_limit_uw=4090000000"));

	write_file(dir + "constraint_0_power_limit_uw", "60000000\n");
	CHECK(state_at(150000000) == 60000000);

	/* > LLONG_MAX reads as THD_ERROR; PL1MAX must not throttle to max_state */
	write_file(dir + "constraint_0_power_limit_uw", "9223372036854775808\n");
	CHECK(state_at(0) == 95000000);
	send_target(cdev, writes, "PL1MAX", "95000");
	CHECK(writes.empty() && cdev.get_curr_state() == 95000000);

	/* PL1MAX rejects negative/overflowing values and clears boot PL1 on valid ceiling */
	write_file(dir + "constraint_0_power_limit_uw", "4090000000\n");
	test_cdev_rapl c2(0, 0, dir);
	writes.clear();
	CHECK(c2.update() == THD_SUCCESS && c2.saved_pl1() == 4090000000ULL);
	c2.set_debounce_interval(-1);
	for (const char *bad : { "-1", "3000000" }) {
		send_target(c2, writes, "PL1MAX", bad);
		CHECK(writes.empty() && c2.saved_pl1() == 4090000000ULL
				&& c2.get_min_state() == 95000000);
	}
	send_target(c2, writes, "PL1MAX", "65000");
	CHECK(c2.saved_pl1() == 0ULL && c2.get_min_state() == 65000000
			&& read_ullong(dir, "constraint_0_power_limit_uw") == 65000000ULL);
	poll_exp(c2, pid, writes, 95000, 1);
	CHECK(has_write(writes, "constraint_0_power_limit_uw=60250000"));
	poll_exp(c2, pid, writes, 85000, 0);
	CHECK(has_write(writes, "constraint_0_power_limit_uw=65000000")
			&& !has_write(writes, "constraint_0_power_limit_uw=4090000000"));

	/* Non-throttling PL1MAX raise writes raised ceiling to sysfs */
	send_target(c2, writes, "PL1MAX", "200000");
	CHECK(c2.get_min_state() == 200000000 && c2.get_curr_state() == 200000000
			&& has_write(writes, "constraint_0_power_limit_uw=200000000")
			&& read_ullong(dir, "constraint_0_power_limit_uw") == 200000000ULL);

	/* PL1PowerLimit / PL2PowerLimit reject negative values and accept > 2147 W */
	send_target(c2, writes, "PL1PowerLimit", "-1");
	CHECK(writes.empty());
	send_target(c2, writes, "PL2PowerLimit", "-1");
	CHECK(writes.empty());
	send_target(c2, writes, "PL1PowerLimit", "4095000");
	CHECK(has_write(writes, "constraint_0_power_limit_uw=4095000000")
			&& read_ullong(dir, "constraint_0_power_limit_uw") == 4095000000ULL);
	send_target(c2, writes, "PL2PowerLimit", "4095000");
	CHECK(has_write(writes, "constraint_1_power_limit_uw=4095000000")
			&& read_ullong(dir, "constraint_1_power_limit_uw") == 4095000000ULL);
	send_target(c2, writes, "PL1PowerLimit", "45000");
	CHECK(has_write(writes, "constraint_0_power_limit_uw=45000000"));
	send_target(c2, writes, "PL2PowerLimit", "125000");
	CHECK(has_write(writes, "constraint_1_power_limit_uw=125000000"));
}

static void check_normal_boot_pl1(const std::string &dir, std::vector<std::string> &writes) {
	test_cdev_rapl cdev(0, 0, dir);
	cthd_pid pid;
	writes.clear();
	CHECK(cdev.update() == THD_SUCCESS && writes.empty());
	CHECK(cdev.get_min_state() == 150000000 && cdev.get_max_state() == 75000000);
	CHECK(cdev.get_curr_state() == 150000000 && cdev.get_phy_max_state() == 150000000);
	CHECK(cdev.saved_pl1() == 0ULL && !cdev.dynamic_phy_max());

	cdev.set_debounce_interval(-1);
	poll_exp(cdev, pid, writes, 95000, 1);
	CHECK(has_write(writes, "constraint_0_power_limit_uw=142500000")
			&& cdev.get_curr_state() == 142500000);
	poll_exp(cdev, pid, writes, 85000, 0);
	CHECK(has_write(writes, "constraint_0_power_limit_uw=150000000")
			&& has_write(writes, "constraint_0_time_window_us=7995392")
			&& cdev.get_curr_state() == 150000000 && cdev.in_min_state());
}

static void check_dynamic_fallback(const std::string &dir, std::vector<std::string> &writes) {
	bool boot_enabled = read_ullong(dir, "enabled") != 0;

	test_cdev_rapl cdev(0, 0, dir);
	cthd_pid pid;
	writes.clear();
	CHECK(cdev.update() == THD_SUCCESS && writes.empty());
	CHECK(cdev.get_min_state() == cthd_sysfs_cdev_rapl::rapl_max_sane_phy_max);
	CHECK(cdev.get_max_state() == 0 && cdev.saved_pl1() == 4090000000ULL);
	CHECK(cdev.get_curr_state() == cthd_sysfs_cdev_rapl::rapl_max_sane_phy_max);

	/* Controller throttles from live 150 W, steps up without premature restore, then restores 4090 W */
	cdev.set_debounce_interval(-1);
	mock_power_uw = 150000000;
	poll_exp(cdev, pid, writes, 95000, 1);
	CHECK(has_write(writes, "constraint_0_time_window_us=1000000"));
	CHECK(has_write(writes, "constraint_0_power_limit_uw=149500000"));
	CHECK(has_write(writes, "enabled=1") == !boot_enabled);
	CHECK(cdev.get_curr_state() == 149500000 && read_ullong(dir, "enabled") == 1ULL);

	poll_exp(cdev, pid, writes, 85000, 0);
	CHECK(has_write(writes, "constraint_0_power_limit_uw=150000000"));
	CHECK(!has_write(writes, "constraint_0_power_limit_uw=4090000000")
			&& !has_write(writes, "constraint_0_time_window_us=7995392")
			&& !has_write(writes, "enabled=0"));
	CHECK(cdev.get_curr_state() == 150000000 && !cdev.in_min_state()
			&& read_ullong(dir, "enabled") == 1ULL);

	cdev.set_down_adjust_control(true);
	poll_exp(cdev, pid, writes, 85000, 0);
	CHECK(has_write(writes, "constraint_0_power_limit_uw=4090000000"));
	CHECK(has_write(writes, "constraint_0_time_window_us=7995392"));
	CHECK(has_write(writes, "enabled=0") == !boot_enabled);
	CHECK(cdev.get_curr_state() == cthd_sysfs_cdev_rapl::rapl_max_sane_phy_max && cdev.in_min_state());
	CHECK(read_ullong(dir, "constraint_0_power_limit_uw") == 4090000000ULL
			&& read_ullong(dir, "enabled") == (boot_enabled ? 1ULL : 0ULL));
}

static void check_dptf_ppcc(const std::string &dir, std::vector<std::string> &writes) {
	unsigned long long max_pwr = read_ullong(dir, "constraint_0_max_power_uw");
	std::string ppcc_dir = dir + "ppcc/";
	mock_ppcc_dir = ppcc_dir.c_str();

	test_cdev_rapl cdev(0, 0, dir, true);
	writes.clear();
	CHECK(cdev.update() == THD_SUCCESS);
	mock_ppcc_dir = nullptr;

	if (max_pwr > static_cast<unsigned long long>(cthd_sysfs_cdev_rapl::rapl_max_sane_phy_max)) {
		CHECK(cdev.get_min_state() == 45000000 && cdev.get_max_state() == 15000000);
		CHECK(has_write(writes, "constraint_0_power_limit_uw=45000000"));
		CHECK(has_write(writes, "enabled=1"));
	} else {
		CHECK(cdev.get_min_state() == 95000000 && cdev.get_max_state() == 47500000);
		CHECK(cdev.saved_pl1() == 4090000000ULL && writes.empty());
	}
}

int main(int argc, char **argv) {
	if (argc != 3)
		return 2;
	std::string dir(argv[1]);
	if (dir.empty() || dir.back() != '/')
		dir.push_back('/');
	CHECK(dir.size() < sizeof(test_root));
	std::memcpy(test_root, dir.c_str(), dir.size() + 1);
	test_root_len = dir.size();

	std::vector<std::string> writes;
	write_log_ptr = &writes;
	thd_engine = std::unique_ptr<cthd_engine>(new cthd_engine_default());
	int rc = 0;
	std::string mode(argv[2]);
	if (mode == "parse-ullong")
		check_parse_ullong(dir);
	else if (mode == "high-boot-pl1")
		check_high_boot_pl1(dir, writes);
	else if (mode == "normal-boot-pl1")
		check_normal_boot_pl1(dir, writes);
	else if (mode == "dynamic-fallback")
		check_dynamic_fallback(dir, writes);
	else if (mode == "dptf-ppcc")
		check_dptf_ppcc(dir, writes);
	else
		rc = 2;
	write_log_ptr = nullptr;
	mock_ppcc_dir = nullptr;
	thd_engine.reset();
	return rc;
}
