include $(GLIB_MAKEFILE)

if ENABLE_DOC
DOC_SUBDIR = docs
endif

SUBDIRS = . $(DOC_SUBDIR) data
DIST_SUBDIRS = . docs data

ACLOCAL_AMFLAGS =

# Global C Flags
AM_CFLAGS = ${GLIB_CFLAGS}
AM_CXXFLAGS = \
	$(GLIB_CFLAGS) \
	$(XML_CFLAGS) \
	$(UPOWER_CFLAGS) \
	$(EVDEV_CFLAGS) \
	-DTDRUNDIR=\"$(tdrundir)\" \
	-DTDCONFDIR=\"$(tdconfdir)\" \
	-DTDLOCALDATADIR=\"$(tdlocaldatadir)\" \
	-DTDDATADIR=\"$(tddatadir)\" \
	$(CXXFLAGS) \
	-I src

EXTRA_DIST=Makefile.glib \
	thermald.pc.in \
	DEVELOPER.md \
	test/unit/test_ideapad_dytc.cpp

# Programs to build
sbin_PROGRAMS = thermald

# Evaluate Table Application
thermald_CPPFLAGS = \
	-I@top_srcdir@/src \
	-DTDLOCALEDIR=\"$(datadir)/locale\" \
	-DGLIB_SUPPORT

thermald_includedir = @top_srcdir@
thermald_LDADD = \
	$(GLIB_LIBS) \
	$(LIBNL_LIBS) \
	$(LIBM) \
	$(LIBDL) \
	$(XML_LIBS) \
	$(UPOWER_LIBS) \
	$(EVDEV_LIBS)


thermald_SOURCES = \
	src/main.cpp \
	src/thd_dbus_interface.cpp \
	src/thd_engine.cpp \
	src/thd_cdev.cpp \
	src/thd_cdev_therm_sys_fs.cpp \
	src/thd_engine_default.cpp \
	src/thd_engine_adaptive.cpp \
	src/thd_sys_fs.cpp \
	src/thd_trip_point.cpp \
	src/thd_zone.cpp \
	src/thd_zone_cpu.cpp \
	src/thd_zone_therm_sys_fs.cpp \
	src/thd_zone_dynamic.cpp \
	src/thd_preference.cpp \
	src/thd_parse.cpp \
	src/thd_sensor.cpp \
	src/thd_sensor_virtual.cpp \
	src/thd_kobj_uevent.cpp \
	src/thd_cdev_order_parser.cpp \
	src/thd_itmt_pid_config.cpp \
	src/thd_cdev_gen_sysfs.cpp \
	src/thd_pid.cpp \
	src/thd_zone_generic.cpp \
	src/thd_cdev_cpufreq.cpp \
	src/thd_cdev_rapl.cpp \
	src/thd_cdev_rapl_restore.cpp \
	src/thd_cdev_intel_pstate_driver.cpp \
	src/thd_rapl_power_meter.cpp \
	src/thd_trt_art_reader.cpp \
	src/thd_cdev_rapl_dram.cpp \
	src/thd_cdev_spel.cpp \
	src/thd_cdev_spel_restore.cpp \
	src/thd_cdev_backlight.cpp \
	src/thd_int3400.cpp \
	src/thd_sensor_rapl_power.cpp \
	src/thd_zone_rapl_power.cpp \
	src/thd_gddv.cpp \
	src/thd_ideapad_dytc.cpp \
	thermald-resource.c \
	src/thd_lzma_dec.cpp \
	src/LzmaDec.c \
	src/thd_platform.cpp \
	src/thd_platform_intel.cpp \
	src/thd_platform_arm.cpp \
	src/thd_util.cpp \
	src/thd_features_parse.cpp

man5_MANS = man/thermal-conf.xml.5
man8_MANS = man/thermald.8

thermald-resource.c: $(top_srcdir)/thermald-resource.gresource.xml \
		$(top_srcdir)/src/thd_dbus_interface.xml
	$(AM_V_GEN) glib-compile-resources --generate-source --sourcedir=${top_srcdir} $<

CLEANFILES = $(BUILT_SOURCES)

clang-tidy:
	clang-tidy -extra-arg-before=-xc++ -header-filter= \
		$(filter-out src/7zTypes.h src/LzmaDec.h,$(wildcard src/*.h)) \
		$(filter-out src/LzmaDec.c thermald-resource.c,$(thermald_SOURCES)) \
		-- $(filter-out -Wclobbered,$(AM_CXXFLAGS)) \
		$(thermald_CPPFLAGS) -I .
