"""thermal-conf.xml with two Platforms: the second one doesn't get the
sensors of the first.

The first Platform is for another machine and gives sensor SEN1 a path
that doesn't exist. The second matches any machine: zone "skin" with a
passive trip on SEN1 at 50 C, cooling device gen_test, and no sensors
of its own. Taking the first Platform's sensors moved SEN1 to the
missing path, so the trip never saw SEN1's temperature.

  1. SEN1 60 C: gen_test is throttled to its maximum state.
  2. SEN1 45 C: gen_test is released.
  3. SIGTERM: exit status 0.
"""

CONFIG = """<?xml version="1.0"?>
<ThermalConfiguration>
<Platform>
	<Name>another machine</Name>
	<ProductName>no such machine</ProductName>
	<Preference>QUIET</Preference>
	<ThermalSensors>
		<ThermalSensor>
			<Type>SEN1</Type>
			<Path>/sys/kernel/thermald_test/no_such_sensor</Path>
			<AsyncCapable>0</AsyncCapable>
		</ThermalSensor>
	</ThermalSensors>
</Platform>
<Platform>
	<Name>this machine</Name>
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
			<Type>skin</Type>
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
	</ThermalZones>
</Platform>
</ThermalConfiguration>
"""

PLATFORM = {
    "zones": ["SEN1"],
    "initial_temps": {"SEN1": 40},
    "thermald_args": ["--ignore-cpuid-check", "--ignore-default-control",
                      "--config-file=/etc/thermald/thermal-conf.xml"],
    "conf_files": {"thermal-conf.xml": CONFIG},
}


def run(g):
    g.wait_ready()
    g.set_temp("SEN1", 60)
    g.wait_until(lambda: g.gen_cdev() == 10, 60,
                 lambda: "SEN1 60 C: gen_test at its maximum: gen_cdev %d"
                 % g.gen_cdev())

    g.set_temp("SEN1", 45)
    g.wait_until(lambda: g.gen_cdev() == 0, 60,
                 lambda: "SEN1 45 C: gen_test released: gen_cdev %d"
                 % g.gen_cdev())

    status = g.stop_thermald()
    g.check(status == 0, "exit status %s" % status)
