"""An absolute trip PID with Ki must release PL1 when its trip clears,
not only when the zone drops below its polling trip (43 C).
"""

PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 45},
    "rapl": {"pl1_uw": 30000000, "max_uw": 30000000, "demand_uw": 45000000},
    "thermald_args": ["--ignore-default-control",
                      "--config-file=/etc/thermald/thermal-conf.xml"],
    "conf_files": {"thermal-conf.xml": """
<ThermalConfiguration><Platform>
	<Name>PID release</Name>
	<ProductName>*</ProductName><Preference>QUIET</Preference>
	<ThermalZones><ThermalZone><Type>skin</Type>
	<TripPoints><TripPoint>
		<SensorType>SEN2</SensorType><Temperature>48000</Temperature>
		<type>passive</type>
		<CoolingDevice>
			<Type>rapl_controller</Type>
			<PidControl><Kp>0</Kp><Ki>200</Ki><Kd>0</Kd></PidControl>
		</CoolingDevice>
	</TripPoint></TripPoints></ThermalZone></ThermalZones>
</Platform></ThermalConfiguration>"""},
}


def run(g):
    g.wait_ready()
    g.set_temp("SEN2", 60)
    g.wait_until(lambda: g.pl1("msr") <= 20, 40, "PID did not throttle")
    g.set_temp("SEN2", 44)
    g.hold(lambda: True, 30, "")
    cleared = g.pl1("msr")
    g.set_temp("SEN2", 42)
    g.wait_until(lambda: g.pl1("msr") == 30, 20,
                 "PL1 not restored below the polling trip")
    g.check(cleared == 30,
            "SEN2 4 C below the trip for 30 s: PL1 %g W, 30 W only"
            " below 43 C" % cleared)
    g.check(g.stop_thermald() == 0, "daemon exit status")
