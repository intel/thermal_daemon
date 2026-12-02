"""A trip with a sampling period keeps acting after the wall clock is set
back.

One passive trip at 50 C on SEN1 steps gen_test (states 0-1000, step 1)
with a SamplingPeriod of 2 s while SEN1 is above it. The sampling period
must not count wall clock time: set back an hour, the trip must not stop
acting for that hour.

  1. 60 C: gen_cdev rises.
  2. Wall clock set back 3600 s: gen_cdev rises by 2 more within 20 s.
  3. SIGTERM: exit status 0.
"""

CONFIG = """<?xml version="1.0"?>
<ThermalConfiguration>
<Platform>
	<Name>sampling period clock test</Name>
	<ProductName>*</ProductName>
	<Preference>QUIET</Preference>
	<CoolingDevices>
		<CoolingDevice>
			<Type>gen_test</Type>
			<Path>/sys/kernel/thermald_test/gen_cdev</Path>
			<MinState>0</MinState>
			<MaxState>1000</MaxState>
			<IncDecStep>1</IncDecStep>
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
						<SamplingPeriod>2</SamplingPeriod>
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
    g.wait_until(lambda: g.gen_cdev() >= 2, 30,
                 lambda: "gen_cdev rises above the trip: %d" % g.gen_cdev())

    g.step_wall_clock(-3600)
    start = g.gen_cdev()
    g.wait_until(lambda: g.gen_cdev() >= start + 2, 20,
                 lambda: "gen_cdev rises after the clock step: %d, was %d"
                 % (g.gen_cdev(), start))

    status = g.stop_thermald()
    g.check(status == 0, "exit status %s" % status)
