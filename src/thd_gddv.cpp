/*
 * cthd_gddv.cpp: Adaptive thermal engine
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
#include <algorithm>
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include "thd_lzma_dec.h"
#include <linux/input.h>
#include <memory>
#include <sstream>
#include <sys/types.h>
#include "thd_gddv.h"
#include "thd_util.h"

/* From esif_lilb_datavault.h */
#define ESIFDV_NAME_LEN				32	// Max DataVault Name (Cache Name) Length (not including nullptr)
#define ESIFDV_DESC_LEN				64	// Max DataVault Description Length (not including nullptr)

#define SHA256_HASH_BYTES			32

struct header {
	uint16_t signature;
	uint16_t headersize;
	uint32_t version;

	union {
		/* Added in V1 */
		struct {
			uint32_t flags;
		} v1;

		/* Added in V2 */
		struct {
			uint32_t flags;
			char     segmentid[ESIFDV_NAME_LEN];
			char     comment[ESIFDV_DESC_LEN];
			uint8_t  payload_hash[SHA256_HASH_BYTES];
			uint32_t payload_size;
			uint32_t payload_class;
		} v2;
	};
} __attribute__ ((packed));

class _gddv_exception: public std::exception {
	const char* what() const throw () override {
		return "GDDV parsing failed";
	}
} const gddv_exception;  // TODO: why singleton

void cthd_gddv::destroy_dynamic_sources() {
#ifndef ANDROID
	if (upower_client)
		g_clear_object(&upower_client);

	if (power_profiles_daemon)
		g_clear_object(&power_profiles_daemon);

	for (auto &sw : input_switches) {
		close(libevdev_get_fd(sw.dev));
		libevdev_free(sw.dev);
	}
	input_switches.clear();
#endif

}

cthd_gddv::~cthd_gddv() {
}

int cthd_gddv::get_type(char *object, int *offset) {
	if (!object || !offset || *offset < 0 ||
			*offset + (int) sizeof(uint32_t) > gddv_cur_buf_len) {
		thd_log_warn("GDDV: get_type out of bounds (off=%d len=%d)\n",
				offset ? *offset : -1, gddv_cur_buf_len);
		throw gddv_exception;
	}
	return *(uint32_t*) (object + *offset);
}

uint64_t cthd_gddv::get_uint64(char *object, int *offset) {
	uint64_t value;

	if (!object || !offset || *offset < 0 ||
			*offset + (int) sizeof(uint32_t) > gddv_cur_buf_len) {
		thd_log_warn("GDDV: get_uint64 type read out of bounds (off=%d len=%d)\n",
				offset ? *offset : -1, gddv_cur_buf_len);
		throw gddv_exception;
	}

	int type = *(uint32_t*) (object + *offset);

	if (type != 4) {
		thd_log_warn("Found object of type %d, expecting 4\n", type);
		throw gddv_exception;
	}
	*offset += 4;

	if (*offset + (int) sizeof(uint64_t) > gddv_cur_buf_len) {
		thd_log_warn("GDDV: get_uint64 value read out of bounds (off=%d len=%d)\n",
				*offset, gddv_cur_buf_len);
		throw gddv_exception;
	}

	value = *(uint64_t*) (object + *offset);
	*offset += 8;

	return value;
}

char* cthd_gddv::get_string(char *object, int *offset) {
	uint64_t length;
	char *value;

	if (!object || !offset || *offset < 0 ||
			*offset + (int) sizeof(uint32_t) > gddv_cur_buf_len) {
		thd_log_warn("GDDV: get_string type read out of bounds (off=%d len=%d)\n",
				offset ? *offset : -1, gddv_cur_buf_len);
		throw gddv_exception;
	}

	int type = *(uint32_t*) (object + *offset);

	if (type != 8) {
		thd_log_warn("Found object of type %d, expecting 8\n", type);
		throw gddv_exception;
	}
	*offset += 4;

	if (*offset + (int) sizeof(uint64_t) > gddv_cur_buf_len) {
		thd_log_warn("GDDV: get_string length read out of bounds (off=%d len=%d)\n",
				*offset, gddv_cur_buf_len);
		throw gddv_exception;
	}

	length = *(uint64_t*) (object + *offset);
	*offset += 8;

	/* Reject lengths that would overflow the int offset arithmetic
	 * or read past the buffer. Compare with the bytes left:
	 * *offset + length can overflow int. */
	if (length > (uint64_t) INT_MAX ||
			length > (uint64_t) (gddv_cur_buf_len - *offset)) {
		thd_log_warn("GDDV: get_string value out of bounds (off=%d len=%d need=%llu)\n",
				*offset, gddv_cur_buf_len,
				(unsigned long long) length);
		throw gddv_exception;
	}

	value = &object[*offset];
	*offset += length;
	return value;
}

/*
 * Bounded variant that returns a std::string constructed from the
 * exact field length, so callers cannot read past the declared length
 * even if the on-disk string is not NUL-terminated.
 */
char* cthd_gddv::get_string_obj(char *object, int *offset) {
	int saved = *offset;
	char *p = get_string(object, offset);
	/* get_string consumes 4 (type) + 8 (length) + length bytes. */
	int consumed = *offset - saved;
	int length = consumed - 12;
	if (length < 0)
		return nullptr;

	return p;
}

int cthd_gddv::merge_custom(struct custom_condition *custom,
		struct condition *condition) {
	condition->device = custom->participant;
	condition->condition = (enum adaptive_condition) custom->type;

	return 0;
}

static std::string to_lower_ascii(const char *s) {
	std::string out(s);

	for (size_t i = 0; i < out.size(); ++i) {
		if (out[i] >= 'A' && out[i] <= 'Z')
			out[i] += 'a' - 'A';
	}
	return out;
}

#define MAX_DYNAMIC_POLICIES	32
#define AP_POLICY_UUID		"63BE270F-1C11-48FD-A6F7-3AF253FF3E2D"

struct adaptive_sub_policy* cthd_gddv::get_or_create_sub_policy(const char *uuid) {
	std::string key = to_lower_ascii(uuid);

	for (size_t i = 0; i < sub_policies.size(); ++i) {
		if (sub_policies[i].uuid == key)
			return &sub_policies[i];
	}

	if (sub_policies.size() >= MAX_DYNAMIC_POLICIES) {
		thd_log_warn("Ignoring sub-policy %s: limit %d reached\n",
				key.c_str(), MAX_DYNAMIC_POLICIES);
		return nullptr;
	}

	struct adaptive_sub_policy sub;
	sub.uuid = std::move(key);
	sub_policies.push_back(std::move(sub));
	return &sub_policies.back();
}

int cthd_gddv::parse_dynamic_idsp(char *buf, int len) {
	int offset = 0;
	std::vector<struct dynamic_idsp_entry> parsed;

	gddv_cur_buf_len = len;
	if (len < 12 || buf[0] != 4) {
		thd_log_info("Found malformed dynamic-idsp table, ignoring\n");
		return 0;
	}

	try {
		uint64_t version = get_uint64(buf, &offset);
		if (version != 1) {
			thd_log_info("Found unsupported dynamic-idsp version %d, ignoring\n",
					(int) version);
			return 0;
		}

		while (offset < len) {
			if (dynamic_idsps.size() + parsed.size() >= MAX_DYNAMIC_POLICIES) {
				thd_log_warn("dynamic-idsp exceeds maximum %d entries\n",
						MAX_DYNAMIC_POLICIES);
				break;
			}
			struct dynamic_idsp_entry entry;
			entry.uuid = to_lower_ascii(get_string_obj(buf, &offset));
			entry.base_uuid = get_string_obj(buf, &offset);
			entry.name = get_string_obj(buf, &offset);
			parsed.push_back(std::move(entry));
		}
	} catch (const std::exception &e) {
		thd_log_warn("Ignoring malformed dynamic-idsp table: %s\n", e.what());
		return 0;
	}

	for (size_t i = 0; i < parsed.size(); ++i)
		dynamic_idsps.push_back(std::move(parsed[i]));

	return 0;
}

void cthd_gddv::finalize_dynamic_policies() {
	std::vector<struct adaptive_sub_policy> ordered;

	for (size_t i = 0; i < dynamic_idsps.size(); ++i) {
		const struct dynamic_idsp_entry &entry = dynamic_idsps[i];

		if (thd_strcasecmp_n(entry.base_uuid.c_str(), AP_POLICY_UUID) != 0)
			continue;

		bool seen = false;
		for (size_t j = 0; j < ordered.size(); ++j) {
			if (ordered[j].uuid == entry.uuid) {
				seen = true;
				break;
			}
		}
		if (seen)
			continue;

		for (size_t j = 0; j < sub_policies.size(); ++j) {
			if (sub_policies[j].uuid != entry.uuid)
				continue;
			if (sub_policies[j].conditions.empty()
					|| sub_policies[j].targets.empty())
				break;
			sub_policies[j].name = entry.name;
			ordered.push_back(std::move(sub_policies[j]));
			break;
		}
	}

	sub_policies = std::move(ordered);
}

void cthd_gddv::dump_dynamic_policies() {
	if (sub_policies.empty())
		return;

	thd_log_info("..dynamic sub-policies begin..\n");
	for (size_t i = 0; i < sub_policies.size(); ++i) {
		thd_log_info("sub-policy[%zu]: uuid=%s name=%s conditions=%zu targets=%zu\n",
				i, sub_policies[i].uuid.c_str(),
				sub_policies[i].name.c_str(),
				sub_policies[i].conditions.size(),
				sub_policies[i].targets.size());
	}
	thd_log_info("..dynamic sub-policies end..\n");
}

int cthd_gddv::merge_appc() {
	for (int i = 0; i < (int) custom_conditions.size(); i++) {
		for (int j = 0; j < (int) conditions.size(); j++) {
			for (int k = 0; k < (int) conditions[j].size(); k++) {
				if (custom_conditions[i].condition
						== conditions[j][k].condition) {
					merge_custom(&custom_conditions[i], &conditions[j][k]);
				}
			}
		}
		for (size_t s = 0; s < sub_policies.size(); ++s) {
			auto &sub_conds = sub_policies[s].conditions;
			for (size_t j = 0; j < sub_conds.size(); ++j) {
				for (size_t k = 0; k < sub_conds[j].size(); ++k) {
					if (custom_conditions[i].condition
							== sub_conds[j][k].condition) {
						merge_custom(&custom_conditions[i], &sub_conds[j][k]);
					}
				}
			}
		}
	}

	return 0;
}

int cthd_gddv::parse_appc(char *appc, int len) {
	int offset = 0;
	uint64_t version;

	gddv_cur_buf_len = len;

	if (len < 1 || appc[0] != 4) {
		thd_log_info("Found malformed APPC table, ignoring\n");
		return 0;
	}

	version = get_uint64(appc, &offset);
	if (version != 1) {
		// Invalid APPC tables aren't fatal
		thd_log_info("Found unsupported or malformed APPC version %d\n",
				(int) version);
		return 0;
	}

	while (offset < len) {
		struct custom_condition condition;

		condition.condition = (enum adaptive_condition) get_uint64(appc,
				&offset);
		condition.name = get_string_obj(appc, &offset);
		condition.participant = get_string_obj(appc, &offset);
		condition.domain = get_uint64(appc, &offset);
		condition.type = get_uint64(appc, &offset);
		custom_conditions.push_back(std::move(condition));
	}

	return 0;
}

int cthd_gddv::parse_apat_table(char *apat, int len,
		std::vector<struct adaptive_target> &out) {
	int offset = 0;
	gddv_cur_buf_len = len;
	uint64_t version = get_uint64(apat, &offset);

	if (version != 2) {
		thd_log_warn("Found unsupported APAT version %d\n", (int) version);
		throw gddv_exception;
	}

	while (offset < len) {
		struct adaptive_target target;

		target.target_id = get_uint64(apat, &offset);
		target.name = get_string_obj(apat, &offset);
		target.participant = get_string_obj(apat, &offset);
		target.domain = get_uint64(apat, &offset);
		target.code = get_string_obj(apat, &offset);
		target.argument = get_string_obj(apat, &offset);
		out.push_back(std::move(target));
	}
	return 0;
}

int cthd_gddv::parse_apat(char *apat, int len) {
	return parse_apat_table(apat, len, targets);
}

void cthd_gddv::dump_apat()
{
	thd_log_info("..apat dump begin..\n");
	for (unsigned int i = 0; i < targets.size(); ++i) {
		thd_log_info(
				"target_id:%" PRIu64 " name:%s participant:%s domain:%d code:%s argument:%s\n",
				targets[i].target_id, targets[i].name.c_str(),
				targets[i].participant.c_str(), (int)targets[i].domain,
				targets[i].code.c_str(), targets[i].argument.c_str());
	}
	thd_log_info("apat dump end\n");
}

#define MAX_APCT_COUNT	128	

int cthd_gddv::parse_apct_table(char *apct, int len,
		std::vector<std::vector<struct condition>> &out) {
	int i;
	int offset = 0;
	gddv_cur_buf_len = len;
	uint64_t version = get_uint64(apct, &offset);

	if (version == 1) {
		while (offset < len) {
			std::vector<struct condition> condition_set;

			uint64_t target = get_uint64(apct, &offset);
			if (int(target) == -1) {
				thd_log_warn("Invalid APCT target\n");
				throw gddv_exception;
			}

			for (i = 0; i < 10; i++) {
				struct condition condition;

				condition.condition = adaptive_condition(0);
				condition.device = "";
				condition.comparison = adaptive_comparison(0);
				condition.argument = 0;
				condition.operation = adaptive_operation(0);
				condition.time_comparison = adaptive_comparison(0);
				condition.time = 0;
				condition.target = 0;
				condition.state = 0;
				condition.state_entry_time = 0;
				condition.temp_matched = 0;
				condition.target = target;
				condition.ignore_condition = 0;

				if (offset >= len) {
					thd_log_warn("Read off end of buffer in APCT parsing\n");
					throw gddv_exception;
				}

				condition.condition = adaptive_condition(
						get_uint64(apct, &offset));
				condition.comparison = adaptive_comparison(
						get_uint64(apct, &offset));
				condition.argument = get_uint64(apct, &offset);
				if (i < 9) {
					condition.operation = adaptive_operation(
							get_uint64(apct, &offset));
					if (condition.operation == FOR) {
						offset += 12;
						condition.time_comparison = adaptive_comparison(
								get_uint64(apct, &offset));
						condition.time = get_uint64(apct, &offset);
						offset += 12;
						i++;
					}
				}
				condition_set.push_back(std::move(condition));
			}
			out.push_back(std::move(condition_set));
		}
	} else if (version == 2) {
		while (offset < len) {
			std::vector<struct condition> condition_set;

			uint64_t target = get_uint64(apct, &offset);
			if (int(target) == -1) {
				thd_log_warn("Invalid APCT target");
				throw gddv_exception;
			}

			uint64_t count = get_uint64(apct, &offset);

			// Validate count to prevent excessive allocation or DoS
			if (count > MAX_APCT_COUNT) {
				thd_log_warn("APCT v2 count %llu exceeds maximum\n", (unsigned long long)count);
				return THD_ERROR;
			}

			for (i = 0; i < int(count); i++) {
				struct condition condition = {};

				condition.condition = adaptive_condition(0);
				condition.device = "";
				condition.comparison = adaptive_comparison(0);
				condition.argument = 0;
				condition.operation = adaptive_operation(0);
				condition.time_comparison = adaptive_comparison(0);
				condition.time = 0;
				condition.target = 0;
				condition.state = 0;
				condition.state_entry_time = 0;
				condition.temp_matched = 0;
				condition.target = target;
				condition.ignore_condition = 0;

				if (offset >= len) {
					thd_log_warn("Read off end of buffer in parsing APCT\n");
					throw gddv_exception;
				}

				condition.condition = adaptive_condition(
						get_uint64(apct, &offset));
				condition.device = get_string_obj(apct, &offset);
				offset += 12;
				condition.comparison = adaptive_comparison(
						get_uint64(apct, &offset));
				condition.argument = get_uint64(apct, &offset);
				if (i < int(count - 1)) {
					condition.operation = adaptive_operation(
							get_uint64(apct, &offset));
					if (condition.operation == FOR) {
						offset += 12;
						get_string(apct, &offset);
						offset += 12;
						condition.time_comparison = adaptive_comparison(
								get_uint64(apct, &offset));
						condition.time = get_uint64(apct, &offset);
						offset += 12;
						i++;
					}
				}
				condition_set.push_back(std::move(condition));
			}
			out.push_back(std::move(condition_set));
		}
	} else {
		thd_log_warn("Unsupported APCT version %d\n", (int) version);
		throw gddv_exception;
	}
	return 0;
}

int cthd_gddv::parse_apct(char *apct, int len) {
	return parse_apct_table(apct, len, conditions);
}

static const char * const condition_names[] = {
		"Invalid",
		"Default",
		"Orientation",
		"Proximity",
		"Motion",
		"Dock",
		"Workload",
		"Cooling_mode",
		"Power_source",
		"Aggregate_power_percentage",
		"Lid_state",
		"Platform_type",
		"Platform_SKU",
		"Utilisation",
		"TDP",
		"Duty_cycle",
		"Power",
		"Temperature",
		"Display_orientation",
		"Oem0",
		"Oem1",
		"Oem2",
		"Oem3",
		"Oem4",
		"Oem5",
		"PMAX",
		"PSRC",
		"ARTG",
		"CTYP",
		"PROP",
		"Unk1",
		"Unk2",
		"Battery_state",
		"Battery_rate",
		"Battery_remaining",
		"Battery_voltage",
		"PBSS",
		"Battery_cycles",
		"Battery_last_full",
		"Power_personality",
		"Battery_design_capacity",
		"Screen_state",
		"AVOL",
		"ACUR",
		"AP01",
		"AP02",
		"AP10",
		"Time",
		"Temperature_without_hysteresis",
		"Mixed_reality",
		"User_presence",
		"RBHF",
		"VBNL",
		"CMPP",
		"Battery_percentage",
		"Battery_count",
		"Power_slider",
		"OS_Type",
};

static const char * const comp_strs[] = {
		"INVALID",
		"ADAPTIVE_EQUAL",
		"ADAPTIVE_LESSER_OR_EQUAL",
		"ADAPTIVE_GREATER_OR_EQUAL",
		"ADAPTIVE_NOT_EQUAL"
};

#define ARRAY_SIZE(array) \
    (sizeof(array) / sizeof(array[0]))

void cthd_gddv::dump_apct() {
	thd_log_info("..apct dump begin..\n");
	for (unsigned int i = 0; i < conditions.size(); ++i) {
		std::vector<struct condition> condition_set;

		thd_log_info("condition_set %u\n", i);
		condition_set = conditions[i];
		for (unsigned int j = 0; j < condition_set.size(); ++j) {
			std::string cond_name, comp_str, op_str;

			if (condition_set[j].condition < ARRAY_SIZE(condition_names)) {
				cond_name = condition_names[condition_set[j].condition];
			} else if (condition_set[j].condition >= 0x1000 && condition_set[j].condition < 0x10000) {
				std::ostringstream msg;

				msg << "Oem" << (condition_set[j].condition - 0x1000 + 6);
				cond_name = msg.str();
			} else if (condition_set[j].condition == OS_type) {
				cond_name = "OS_Type";
			} else {
				std::ostringstream msg;

				msg << "UNKNOWN" << "( " << condition_set[j].condition << " )";
				cond_name = msg.str();
			}

			if (condition_set[j].comparison < ARRAY_SIZE(comp_strs)) {
				comp_str = comp_strs[condition_set[j].comparison];
			}

			if (condition_set[j].operation == 1) {
				op_str = "AND";
			} else if (condition_set[j].operation == 2) {
				op_str = "FOR";
			} else {
				op_str = "INVALID";
			}

			thd_log_info(
					"\ttarget:%d device:%s condition:%s comparison:%s argument:%d"
							" operation:%s time_comparison:%d time:%jd"
							" stare:%d state_entry_time:%jd\n",
					condition_set[j].target, condition_set[j].device.c_str(),
					cond_name.c_str(), comp_str.c_str(),
					condition_set[j].argument, op_str.c_str(),
					condition_set[j].time_comparison, (intmax_t)condition_set[j].time,
					condition_set[j].state, (intmax_t)condition_set[j].state_entry_time);
		}
	}
	thd_log_info("..apct dump end..\n");
}

ppcc_t* cthd_gddv::get_ppcc_param(const std::string& name) {
	if (name != "TCPU.D0")
		return nullptr;

	for (int i = 0; i < (int) ppccs.size(); i++) {
		if (ppccs[i].name == name)
			return &ppccs[i];
	}

	return nullptr;
}

int cthd_gddv::parse_ppcc(char *name, char *buf, int len) {
	ppcc_t ppcc;

	/* The first block reads up to offset 84 (76 + sizeof(uint64_t)). */
	if (len < 84) {
		thd_log_warn("PPCC table too small (%d), ignoring\n", len);
		return 0;
	}

	ppcc.name = name;
	ppcc.power_limit_min = *(uint64_t*) (buf + 28);
	ppcc.power_limit_max = *(uint64_t*) (buf + 40);
	ppcc.time_wind_min = *(uint64_t*) (buf + 52);
	ppcc.time_wind_max = *(uint64_t*) (buf + 64);
	ppcc.step_size = *(uint64_t*) (buf + 76);
	ppcc.valid = 1;

	/* PL1 only: keep it, without a second (PL2) limit */
	if (len < 156) {
		ppcc.limit_1_valid = 0;
		ppcc.power_limit_1_min = ppcc.power_limit_1_max = 0;
		ppcc.time_wind_1_min = ppcc.time_wind_1_max = 0;
		ppcc.step_1_size = 0;
		ppccs.push_back(std::move(ppcc));
		return 0;
	}

	thd_log_info("Processing ppcc limit 2, length %d\n", len);
	int start = 76 + 12;
	ppcc.power_limit_1_min = *(uint64_t*) (buf + start + 12);
	ppcc.power_limit_1_max = *(uint64_t*) (buf + start + 24);
	ppcc.time_wind_1_min = *(uint64_t*) (buf + start + 36);
	ppcc.time_wind_1_max = *(uint64_t*) (buf + start + 48);
	ppcc.step_1_size = *(uint64_t*) (buf + start + 60);

	if (ppcc.power_limit_1_max && ppcc.power_limit_1_min && ppcc.time_wind_1_min
			&& ppcc.time_wind_1_max && ppcc.step_1_size)
		ppcc.limit_1_valid = 1;
	else
		ppcc.limit_1_valid = 0;

	ppccs.push_back(std::move(ppcc));

	return 0;
}

void cthd_gddv::dump_ppcc()
{
	thd_log_info("..ppcc dump begin..\n");
	for (unsigned int i = 0; i < ppccs.size(); ++i) {
		thd_log_info(
				"Name:%s Limit:0 power_limit_max:%d power_limit_min:%d step_size:%d time_win_max:%d time_win_min:%d\n",
				ppccs[i].name.c_str(), ppccs[i].power_limit_max,
				ppccs[i].power_limit_min, ppccs[i].step_size,
				ppccs[i].time_wind_max, ppccs[i].time_wind_min);
		thd_log_info(
				"Name:%s Limit:1 power_limit_max:%d power_limit_min:%d step_size:%d time_win_max:%d time_win_min:%d\n",
				ppccs[i].name.c_str(), ppccs[i].power_limit_1_max,
				ppccs[i].power_limit_1_min, ppccs[i].step_1_size,
				ppccs[i].time_wind_1_max, ppccs[i].time_wind_1_min);
	}
	thd_log_info("ppcc dump end\n");
}

int cthd_gddv::parse_psvt(char *name, char *buf, int len) {
	int offset = 0;
	gddv_cur_buf_len = len;
	int version = get_uint64(buf, &offset);
	struct psvt psvt;

	if (version > 2) {
		thd_log_warn("Found unsupported PSVT version %d\n", (int) version);
		throw gddv_exception;
	}

	if (name == nullptr)
		psvt.name = "Default";
	else
		psvt.name = name;
	while (offset < len) {
		struct psv psv;

		psv.source = get_string_obj(buf, &offset);
		psv.target = get_string_obj(buf, &offset);
		psv.priority = get_uint64(buf, &offset);
		psv.sample_period = get_uint64(buf, &offset);
		psv.temp = get_uint64(buf, &offset);
		psv.domain = get_uint64(buf, &offset);
		psv.control_knob = get_uint64(buf, &offset);
		if (get_type(buf, &offset) == 8) {
			psv.limit = get_string_obj(buf, &offset);
		} else {
			uint64_t tmp = get_uint64(buf, &offset);
			psv.limit = std::to_string(tmp);
		}
		psv.step_size = get_uint64(buf, &offset);
		psv.limit_coeff = get_uint64(buf, &offset);
		psv.unlimit_coeff = get_uint64(buf, &offset);
		offset += 12;
		psvt.psvs.push_back(std::move(psv));
	}

	psvts.push_back(std::move(psvt));

	return 0;
}

void cthd_gddv::dump_psvt() {
	thd_log_info("..psvt dump begin..\n");
	for (unsigned int i = 0; i < psvts.size(); ++i) {
		std::vector<struct psv> psvs = psvts[i].psvs;

		thd_log_info("Name :%s\n", psvts[i].name.c_str());
		for (unsigned int j = 0; j < psvs.size(); ++j) {
			thd_log_info(
					"\t source:%s target:%s priority:%d sample_period:%d temp:%d domain:%d control_knob:%d psv.limit:%s\n",
					psvs[j].source.c_str(), psvs[j].target.c_str(),
					psvs[j].priority, psvs[j].sample_period,
					DECI_KELVIN_TO_CELSIUS(psvs[j].temp), psvs[j].domain,
					psvs[j].control_knob, psvs[j].limit.c_str());

		}
	}
	thd_log_info("psvt dump end\n");
}

struct psvt* cthd_gddv::find_def_psvt() {
	for (unsigned int i = 0; i < psvts.size(); ++i) {
		if (psvts[i].name == "generic_os") {
			thd_log_info("Found generic_os table\n");
			return &psvts[i];
		}
	}

	for (unsigned int i = 0; i < psvts.size(); ++i) {
		if (psvts[i].name == "IETM.D0") {
			return &psvts[i];
		}
	}

	return nullptr;
}

struct __attribute__((packed)) itmt3_header {
	uint32_t reserved;
	uint64_t revision;
};

struct __attribute__((packed)) itmt3 {
	char target[64];
	uint64_t  temp;
	uint64_t reserved_1;
	char pl1_min[64];
	char pl1_max[64];
	char reserved_2[88];
};

int cthd_gddv::parse_itmt3(char *name, char *buf, unsigned int len) {
	unsigned int offset = 0;
	struct itmt itmt;

	gddv_cur_buf_len = (int) len;

	if (name == nullptr)
		itmt.name = "Default";
	else
		itmt.name = name;

	itmt.version = 3;

	if (len < sizeof(struct itmt3_header))
		return THD_ERROR;

	offset += sizeof(struct itmt3_header);

	if (len - offset < sizeof(struct itmt3))
		return THD_ERROR;

	while (offset < len) {
		struct itmt_entry itmt_entry;
		struct itmt3 *entry = (struct itmt3 *)&buf[offset];

		if (len - offset < sizeof(struct itmt3))
			return THD_ERROR;

		itmt_entry.target = entry->target;
		itmt_entry.trip_point = entry->temp;
		itmt_entry.pl1_min = entry->pl1_min;
		itmt_entry.pl1_max = entry->pl1_max;

		offset += sizeof(struct itmt3);
		itmt.itmt_entries.push_back(std::move(itmt_entry));
	}

	itmts.push_back(std::move(itmt));

	return 0;
}

/*
 * A platform can define several virtual sensors (e.g. VR1.D0 and VR2.D0),
 * each with its own VSCT and VSPT. Keep them apart, keyed by participant
 * name, so that each one becomes its own sensor and zone.
 */
struct vsensor* cthd_gddv::get_vsensor(const char *name)
{
	std::string vs_name = name ? name : "vsct";

	for (unsigned int i = 0; i < vsensors.size(); ++i) {
		if (vsensors[i].name == vs_name)
			return &vsensors[i];
	}

	struct vsensor vs;

	vs.name = vs_name;
	vsensors.push_back(std::move(vs));

	return &vsensors.back();
}

int cthd_gddv::parse_vspt(char *name, char *buf, int len)
{
	int offset = 0;
	gddv_cur_buf_len = len;
	int version = get_uint64(buf, &offset);

	if (version > 1) {
		thd_log_warn("Found unsupported VSPT version %d\n", (int) version);
		return THD_ERROR;
	}

	struct vsensor *vs = get_vsensor(name);

	while (offset < len) {
		struct vspt_entry vspt;

		vspt.virtual_temp =	 get_uint64(buf, &offset);
		vspt.virtual_temp = DECI_KELVIN_TO_CELSIUS(vspt.virtual_temp),
		vspt.sample_period = get_uint64(buf, &offset) / 10;
		vs->vspts.push_back(vspt);
	}

	return THD_SUCCESS;
}

int cthd_gddv:: parse_vsct(char *name, char *buf, int len)
{
	thd_log_debug(" vsct name %s\n", name ? name : "vsct");
	int offset = 0;
	gddv_cur_buf_len = len;
	int version = get_uint64(buf, &offset);

	if (version > 1) {
		thd_log_warn("Found unsupported VSCT version %d\n", (int) version);
		return THD_ERROR;
	}

	struct vsensor *vs = get_vsensor(name);

	while (offset < len) {
		struct vsct_entry vsct;

		vsct.target = get_string_obj(buf, &offset);
		vsct.domain_type = get_uint64(buf, &offset);
		vsct.coeff_type = get_uint64(buf, &offset);
		vsct.coeff = get_uint64(buf, &offset);
		vsct.operation = get_uint64(buf, &offset);
		vsct.alpha = get_uint64(buf, &offset);
		vsct.trigger_point = get_uint64(buf, &offset);
		vs->vscts.push_back(std::move(vsct));
	}

	return THD_SUCCESS;
}

void cthd_gddv::dump_vsct() {
	for (const auto &vs : vsensors) {
		thd_log_info("..vsct dump begin [%s]\n", vs.name.c_str());

		for (const auto &vsct : vs.vscts) {
			thd_log_info(
				"\t target:%s domain_type:%d coeff_type:%d coeff:%d operation:%d alpha:%d trigger_point:%d\n",
				vsct.target.c_str(), vsct.domain_type,
				vsct.coeff_type, vsct.coeff,
				vsct.operation, vsct.alpha, vsct.trigger_point);
		}
		thd_log_info("vsct dump end\n");
	}
}

void cthd_gddv::dump_vspt() {
	for (const auto &vs : vsensors) {
		thd_log_info("..vspt dump begin [%s]\n", vs.name.c_str());

		for (const auto &vspt : vs.vspts) {
			thd_log_info("\t sample_temp:%d polling period:%d\n",
					vspt.virtual_temp, vspt.sample_period);
		}
		thd_log_info("vspt dump end\n");
	}
}

int cthd_gddv::parse_itmt(char *name, char *buf, int len) {
	int offset = 0;
	gddv_cur_buf_len = len;
	int version = get_uint64(buf, &offset);
	struct itmt itmt;

	thd_log_debug(" ITMT version %d %s\n", (int) version, name);

	if (version > 2) {
		thd_log_info("Unsupported ITMT version\n");
		return THD_ERROR;
	}

	if (name == nullptr)
		itmt.name = "Default";
	else
		itmt.name = name;

	itmt.version = 1;

	while (offset < len) {
		struct itmt_entry itmt_entry;

		itmt_entry.target = get_string_obj(buf, &offset);
		itmt_entry.trip_point = get_uint64(buf, &offset);
		itmt_entry.pl1_min = get_string_obj(buf, &offset);
		itmt_entry.pl1_max = get_string_obj(buf, &offset);
		/* Some vaults (e.g. ASUS Vivobook X1402ZA, DV "x1402_p28_0322")
		 * end the last entry right after pl1_max. Peeking at the next
		 * object type can't tell the trailing string from the next
		 * entry's target (both are strings), so only accept a short
		 * entry at the very end of the table. */
		if (offset == len) {
			itmt.itmt_entries.push_back(std::move(itmt_entry));
			break;
		}
		itmt_entry.unused = get_string_obj(buf, &offset);
		if (version == 2) {
			// Ref DPTF/Sources/Manager/DataManager.cpp DataManager::loadItmtTableObject()
			std::string dummy_str;
			unsigned long long dummy1,dummy2, dummy3;

			// There are three additional fields
			dummy1 = get_uint64(buf, &offset);
			dummy_str = get_string_obj(buf, &offset);
			dummy2 = get_uint64(buf, &offset);
			dummy3 = get_uint64(buf, &offset);
			thd_log_debug("ignore dummy_str:%s %llu %llu %llu\n", dummy_str.c_str(), dummy1, dummy2, dummy3);
		} else {
			offset += 12;
		}

		itmt.itmt_entries.push_back(std::move(itmt_entry));
	}

	itmts.push_back(std::move(itmt));

	return 0;
}

void cthd_gddv::dump_itmt() {
	thd_log_info("..itmt dump begin..\n");
	for (unsigned int i = 0; i < itmts.size(); ++i) {
		std::vector<struct itmt_entry> itmt = itmts[i].itmt_entries;

		thd_log_info("Name :%s\n", itmts[i].name.c_str());
		thd_log_info("version :%d\n", itmts[i].version);
		for (unsigned int j = 0; j < itmt.size(); ++j) {
			thd_log_info("\t target:%s  trip_temp:%d pl1_min:%s pl1.max:%s\n",
					itmt[j].target.c_str(),
					DECI_KELVIN_TO_CELSIUS(itmt[j].trip_point),
					itmt[j].pl1_min.c_str(), itmt[j].pl1_max.c_str());
		}
	}
	thd_log_info("itmt dump end\n");
}

void cthd_gddv::parse_idsp(char *name, char *start, int length) {
	int len, i = 0;
	unsigned char *str = (unsigned char*) start;

	if (length < 0)
		return;

	while (i < length) {
		char idsp[128];
		std::string idsp_str;

		// The minimum length for an IDSP should be at least 28
		// including headers and values
		if ((length - i) < 28)
			return;

		if (*str != 7)
			break;

		str += 4; // Get to Length field
		i += 4;

		len = *(int*) str;
		/* Reject negative or absurd lengths from untrusted input */
		if (len < 16 || len > (length - i - 8)) {
			thd_log_warn("IDSP entry has invalid length %d (remaining %d)\n",
					len, length - i - 8);
			return;
		}
		str += 8; // Get to actual contents
		i += 8;

		snprintf(idsp, sizeof(idsp),
				"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x\n",
				str[3], str[2], str[1], str[0], str[5], str[4], str[7], str[6],
				str[8], str[9], str[10], str[11], str[12], str[13], str[14],
				str[15]);

		idsp_str = idsp;
		std::transform(idsp_str.begin(), idsp_str.end(), idsp_str.begin(),
				::toupper);
		idsps.push_back(std::move(idsp_str));

		str += len;
		i += len;
	}
}

void cthd_gddv::dump_idsps() {
	thd_log_info("..idsp dump begin..\n");
	for (unsigned int i = 0; i < idsps.size(); ++i) {
		thd_log_info("idsp :%s\n", idsps[i].c_str());
	}
	thd_log_info("idsp dump end\n");
}

int cthd_gddv::search_idsp(const std::string& name)
{
	for (unsigned int i = 0; i < idsps.size(); ++i) {
		if (!idsps[i].compare(0, 36, name))
			return THD_SUCCESS;
	}

	return THD_ERROR;
}

void cthd_gddv::parse_trip_point(char *name, char *type, char *val, int len)
{
	struct trippoint trip;

	if (len < (int) sizeof(int)) {
		thd_log_warn("trip point payload too small (%d)\n", len);
		return;
	}

	trip.name = name;
	trip.type_str = type;
	if (!trip.type_str.compare(0, 2, "_c"))
		trip.type = CRITICAL;
	else if (!trip.type_str.compare(0, 2, "_p"))
		trip.type = PASSIVE;
	else if (!trip.type_str.compare(0, 2, "_h"))
		trip.type = HOT;
	else if (!trip.type_str.compare(0, 2, "_a"))
		trip.type = ACTIVE;
	else
		trip.type = INVALID_TRIP_TYPE;
	trip.temp = DECI_KELVIN_TO_CELSIUS(*(int *)val);
	trippoints.push_back(std::move(trip));
}

void cthd_gddv::dump_trips() {
	thd_log_info("..trippoint dump begin..\n");
	for (unsigned int i = 0; i < trippoints.size(); ++i) {
		thd_log_info("name:%s type_str:%s type:%d temp:%d\n",
				trippoints[i].name.c_str(), trippoints[i].type_str.c_str(),
				trippoints[i].type, trippoints[i].temp);
	}
	thd_log_info("trippoint dump end\n");
}

int cthd_gddv::get_trip_temp(const std::string& name, trip_point_type_t type) {
	std::string search_name = name + ".D0";
	for (unsigned int i = 0; i < trippoints.size(); ++i) {
		if (trippoints[i].name == search_name
				&& trippoints[i].type == type)
			return trippoints[i].temp;
	}

	return THD_ERROR;
}

int cthd_gddv::parse_trt(char *buf, int len)
{
	int offset = 0;

	gddv_cur_buf_len = len;

	thd_log_debug("TRT len:%d\n", len);

	if (len > 0) {
		thd_log_info(
				"_TRT not implemented. Report this for implementation with the thermald log using --loglevel=debug\n");
	}

	while (offset < len) {
		struct trt_entry entry;

		entry.source = get_string_obj(buf, &offset);
		entry.dest = get_string_obj(buf, &offset);
		entry.priority = get_uint64(buf, &offset);
		entry.sample_rate = get_uint64(buf, &offset);
		entry.resd0 = get_uint64(buf, &offset);
		entry.resd1 = get_uint64(buf, &offset);
		entry.resd2 = get_uint64(buf, &offset);
		entry.resd3 = get_uint64(buf, &offset);
		thd_log_info("trt source:%s dest:%s prio:%d sample_rate:%d\n",
				entry.source.c_str(), entry.dest.c_str(), entry.priority, entry.sample_rate);
	}

	return THD_SUCCESS;
}

// From Common/esif_sdk_iface_esif.h:
#define ESIF_SERVICE_CONFIG_COMPRESSED  0x40000000/* Payload is Compressed */
// From Common/esif_sdk.h
#define ESIFHDR_VERSION(major, minor, revision) ((uint32_t)((((major) & 0xFF) << 24) | (((minor) & 0xFF) << 16) | ((revision) & 0xFFFF)))
#define ESIFHDR_GET_MAJOR(version)	((uint32_t)(((version) >> 24) & 0xFF))
#define ESIFHDR_GET_MINOR(version)	((uint32_t)(((version) >> 16) & 0xFF))
#define ESIFHDR_GET_REVISION(version)	((uint32_t)((version) & 0xFFFF))
//From ESIF/Products/ESIF_LIB/Sources/esif_lib_datavault.c
#define ESIFDV_HEADER_SIGNATURE			0x1FE5
#define ESIFDV_ITEM_KEYS_REV0_SIGNATURE	0xA0D8
#define MAX_DATA_VAULT_SIZE	(512 * 1024)
#define	MAX_GDDV_SEGMENTS	30
/* Total (nested and compressed) segments in one vault; real vaults
 * have a handful. Bounds the work for a malformed vault. */
#define	MAX_GDDV_TOTAL_SEGMENTS	256

int cthd_gddv::handle_compressed_gddv(char *buf, int size, int depth) {

	if (!buf || !size || size <= (int)sizeof(struct header))
		return THD_ERROR;

	struct header *header = (struct header*) buf;
	/* The header is copied into the decompressed buffer and its v2
	 * fields updated there, so it must hold a whole v2 header */
	if (header->headersize < sizeof(struct header) || header->headersize > size)
		return THD_ERROR;

	uint64_t output_size;
	int res;
	size_t destlen=0;

	res = lzma_decompress(nullptr, &destlen, (const unsigned char*) (buf + header->headersize),
				size - header->headersize);
	if (res)
		return THD_ERROR;

	if (!destlen || destlen > MAX_DATA_VAULT_SIZE) {
		thd_log_warn("Invalid or unsupported data vault size\n");
		return THD_ERROR;
	}

	output_size = header->headersize + destlen;
	std::unique_ptr<unsigned char[]> decompressed(new unsigned char[output_size]);
	if (!decompressed) {
		thd_log_warn("Failed to allocate buffer for decompressed output\n");
		return THD_ERROR;
	}
	thd_log_debug("output size =%" PRIu64 "\n", output_size);

	res=lzma_decompress((unsigned char*)(decompressed.get() + header->headersize),
				&destlen,
				(const unsigned char*) (buf + header->headersize),
				size - header->headersize);

	if (res)
		return THD_ERROR;

	/* Copy and update header.
	 * This will contain one or more nested repositories usually. */
	memcpy (decompressed.get(), buf, header->headersize);
	header = (struct header*) decompressed.get();
	header->v2.flags &= ~ESIF_SERVICE_CONFIG_COMPRESSED;
	header->v2.payload_size = destlen;

	/* Nested: keep counting depth and segments across decompression */
	res = parse_gddv((char*)decompressed.get(), output_size, nullptr, depth + 1);

	return res;
}

int cthd_gddv::parse_gddv_key(char *buf, int size, int *end_offset) {
	int offset = 0;
	uint32_t keyflags;
	uint32_t keylength;
	uint32_t valtype;
	uint32_t vallength;
	char *str;
	char *name = nullptr;
	char *type = nullptr;
	char *point = nullptr;
	char *ns = nullptr;

	if (size < 0 || (size_t) size < sizeof(keyflags) + sizeof(keylength)) {
		thd_log_warn("GDDV key truncated (size=%d)\n", size);
		throw gddv_exception;
	}

	memcpy(&keyflags, buf + offset, sizeof(keyflags));
	offset += sizeof(keyflags);
	memcpy(&keylength, buf + offset, sizeof(keylength));
	offset += sizeof(keylength);

	/* Validate keylength against remaining buffer (offset + keylength
	 * can overflow int); the key copy below gets its own NUL so that
	 * strtok() cannot walk off the end if the on-disk key is not
	 * NUL-terminated. */
	if (keylength == 0 || keylength >= (uint32_t) INT_MAX ||
			keylength > (uint32_t) (size - offset)) {
		thd_log_warn("GDDV keylength %u rejected (offset=%d size=%d)\n",
				keylength, offset, size);
		throw gddv_exception;
	}
	std::unique_ptr<char[]> key(new char[(size_t) keylength + 1]);
	if (!key) {
		thd_log_warn("Mem alloc failed for key\n");
		throw gddv_exception;
	}
	memcpy(key.get(), buf + offset, keylength);
	key[keylength] = '\0';
	offset += keylength;

	if (offset + (int) (sizeof(valtype) + sizeof(vallength)) > size) {
		thd_log_warn("GDDV value header truncated (offset=%d size=%d)\n",
				offset, size);
		throw gddv_exception;
	}
	memcpy(&valtype, buf + offset, sizeof(valtype));
	offset += sizeof(valtype);
	memcpy(&vallength, buf + offset, sizeof(vallength));
	offset += sizeof(vallength);

	if (vallength >= (uint32_t) INT_MAX ||
			vallength > (uint32_t) (size - offset)) {
		thd_log_warn("GDDV vallength %u rejected (offset=%d size=%d)\n",
				vallength, offset, size);
		throw gddv_exception;
	}
	std::unique_ptr<char[]> val(new char[(size_t) vallength + 1]);
	if (!val) {
		thd_log_warn("Mem alloc failed for val\n");
		throw gddv_exception;
	}
	memcpy(val.get(), buf + offset, vallength);
	val[vallength] = '\0';
	offset += vallength;

	if (end_offset)
		*end_offset = offset;

	str = strtok(key.get(), "/");
	if (!str) {
		thd_log_debug("Ignoring key %s\n", key.get());

		/* Ignore */
		return THD_SUCCESS;
	}
	if (thd_strcmp_n(str, "participants") == 0) {
		name = strtok(nullptr, "/");
		type = strtok(nullptr, "/");
		point = strtok(nullptr, "/");
	} else if (thd_strcmp_n(str, "shared") == 0) {
		ns = strtok(nullptr, "/");
		type = strtok(nullptr, "/");
		if (ns && thd_strcmp_n(ns, "tables") == 0) {
			point = strtok(nullptr, "/");
		} else if (ns && thd_strcmp_n(ns, "export") == 0) {
			point = strtok(nullptr, "/");
			if (type && !point && thd_strcmp_n(type, "dynamic-idsp") == 0) {
				parse_dynamic_idsp(val.get(), vallength);
				return THD_SUCCESS;
			}
			if (type && point) {
				if (thd_strcmp_n(point, "apct") == 0
						|| thd_strcmp_n(point, "apat") == 0) {
					struct adaptive_sub_policy *sub = get_or_create_sub_policy(type);
					if (sub) {
						try {
							int ret = 0;
							if (thd_strcmp_n(point, "apct") == 0)
								ret = parse_apct_table(val.get(), vallength,
										sub->conditions);
							else
								ret = parse_apat_table(val.get(), vallength,
										sub->targets);
							if (ret != 0) {
								thd_log_warn("Ignoring malformed sub-policy %s/%s\n",
										sub->uuid.c_str(), point);
								sub->conditions.clear();
								sub->targets.clear();
							}
						} catch (const std::exception &e) {
							thd_log_warn("Ignoring malformed sub-policy %s/%s: %s\n",
									sub->uuid.c_str(), point, e.what());
							sub->conditions.clear();
							sub->targets.clear();
						}
					}
				}
				return THD_SUCCESS;
			}
		}
	}
	if (name && type && thd_strcmp_n(type, "ppcc") == 0) {
		parse_ppcc(name, val.get(), vallength);
	}

	if (type && thd_strcmp_n(type, "psvt") == 0) {
		if (point == nullptr)
			parse_psvt(name, val.get(), vallength);
		else
			parse_psvt(point, val.get(), vallength);
	}

	if (type && thd_strcmp_n(type, "appc") == 0) {
		parse_appc(val.get(), vallength);
	}

	if (type && thd_strcmp_n(type, "apct") == 0) {
		parse_apct(val.get(), vallength);
	}

	if (type && thd_strcmp_n(type, "apat") == 0) {
		parse_apat(val.get(), vallength);
	}

	if (type && strncmp(type, "itmt3", strlen("itmt3")) == 0) {
		thd_log_debug("Found ITMT 3\n");
		if (point == nullptr)
			parse_itmt3(name, val.get(), vallength);
		else
			parse_itmt3(point, val.get(), vallength);
	}

	if (type && thd_strcmp_n(type, "itmt") == 0) {
		if (point == nullptr)
			parse_itmt(name, val.get(), vallength);
		else
			parse_itmt(point, val.get(), vallength);
	}

	if (name && type && thd_strcmp_n(type, "idsp") == 0) {
		parse_idsp(name, val.get(), vallength);
	}

	if (name && type && point && thd_strcmp_n(type, "trippoint") == 0) {
		parse_trip_point(name, point, val.get(), vallength);
	}

	if (type && thd_strcmp_n(type, "_trt") == 0) {
		parse_trt(val.get(), vallength);
	}

	if (type && thd_strcmp_n(type, "vsct") == 0) {
		if (point == nullptr)
			parse_vsct(name, val.get(), vallength);
		else
			parse_vsct(point, val.get(), vallength);
	}

	if (type && thd_strcmp_n(type, "vspt") == 0) {
		if (point == nullptr)
			parse_vspt(name, val.get(), vallength);
		else
			parse_vspt(point, val.get(), vallength);
	}

	return THD_SUCCESS;
}

int cthd_gddv::parse_gddv(char *buf, int size, int *end_offset, int depth) {
	int offset = 0;
	struct header *header;

	if (depth > MAX_GDDV_SEGMENTS) {
		thd_log_warn("max segments %d exceeded maximum %d\n",
				depth, MAX_GDDV_SEGMENTS);
		return THD_ERROR;
	}

	if (depth == 0)
		gddv_segments = 0;
	if (++gddv_segments > MAX_GDDV_TOTAL_SEGMENTS) {
		thd_log_warn("GDDV has more than %d segments, rejected\n",
				MAX_GDDV_TOTAL_SEGMENTS);
		return THD_ERROR;
	}

	if (size < (int) sizeof(struct header))
		return THD_ERROR;

	header = (struct header*) buf;

	if (header->signature != ESIFDV_HEADER_SIGNATURE) {
		thd_log_warn("Unexpected GDDV signature 0x%x\n", header->signature);
		throw gddv_exception;
	}
	if (ESIFHDR_GET_MAJOR(header->version) != 1
			&& ESIFHDR_GET_MAJOR(header->version) != 2)
		return THD_ERROR;

	offset = header->headersize;

	thd_log_debug("header version[%d] size[%d] header_size[%d] flags[%08X]\n",
			ESIFHDR_GET_MAJOR(header->version), size, header->headersize, header->v1.flags);

	if (ESIFHDR_GET_MAJOR(header->version) == 2) {
		char name[ESIFDV_NAME_LEN + 1] = { 0 };
		char comment[ESIFDV_DESC_LEN + 1] = { 0 };

		if (header->v2.flags & ESIF_SERVICE_CONFIG_COMPRESSED) {
			thd_log_debug("Uncompress GDDV payload\n");
			return handle_compressed_gddv(buf, size, depth);
		}

		strncpy(name, header->v2.segmentid, sizeof(name) - 1);
		strncpy(comment, header->v2.comment, sizeof(comment) - 1);
		name[sizeof(name) - 1] = '\0';
		comment[sizeof(comment) - 1] = '\0';

		thd_log_debug("DV name: %s\n", name);
		thd_log_debug("DV comment: %s\n", comment);

		thd_log_debug("Got payload of size %d (data length: %d)\n", size, header->v2.payload_size);
		//size = header->v2.payload_size;
	}

	while ((offset + header->headersize) < size) {
		int res;
		int end_offset = 0;

		if (ESIFHDR_GET_MAJOR(header->version) == 2) {
			unsigned short signature;

			signature = *(unsigned short *) (buf + offset);
			if (signature == ESIFDV_ITEM_KEYS_REV0_SIGNATURE) {
				offset += sizeof(unsigned short);
				res = parse_gddv_key(buf + offset, size - offset, &end_offset);
				if (res != THD_SUCCESS)
					return res;
				offset += end_offset;
			} else if (signature == ESIFDV_HEADER_SIGNATURE) {
				thd_log_info("Got subobject in buf %p at %d\n", buf, offset);
				res = parse_gddv(buf + offset, size - offset, &end_offset, depth + 1);
				if (res != THD_SUCCESS)
					return res;

				/* Parse recursively */
				offset += end_offset;
				thd_log_info("Subobject ended at %d of %d\n", offset, size);
			} else {
				thd_log_info("No known signature found 0x%04X\n", *(unsigned short *) (buf + offset));
				return THD_ERROR;
			}
		} else {
			res = parse_gddv_key(buf + offset, size - offset, &end_offset);
			if (res != THD_SUCCESS)
				return res;
			offset += end_offset;
		}
	}

	if (end_offset)
		*end_offset = offset;

	return 0;
}

int cthd_gddv::verify_condition(const struct condition& condition) {
	const char *cond_name;

	if (condition.condition >= Oem0 && condition.condition <= Oem5)
		return 0;
	if (condition.condition >= adaptive_condition(OEM_CONDITION_BASE_ID)
			&& condition.condition < adaptive_condition(SW_OEM_CONDITION_BASE_ID))
		return 0;
	if (condition.condition == Default)
		return 0;
	if (condition.condition == Temperature
			|| condition.condition == Temperature_without_hysteresis
			|| condition.condition == (adaptive_condition) 0) {
		return 0;
	}
#ifndef ANDROID
	if (condition.condition == Lid_state && has_input_switch(SW_LID))
		return 0;
	if (condition.condition == Power_source && upower_client != nullptr)
		return 0;
#endif
	if (condition.condition == Workload)
		return 0;
	/* Evaluated as stationary, see evaluate_condition() */
	if (condition.condition == Motion)
		return 0;
	if (condition.condition == Platform_type)
		return 0;
	if (condition.condition == Power_slider)
		return 0;
	if (condition.condition == OS_type)
		return 0;

	/*
	 * Software-OEM conditions are set at runtime by OEM software through
	 * the DPTF/ESIF interface, which has no equivalent on Linux, so they
	 * can never be satisfied here. Don't fail verify_conditions() for
	 * them: that would change engine startup behavior (unsupported
	 * condition fallback). They are simply excluded from the ODVP
	 * mapping, so evaluation fails quietly and the containing condition
	 * set never matches - the same outcome as when they were misread as
	 * ODVP variables, without the per-poll odvpN read errors.
	 */
	if (condition.condition >= adaptive_condition(SW_OEM_CONDITION_BASE_ID)
			&& condition.condition < adaptive_condition(PARTICIPANT_CONDITION_BASE_ID)) {
		thd_log_info(
				"Software-OEM condition %" PRIu64
				" (SwOem%" PRIu64 ") is set by OEM software via DPTF, not available on Linux; the condition set using it will never match\n",
				condition.condition,
				condition.condition - SW_OEM_CONDITION_BASE_ID);
		return 0;
	}

	if ( condition.condition >=  ARRAY_SIZE(condition_names))
		cond_name = "UNKNOWN";
	else
		cond_name = condition_names[condition.condition];
	thd_log_info("Unsupported condition %" PRIu64 " (%s)\n", condition.condition, cond_name);

	return THD_ERROR;
}

int cthd_gddv::verify_conditions() {
	int result = 0;
	for (int i = 0; i < (int) conditions.size(); i++) {
		for (int j = 0; j < (int) conditions[i].size(); j++) {
			if (verify_condition(conditions[i][j]))
				result = THD_ERROR;
		}
	}

	if (result != 0)
		thd_log_info("Unsupported conditions are present\n");

	return result;
}

/*
 * Start the sensors that temperature conditions depend on, see
 * cthd_sensor::start_idle_sensor(). A sensor that stays at 0 C never matches a
 * "greater or equal" condition, so the targets behind it are never used. The
 * alert is the lowest temperature the conditions compare the sensor with.
 */
void cthd_gddv::start_idle_sensors() {
	std::map<cthd_sensor*, int> alerts;

	auto collect = [&](const std::vector<std::vector<struct condition>>& conds) {
		for (const auto& condition_set : conds) {
			for (const auto& condition : condition_set) {
				if (condition.condition != Temperature
						&& condition.condition
								!= Temperature_without_hysteresis)
					continue;

				size_t pos = condition.device.find_last_of('.');
				std::string name =
						pos == std::string::npos ?
								condition.device :
								condition.device.substr(pos + 1);

				cthd_sensor *sensor = thd_engine->search_sensor(
						thd_engine->cpu_participant_name(name, true));
				// Decikelvin, limited to 0-150 C as the table is untrusted
				if (!sensor || condition.argument <= 2732
						|| condition.argument > 4232)
					continue;

				int temp = ((int) condition.argument - 2732) * 100;
				auto it = alerts.emplace(sensor, temp).first;
				it->second = std::min(it->second, temp);
			}
		}
	};

	collect(conditions);
	for (const auto& sub_policy : sub_policies)
		collect(sub_policy.conditions);

	for (const auto& alert : alerts)
		alert.first->start_idle_sensor(alert.second);
}

int cthd_gddv::compare_condition(const struct condition& condition,
		int value) {

	if (thd_engine && thd_engine->debug_mode_on()) {
		if (condition.condition < ARRAY_SIZE(condition_names)) {
			std::string cond_name, comp_str;

			cond_name = condition_names[condition.condition];
			if (condition.comparison < ARRAY_SIZE(comp_strs)) {
				comp_str = comp_strs[condition.comparison];
				thd_log_debug(
						"compare condition [%s] comparison [%s] value [%d]\n",
						cond_name.c_str(), comp_str.c_str(), value);
			} else {
				thd_log_debug(
						"compare condition [%s] comparison [%" PRIu64 "] value [%d]\n",
						cond_name.c_str(), condition.comparison, value);
			}
		} else {
			thd_log_debug("compare condition %" PRIu64 " value %d\n",
					condition.comparison, value);
		}
	}

	switch (condition.comparison) {
	case ADAPTIVE_EQUAL:
		if (value == condition.argument)
			return THD_SUCCESS;
		else
			return THD_ERROR;
		break;
	case ADAPTIVE_LESSER_OR_EQUAL:
		if (value <= condition.argument)
			return THD_SUCCESS;
		else
			return THD_ERROR;
		break;
	case ADAPTIVE_GREATER_OR_EQUAL:
		if (value >= condition.argument)
			return THD_SUCCESS;
		else
			return THD_ERROR;
		break;
	case ADAPTIVE_NOT_EQUAL:
	    if (value != condition.argument)
			return THD_SUCCESS;
		else
		    return THD_ERROR;
        break;
	default:
		return THD_ERROR;
	}
}

int cthd_gddv::compare_time(const struct condition& condition) {
	time_t now = thd_interval_sec();

	if (!now)
		return THD_ERROR;
	int elapsed = now - condition.state_entry_time;

	switch (condition.time_comparison) {
	case ADAPTIVE_EQUAL:
		if (elapsed == condition.time)
			return THD_SUCCESS;
		else
			return THD_ERROR;
		break;
	case ADAPTIVE_LESSER_OR_EQUAL:
		if (elapsed <= condition.time)
			return THD_SUCCESS;
		else
			return THD_ERROR;
		break;
	case ADAPTIVE_GREATER_OR_EQUAL:
		if (elapsed >= condition.time)
			return THD_SUCCESS;
		else
			return THD_ERROR;
		break;
	case ADAPTIVE_NOT_EQUAL:
	    if (elapsed != condition.time)
			return THD_SUCCESS;
		else
		    return THD_ERROR;
		break;
	default:
		return THD_ERROR;
	}
}

/*
 * Evaluate odvp<index> as value instead of reading it from the firmware,
 * until cleared: lets OEM conditions be tried (D-Bus SetOemCondition).
 */
int cthd_gddv::set_oem_override(int index, int value) {
	if (index < 0 || index > max_oem_index)
		return THD_ERROR;

	oem_overrides[index] = value;
	thd_log_info("OEM condition odvp%d simulated as %d\n", index, value);

	return THD_SUCCESS;
}

void cthd_gddv::clear_oem_overrides() {
	if (!oem_overrides.empty())
		thd_log_info("OEM conditions read from the firmware again\n");
	oem_overrides.clear();
}

int cthd_gddv::evaluate_oem_condition(const struct condition& condition) {
	csys_fs sysfs(int3400_base_path);
	int oem_condition = -1;

	if (condition.condition >= Oem0 && condition.condition <= Oem5)
		oem_condition = (int) condition.condition - Oem0;
	else if (condition.condition >= (adaptive_condition) OEM_CONDITION_BASE_ID
			&& condition.condition < (adaptive_condition) SW_OEM_CONDITION_BASE_ID)
		oem_condition = (int) condition.condition - OEM_CONDITION_BASE_ID + 6;

	if (oem_condition != -1) {
		auto simulated = oem_overrides.find(oem_condition);
		if (simulated != oem_overrides.end())
			return compare_condition(condition, simulated->second);

		std::string filename = "odvp" + std::to_string(oem_condition);
		int value;
		if (sysfs.read(filename, &value) < 0) {
			thd_log_error("Unable to read %s\n", filename.c_str());
			return THD_ERROR;
		}

		return compare_condition(condition, value);
	}

	return THD_ERROR;
}

/*
 * Hysteresis of a Temperature condition (Temperature_without_hysteresis has
 * none), millicelsius: once matched, a "greater or equal" condition stays
 * matched until the temperature is this much below its argument, a "lesser
 * or equal" one until it is this much above. Without it a temperature at
 * the argument switches the adaptive target, and with it the tables, on
 * every small change. 2 C, the hysteresis the platform sensors report.
 */
#define TEMPERATURE_CONDITION_HYST	2000

int cthd_gddv::evaluate_temperature_condition(
		struct condition &condition) {
	std::string sensor_name;

	if (condition.ignore_condition)
		return THD_ERROR;

	size_t pos = condition.device.find_last_of('.');
	if (pos == std::string::npos)
		sensor_name = condition.device;
	else
		sensor_name = condition.device.substr(pos + 1);

	sensor_name = thd_engine->cpu_participant_name(sensor_name, true);
	cthd_sensor *sensor = thd_engine->search_sensor(sensor_name);
	if (!sensor) {
		thd_log_info("Unable to find a sensor for %s\n",
				condition.device.c_str());
		condition.ignore_condition = 1;
		return THD_ERROR;
	}

	int value = sensor->read_temperature();

	if (condition.condition == Temperature && condition.temp_matched) {
		if (condition.comparison == ADAPTIVE_GREATER_OR_EQUAL)
			value += TEMPERATURE_CONDITION_HYST;
		else if (condition.comparison == ADAPTIVE_LESSER_OR_EQUAL)
			value -= TEMPERATURE_CONDITION_HYST;
	}

	// Conditions are specified in decikelvin, temperatures are in
	// millicelsius.
	value = value / 100 + 2732;
	int ret = compare_condition(condition, value);

	condition.temp_matched = (ret == THD_SUCCESS);

	return ret;
}

#ifdef ANDROID
int cthd_gddv::evaluate_lid_condition(const struct condition& condition) {
        int value = 1;

        return compare_condition(condition, value);
}
#else
int cthd_gddv::evaluate_lid_condition(const struct condition& condition) {
	int value = 1; /* open, if the lid switch went away */
	int lid_closed;

	if (get_input_switch(SW_LID, &lid_closed) == 0)
		value = !lid_closed;

	return compare_condition(condition, value);
}
#endif

int cthd_gddv::evaluate_workload_condition(
		const struct condition& condition) {
	// We don't have a good way to assert workload at the moment, so just
	// default to bursty

	return compare_condition(condition, 3);
}

#ifdef ANDROID
/*
 * Platform Type
 * Clamshell(1)
 * Tablet(2)
 * Other/Invalid(0)
 * */
int cthd_gddv::evaluate_platform_type_condition(
                const struct condition& condition) {
        int value = 2;//Tablet

        return compare_condition(condition, value);
}
#else
int cthd_gddv::evaluate_platform_type_condition(
		const struct condition& condition) {
	int value = 1;
	int tablet;

	if (get_input_switch(SW_TABLET_MODE, &tablet) == 0 && tablet)
		value = 2;

	return compare_condition(condition, value);
}
#endif

int cthd_gddv::evaluate_power_slider_condition(
		const struct condition& condition) {

	return compare_condition(condition, power_slider);
}

#ifdef ANDROID
/*
 *Power Source
 AC(0)
 DC(1)
 Short Term DC(2)
 * */
int cthd_gddv::evaluate_ac_condition(const struct condition& condition) {
        csys_fs cdev_sysfs("/sys/class/power_supply/AC/online");
        int status = 0;
        int value = 0;

        thd_log_debug("evaluate evaluate_ac_condition %" PRIu64 "\n", condition.condition);
        if (cdev_sysfs.exists("")) {
                int ret = cdev_sysfs.read("", &status);
                if (ret < 0)
                    return ret;
                thd_log_debug("evaluate found battery sys status=%d\n",status);
        }
        if (status!=1) {
                value = 1;
        }

        thd_log_debug("evaluate found battery sys value=%d\n",value);
        return compare_condition(condition, value);
}
#else
int cthd_gddv::evaluate_ac_condition(const struct condition& condition) {
	int value = 0;
	bool on_battery = up_client_get_on_battery(upower_client);

	if (on_battery)
		value = 1;

	return compare_condition(condition, value);
}
#endif

int cthd_gddv::evaluate_os_type_condition(const struct condition& condition) {
	/* Match Linux, which is 3 */
        return compare_condition(condition, 3);
}

int cthd_gddv::evaluate_condition(struct condition& condition, int current_matched) {
	int ret = THD_ERROR;

	if (condition.condition == Default)
		return THD_SUCCESS;

	thd_log_debug("evaluate condition.condition %" PRIu64 "\n", condition.condition);

	if (condition.condition == OS_type) {
		ret = evaluate_os_type_condition(condition);
	}

	if ((condition.condition >= Oem0 && condition.condition <= Oem5)
			|| (condition.condition >= (adaptive_condition) OEM_CONDITION_BASE_ID
					&& condition.condition < (adaptive_condition) SW_OEM_CONDITION_BASE_ID))
		ret = evaluate_oem_condition(condition);

	if (condition.condition == Temperature
			|| condition.condition == Temperature_without_hysteresis
			|| condition.condition == (adaptive_condition) 0) {
		ret = evaluate_temperature_condition(condition);
	}

	if (condition.condition == Lid_state) {
		ret = evaluate_lid_condition(condition);
	}

	if (condition.condition == Power_source) {
		ret = evaluate_ac_condition(condition);
	}

	if (condition.condition == Workload) {
		ret = evaluate_workload_condition(condition);
	}

	if (condition.condition == Platform_type) {
		ret = evaluate_platform_type_condition(condition);
	}

	if (condition.condition == Power_slider) {
		ret = evaluate_power_slider_condition(condition);
	}

	if (condition.condition == Motion) {
		thd_log_debug("Match motion == 0 :%d\n", condition.argument);
		if (condition.argument == 0)
			ret = THD_SUCCESS;
	}

	if (!ret) {
		// After a target is matched, periodically when the condition set
		// is periodically checked, because of time component it will fail
		// first and then match. This will result in switch of target
		// back and forth, so don't check time for the current target
		if (condition.target == current_matched)
			return ret;

		if (condition.time) {
			thd_log_debug("time condition matched %jd\n", (intmax_t)condition.state_entry_time);
			if (condition.state_entry_time == 0) {
				condition.state_entry_time = thd_interval_sec();
				return THD_ERROR;
			} else {
				ret = compare_time(condition);
				thd_log_debug("compare time output %d\n", ret);
				if (!ret)
					condition.state_entry_time = 0;
			}
		}
	} else {
		condition.state_entry_time = 0;
	}

	return ret;
}

int cthd_gddv::evaluate_condition_set(
		std::vector<struct condition>& condition_set, int current_matched) {
	for (int i = 0; i < (int) condition_set.size(); i++) {
		thd_log_debug("evaluate condition.condition at index %d\n", i);
		if (evaluate_condition(condition_set[i], current_matched) != 0)
			return THD_ERROR;
	}
	return THD_SUCCESS;
}

int cthd_gddv::evaluate_conditions_table(
		std::vector<std::vector<struct condition>>& conds,
		int& current_matched) {
	int target = -1;

	for (int i = 0; i < (int) conds.size(); i++) {
		if (conds[i].empty())
			continue;
		thd_log_debug("evaluate condition set %d\n", i);
		if (evaluate_condition_set(conds[i], current_matched) == THD_SUCCESS) {
			target = conds[i][0].target;
			thd_log_debug("Condition Set matched:%d target:%d\n", i, target);
			current_matched = target;
			break;
		}
	}

	return target;
}

int cthd_gddv::evaluate_conditions() {
	return evaluate_conditions_table(conditions, current_target_matched);
}

int cthd_gddv::evaluate_sub_policy(struct adaptive_sub_policy& policy) {
	return evaluate_conditions_table(policy.conditions,
			policy.current_target_matched);
}

struct psvt* cthd_gddv::find_psvt(const std::string& name) {
	for (int i = 0; i < (int) psvts.size(); i++) {
		if (!thd_strcasecmp_n(psvts[i].name.c_str(), name.c_str())) {
			return &psvts[i];
		}
	}

	return nullptr;
}

struct itmt* cthd_gddv::find_itmt(const std::string& name) {
	for (int i = 0; i < (int) itmts.size(); i++) {
		int matched;

		if (itmts[i].version == 3) {
			matched = thd_engine->search_idsp("4215267F-F429-4776-9D84-D6C5992848A4");
			if (matched != THD_SUCCESS) {
				thd_log_info("Found version == 3; but no IDSP support\n");
				continue;
			}
		} else if (itmts[i].version < 3) {
			matched = thd_engine->search_idsp("6BD40D2D-98AA-A44B-1A92-D22BDE3117F1");
			if (matched != THD_SUCCESS) {
				thd_log_info("Found version < 3; but no IDSP support\n");
				continue;
			}
		}

		if (!thd_strcasecmp_n(itmts[i].name.c_str(), name.c_str())) {
			return &itmts[i];
		}
	}

	return nullptr;
}

#define MAX_PL_LIMIT	500000 // in mW

int cthd_gddv::find_agressive_target() {
	int max_pl1_max = 0;
	int max_target_id = -1;

	for (int i = 0; i < (int) targets.size(); i++) {
		if (targets[i].code != "PL1MAX" && targets[i].code != "PL1PowerLimit")
			continue;

		// Use utility function for validated parsing
		// Value will be multiplied by 1000 in set_adaptive_target()
		int argument;
		if (parse_int_value(targets[i].argument, &argument, 0, MAX_PL_LIMIT) != 0) {
			thd_log_warn("Invalid power limit for target:%s value:%s\n",
					targets[i].code.c_str(), targets[i].argument.c_str());
			continue;
		}

		thd_log_info("target:%s %d\n", targets[i].code.c_str(), argument);

		if (max_pl1_max < argument) {
			max_pl1_max = argument;
			max_target_id = i;
		}
	}

	return max_target_id;
}

#ifndef ANDROID
void cthd_gddv::update_power_slider()
{
	g_autoptr(GVariant) active_profile_v = nullptr;

	active_profile_v = g_dbus_proxy_get_cached_property (power_profiles_daemon, "ActiveProfile");
	if (active_profile_v && g_variant_is_of_type (active_profile_v, G_VARIANT_TYPE_STRING)) {
		const char *active_profile = g_variant_get_string (active_profile_v, nullptr);

		if (thd_strcmp_n(active_profile, "power-saver") == 0)
			power_slider = 25; /* battery saver */
		else if (thd_strcmp_n(active_profile, "balanced") == 0)
			power_slider = 75; /* better performance */
		else if (thd_strcmp_n(active_profile, "performance") == 0)
			power_slider = 100; /* best performance */
		else
			power_slider = 75;
	} else {
		power_slider = 75;
	}

	thd_log_info("Power slider is now set to %d\n", power_slider);
}

static void power_profiles_changed_cb(cthd_gddv *gddv)
{
	gddv->update_power_slider();
}
#endif

#ifndef ANDROID
static int is_event_device(const struct dirent *dir) {
	return strncmp("event", dir->d_name, 5) == 0;
}

/* How often to look for switch devices that appeared after startup */
#define INPUT_SWITCH_RESCAN_SEC	30

/*
 * Seconds from a monotonic clock, so a wall-clock step (e.g. NTP fixing a
 * wrong RTC at boot) can't stall or hurry the rescan.
 */
static time_t input_switch_now() {
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts))
		return 0;

	return ts.tv_sec;
}

/*
 * Track every input device with a lid or tablet-mode switch. A laptop can
 * have several tablet-mode switches, and some only appear on the first
 * switch event (e.g. "Intel HID switches"), so this is called again
 * periodically. The switch capabilities are read from sysfs, so other
 * input devices such as touchscreens are not opened (and powered up).
 */
void cthd_gddv::scan_input_switches() {
	struct dirent **namelist = nullptr;
	int i, ndev;

	input_switches_scanned = input_switch_now();

	ndev = scandir("/dev/input", &namelist, is_event_device, versionsort);
	if (ndev == -1) {
		thd_log_info("Didn't find input devices\n");
		return;
	}

	for (i = 0; i < ndev; i++) {
		std::string name = namelist[i]->d_name;
		std::string node = "/dev/input/" + name;
		std::string caps_path = "/sys/class/input/" + name
				+ "/device/capabilities/sw";
		struct libevdev *dev = nullptr;
		unsigned long caps = 0;
		bool known = false;
		FILE *caps_file;
		int fd;

		free(namelist[i]);

		for (auto &sw : input_switches)
			if (sw.node == node)
				known = true;
		if (known)
			continue;

		caps_file = fopen(caps_path.c_str(), "r");
		if (!caps_file)
			continue;
		/* The EV_SW bitmap fits in one word (SW_MAX is 0x10) */
		if (fscanf(caps_file, "%lx", &caps) != 1)
			caps = 0;
		fclose(caps_file);
		if (!(caps & ((1UL << SW_LID) | (1UL << SW_TABLET_MODE))))
			continue;

		fd = open(node.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		if (libevdev_new_from_fd(fd, &dev)) {
			close(fd);
			continue;
		}

		thd_log_info("Using switch input device \"%s\" (%s)\n",
				libevdev_get_name(dev), node.c_str());
		input_switches.push_back({ node, dev });
	}

	free(namelist);
}

/*
 * Read all pending events so libevdev's state is current. Returns false if
 * the device is gone: libevdev_has_event_pending() keeps reporting an event
 * on a removed device (POLLHUP) while libevdev_next_event() fails with
 * -ENODEV, so the caller must stop using the device.
 */
bool cthd_gddv::drain_input_events(struct libevdev *dev) {
	struct input_event ev;
	int rc;

	while (libevdev_has_event_pending(dev) > 0) {
		rc = libevdev_next_event(dev, LIBEVDEV_READ_FLAG_NORMAL, &ev);
		if (rc == -EAGAIN)
			break;
		if (rc < 0)
			return false;
	}

	return true;
}

void cthd_gddv::release_input_switch(size_t index) {
	struct libevdev *dev = input_switches[index].dev;

	thd_log_info("Input device \"%s\" is gone, no longer using it\n",
			libevdev_get_name(dev));

	close(libevdev_get_fd(dev));
	libevdev_free(dev);
	input_switches.erase(input_switches.begin() + index);
}

bool cthd_gddv::has_input_switch(unsigned int code) const {
	for (auto &sw : input_switches)
		if (libevdev_has_event_code(sw.dev, EV_SW, code))
			return true;

	return false;
}

/*
 * Get the state of switch @code: set if any device reports it set.
 * Returns -ENODEV if no device has that switch.
 *
 * Some drivers report SW_TABLET_MODE set on laptops that can't fold, so
 * one such device forces tablet mode. Log when devices disagree, once
 * per change, to make that visible.
 */
int cthd_gddv::get_input_switch(unsigned int code, int *value) {
	int found = 0, set = 0;
	unsigned long bit = 1UL << code;

	if (input_switch_now() - input_switches_scanned >= INPUT_SWITCH_RESCAN_SEC)
		scan_input_switches();

	*value = 0;
	for (size_t i = input_switches.size(); i-- > 0;) {
		struct libevdev *dev = input_switches[i].dev;

		if (!libevdev_has_event_code(dev, EV_SW, code))
			continue;
		if (!drain_input_events(dev)) {
			release_input_switch(i);
			continue;
		}

		++found;
		if (libevdev_get_event_value(dev, EV_SW, code))
			++set;
	}

	*value = set ? 1 : 0;

	if (set && set != found) {
		if (!(input_switch_mismatch & bit)) {
			thd_log_info("Switch %s: %d of %d input devices report it set, using set\n",
					libevdev_event_code_get_name(EV_SW, code), set, found);
			for (auto &sw : input_switches)
				if (libevdev_has_event_code(sw.dev, EV_SW, code))
					thd_log_info("  \"%s\" (%s): %d\n", libevdev_get_name(sw.dev),
							sw.node.c_str(),
							libevdev_get_event_value(sw.dev, EV_SW, code));
			input_switch_mismatch |= bit;
		}
	} else {
		input_switch_mismatch &= ~bit;
	}

	return found ? 0 : -ENODEV;
}
#endif


// From
// https://elixir.bootlin.com/linux/v6.19.8/source/tools/pcmcia/crc32hash.c

unsigned int cthd_gddv::crc32(char const *p, unsigned int len)
{
	int i;
	unsigned int crc = 0;
	while (len--) {
		crc ^= *p++;
		for (i = 0; i < 8; i++)
			crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
	}
	return crc;
}

int cthd_gddv::format_dv_filename(std::stringstream& file_name)
{
	std::string sys_vendor;
	std::ifstream product_sys_vendor("/sys/class/dmi/id/sys_vendor");
	if (!product_sys_vendor || !getline(product_sys_vendor, sys_vendor)) {
		thd_log_info("Can't read sys_vendor\n");
		return THD_ERROR;
	}

	std::string product_name;
	std::ifstream product_product_name("/sys/class/dmi/id/product_name");
	if (!product_product_name || !getline(product_product_name, product_name)) {
		thd_log_info("Can't read product_name\n");
		return THD_ERROR;
	}

	std::string product_family;
	std::ifstream product_product_family("/sys/class/dmi/id/product_family");
	if (!product_product_family || !getline(product_product_family, product_family)) {
		thd_log_info("Can't read product_family\n");
		return THD_ERROR;
	}

	std::string product_sku;
	std::ifstream product_product_sku("/sys/class/dmi/id/product_sku");
	if (!product_product_sku || !getline(product_product_sku, product_sku)) {
		thd_log_info("Can't read product_sku\n");
		return THD_ERROR;
	}

	//format:
	// dtt_data_vault_${SYS_VENDOR_CRC32}_${PRODUCT_FAMILY_CRC32}_${PRODUCT_NAME_CRC32}_${PRODUCT_SKU_CRC32}.bin
	file_name << "/lib/firmware/intel/dtt/dtt_data_vault_" << crc32(sys_vendor.c_str(), sys_vendor.length()) << "_" <<
		crc32(product_family.c_str(), product_family.length()) << "_" <<
		crc32(product_name.c_str(), product_name.length()) << "_" <<
		crc32(product_sku.c_str(), product_sku.length()) << ".bin";

	thd_log_info("Look for File name:%s\n", file_name.str().c_str());

	return THD_SUCCESS;
}

// Load a data_vault file from file system.
// Two formats are supported:
// 	data_vault.hex
// 		from "od -x" output from sysfs folder for gddv_dump
//	data_vault.bin
//		Binary as is.
// This is for test only and hence conditionally compiled
// This file is stored at TDCONFDIR

/* As large as a decompressed vault may be: an uncompressed vault file
 * holds as much as a compressed one does after decompression */
#define MAX_GDDV_FILE_SIZE	MAX_DATA_VAULT_SIZE

std::unique_ptr<char[]> cthd_gddv::gddv_load(size_t *size)
{
	*size = 0;

	if (thd_engine->check_feature(DATA_VAULT_FS) == 0) {
		thd_log_debug("Data vault filesystem loading is not allowed by config\n");
		return {};
	}

	std::stringstream file_name_str;
	std::unique_ptr<char[]> data_buffer(new char[MAX_GDDV_FILE_SIZE]);
	if (!data_buffer) {
		thd_log_error("Unable to allocate memory for GDDV file load");
		return {};
	}

#ifdef GDDV_LOAD_FROM_FILE
	std::string dir_name = TDCONFDIR;
	ssize_t line_size;
	char *line_buffer = nullptr;
	size_t line_buffer_size = 0;
	size_t data_buffer_index = 0;
	FILE *fp;

	file_name_str << dir_name << "/data_vault.hex";

	fp = fopen(file_name_str.str().c_str(), "r");
	if (!fp) {
		*size = 0;
		return {};
	}

	thd_log_debug("Found data_vault %s\n", file_name_str.str().c_str());

	line_size = getline(&line_buffer, &line_buffer_size, fp);

	while (line_size >= 0) {
		char s[2] = " ";
		char *token;

		/* get the first token */
		token = strtok(line_buffer, s);
		if (!token) {
			break;
		}

		while (token != NULL) {
			if (data_buffer_index >= MAX_GDDV_FILE_SIZE)
				break;

			token = strtok(NULL, s);
			if (token) {
				int byte;

				sscanf(token, "%x", &byte);
				data_buffer[data_buffer_index++] = byte & 0xff;
				data_buffer[data_buffer_index++] = (byte & 0xff00) >> 8;
			}
		}

		line_size = getline(&line_buffer, &line_buffer_size, fp);
	}

	free(line_buffer);

	fclose(fp);

	*size = data_buffer_index;
	return data_buffer;
#endif

	if (format_dv_filename(file_name_str) == THD_ERROR)
		return {};

	int fd = open(file_name_str.str().c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		if (errno == ELOOP) {
			thd_log_warn("Config file %s is a symlink\n",
					file_name_str.str().c_str());
		} else {
			thd_log_info("Could not open file %s: %s\n",
					file_name_str.str().c_str(), strerror(errno));
		}
		return {};
	}

	struct stat file_stat;
	if (fstat(fd, &file_stat) == -1) {
		thd_log_warn("Could not stat opened file %s: %s\n",
				file_name_str.str().c_str(), strerror(errno));
		close(fd);
		return {};
	}

	// Verify file is owned by root and not writable by group/others
	if (file_stat.st_uid != 0) {
		thd_log_info("Config file %s is not owned by root\n", file_name_str.str().c_str());
		close(fd);
		return {};
	}

	if (file_stat.st_mode & (S_IWGRP | S_IWOTH)) {
		thd_log_info("Config file %s is group, other writable\n", file_name_str.str().c_str());
		close(fd);
		return {};
	}

	// Verify it's a regular file (not device, FIFO, etc.)
	if (!S_ISREG(file_stat.st_mode)) {
		thd_log_warn("Config file %s is not a regular file\n", file_name_str.str().c_str());
		close(fd);
		return {};
	}

	size_t _size = file_stat.st_size;
	if (_size == 0 || _size > MAX_GDDV_FILE_SIZE) {
		thd_log_debug("GDDV data vault has invalid size: %zu\n", _size);
		close(fd);
		return {};
	}

	thd_log_debug("Found data vault file %s of size %zu\n", file_name_str.str().c_str(), _size);

	// Read from the already-opened and validated file descriptor
	// Loop to handle partial reads (POSIX read() may return short reads)
	size_t total_read = 0;
	while (total_read < _size) {
		ssize_t n = ::read(fd, data_buffer.get() + total_read, _size - total_read);
		if (n < 0) {
			if (errno == EINTR) {
				continue;  // Interrupted by signal, retry
			}
			thd_log_warn("Read error loading GDDV: %s\n", strerror(errno));
			close(fd);
			return {};
		}
		if (n == 0) {
			// EOF reached before reading full file
			thd_log_warn("Unexpected EOF loading GDDV, read %zu of %zu bytes\n", total_read, _size);
			close(fd);
			return {};
		}
		total_read += n;
	}
	close(fd);

	*size = _size;

	return data_buffer;
}

int cthd_gddv::gddv_init(std::string& base_path) {
	csys_fs sysfs("");
	size_t size;

	int3400_base_path = base_path;

	std::unique_ptr<char[]> buf = gddv_load(&size);
	if (size > 0) {
		thd_log_info("Loading data vault from a file\n");
		goto skip_load;
	}

	if (sysfs.read(int3400_base_path + "firmware_node/path",
			int3400_path) < 0) {
		thd_log_debug("Unable to locate INT3400 firmware path\n");
		return THD_ERROR;
	}

	size = sysfs.size(int3400_base_path + "data_vault");
	if (size == 0) {
		thd_log_debug("Unable to open GDDV data vault\n");
		return THD_ERROR;
	}

	buf.reset(new char[size]);
	if (!buf) {
		thd_log_error("Unable to allocate memory for GDDV");
		return THD_FATAL_ERROR;
	}

	if (sysfs.read(int3400_base_path + "data_vault", buf.get(), size)
			< int(size)) {
		thd_log_debug("Unable to read GDDV data vault\n");
		return THD_FATAL_ERROR;
	}

skip_load:
	try {
		if (parse_gddv(buf.get(), size, nullptr, 0)) {
			thd_log_debug("Unable to parse GDDV\n");
			return THD_FATAL_ERROR;
		}

		finalize_dynamic_policies();
		merge_appc();

		dump_ppcc();
		dump_psvt();
		dump_itmt();
		dump_apat();
		dump_apct();
		dump_dynamic_policies();
		dump_idsps();
		dump_trips();
		dump_vsct();
		dump_vspt();
	} catch (std::exception &e) {
		thd_log_warn("%s\n", e.what());
		return THD_FATAL_ERROR;
	}

#ifndef ANDROID
	scan_input_switches();

	upower_client = up_client_new();
	if (!upower_client) {
		thd_log_info("Unable to connect to upower\n");
		/* But continue to work */
	}

	g_autoptr(GDBusConnection) bus = nullptr;

	bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, nullptr, nullptr);
	if (bus) {
		power_profiles_daemon = g_dbus_proxy_new_sync (bus,
							       G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START,
							       nullptr,
							       "net.hadess.PowerProfiles",
							       "/net/hadess/PowerProfiles",
							       "net.hadess.PowerProfiles",
							       nullptr,
							       nullptr);

		if (power_profiles_daemon) {
			g_signal_connect_swapped (power_profiles_daemon,
						  "g-properties-changed",
						  (GCallback) power_profiles_changed_cb,
						  this);
			power_profiles_changed_cb(this);
		} else {
			thd_log_info("Could not setup DBus watch for power-profiles-daemon");
		}
	}
#endif

	return THD_SUCCESS;
}

void cthd_gddv::gddv_free(void)
{
	destroy_dynamic_sources();
}
