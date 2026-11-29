"""An absolute PID on an inverted device must stay inside its trip limits:
TargetMinState 27 W (least cooling), TargetMaxState 20 W (most cooling).
"""

PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 45},
    "rapl": {"pl1_uw": 30000000, "max_uw": 30000000, "demand_uw": 45000000},
    "thermald_args": ["--ignore-default-control",
                      "--config-file=/etc/thermald/thermal-conf.xml"],
    "conf_files": {"thermal-conf.xml": """
<ThermalConfiguration><Platform>
	<Name>Bounded PID</Name>
	<ProductName>*</ProductName><Preference>QUIET</Preference>
	<ThermalZones><ThermalZone><Type>skin</Type>
	<TripPoints><TripPoint>
		<SensorType>SEN2</SensorType><Temperature>48000</Temperature>
		<type>passive</type>
		<CoolingDevice>
			<Type>rapl_controller</Type>
			<TargetMinState>27000000</TargetMinState>
			<TargetMaxState>20000000</TargetMaxState>
			<PidControl><Kp>1000</Kp><Ki>0</Ki><Kd>0</Kd></PidControl>
		</CoolingDevice>
	</TripPoint></TripPoints></ThermalZone></ThermalZones>
</Platform></ThermalConfiguration>"""},
}


def run(g):
    g.wait_ready()
    g.set_temp("SEN2", 49)
    g.wait_until(lambda: g.pl1("msr") < 30, 20, "PID did not throttle")
    high = g.pl1("msr")
    g.set_temp("SEN2", 70)
    g.wait_until(lambda: g.pl1("msr") < high, 20, "PID did not cut further")
    low = g.pl1("msr")
    g.set_temp("SEN2", 45)
    g.wait_until(lambda: g.pl1("msr") == 30, 20, "release to 30 W")
    g.check(high <= 27 and low >= 20,
            "PL1 %g W 1 C over the trip (limit 27 W), %g W 22 C over"
            " (limit 20 W)" % (high, low))
    g.check(g.stop_thermald() == 0, "daemon exit status")
