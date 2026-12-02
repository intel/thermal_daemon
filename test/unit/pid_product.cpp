/* cthd_itmt_pid_config::product_file_part(): DMI product name or SKU -> file name part */
#include "thd_itmt_pid_config.h"
#include <cstdio>
#include <cstdlib>

/* Not assert(): it would check nothing when built with -DNDEBUG */
static void check(const std::string &in, const std::string &want) {
	std::string got = cthd_itmt_pid_config::product_file_part(in);

	if (got != want) {
		fprintf(stderr, "product_file_part(\"%s\") = \"%s\", expected \"%s\"\n",
				in.c_str(), got.c_str(), want.c_str());
		exit(1);
	}
}

int main() {
	check("Dell Pro 5 14 P514260", "Dell-Pro-5-14-P514260");
	check("  Dell Pro 5 14 P514260 \n", "Dell-Pro-5-14-P514260");
	check("Standard PC (i440FX + PIIX, 1996)", "Standard-PC-(i440FX-+-PIIX,-1996)");
	check("21NS0014US", "21NS0014US");
	check("0E1C", "0E1C");
	check("LENOVO_MT_21NS_BU_Think_FM_ThinkPad X1 Carbon Gen 13",
			"LENOVO_MT_21NS_BU_Think_FM_ThinkPad-X1-Carbon-Gen-13");
	check("", "");
	check("   ", "");
	check("../../etc/passwd", "");
	check(".hidden", "");
	check("a/b", "");
	check("tab\there", "");
	check("del\x7f", "");
	check(std::string(128, 'x'), std::string(128, 'x'));
	check(std::string(129, 'x'), "");
	return 0;
}
