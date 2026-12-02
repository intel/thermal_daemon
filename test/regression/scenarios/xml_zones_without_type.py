"""thermal-conf.xml: two zones without a Type stay two zones.

Neither zone has a Type. The first: passive trip on SEN1 at 50 C,
cooling device gen_test. The second: passive trip on SEN2 at 50 C,
cooling device intel_powerclamp. Both were looked up by the empty
Type, so the second zone's trips went into the first one, where its
passive trip replaced the SEN1 trip.

  1. SEN1 60 C: gen_test is throttled to its maximum state.
  2. SEN1 45 C, SEN2 60 C: gen_test is released, intel_powerclamp is
     throttled.
  3. SIGTERM: exit status 0.
"""

CONFIG = """<?xml version="1.0"?>
<ThermalConfiguration>
<Platform>
	<Name>two zones without a Type</Name>
	<ProductName>*</ProductName>
	<Preference>QUIET</Preference>
	<CoolingDevices>
		<CoolingDevice>
			<Type>gen_test</Type>
			<Path>/sys/kernel/thermald_test/gen_cdev</Path>
			<MinState>0</MinState>
			<MaxState>10</MaxState>
			<IncDecStep>2</IncDecStep>
			<ReadBack>1</ReadBack>
		</CoolingDevice>
	</CoolingDevices>
	<ThermalZones>
		<ThermalZone>
			<TripPoints>
				<TripPoint>
					<SensorType>SEN1</SensorType>
					<Temperature>50000</Temperature>
					<Hyst>2000</Hyst>
					<type>passive</type>
					<CoolingDevice>
						<type>gen_test</type>
					</CoolingDevice>
				</TripPoint>
			</TripPoints>
		</ThermalZone>
		<ThermalZone>
			<TripPoints>
				<TripPoint>
					<SensorType>SEN2</SensorType>
					<Temperature>50000</Temperature>
					<Hyst>2000</Hyst>
					<type>passive</type>
					<CoolingDevice>
						<type>intel_powerclamp</type>
					</CoolingDevice>
				</TripPoint>
			</TripPoints>
		</ThermalZone>
	</ThermalZones>
</Platform>
</ThermalConfiguration>
"""

PLATFORM = {
    "zones": ["SEN1", "SEN2"],
    "initial_temps": {"SEN1": 40, "SEN2": 40},
    "cdevs": ["intel_powerclamp"],
    "thermald_args": ["--ignore-cpuid-check", "--ignore-default-control",
                      "--config-file=/etc/thermald/thermal-conf.xml"],
    "conf_files": {"thermal-conf.xml": CONFIG},
}


def state(g):
    return "gen_cdev %d, powerclamp %d" % (
        g.gen_cdev(), g.cdev_state("intel_powerclamp"))


def run(g):
    g.wait_ready()
    g.set_temp("SEN1", 60)
    g.wait_until(lambda: g.gen_cdev() == 10, 60,
                 lambda: "SEN1 60 C: gen_test at its maximum: " + state(g))

    g.set_temp("SEN1", 45)
    g.set_temp("SEN2", 60)
    g.wait_until(lambda: g.gen_cdev() == 0
                 and g.cdev_state("intel_powerclamp") > 0, 60,
                 lambda: "SEN2 60 C: gen_test released, powerclamp "
                 "throttled: " + state(g))

    status = g.stop_thermald()
    g.check(status == 0, "exit status %s" % status)
