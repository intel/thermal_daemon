"""With CutFromLastLimit, a load far below PL1 is limited by the first cut;
a load up to 1 W below PL1 is still cut from the last limit, also with a
0.1 W PPCC step."""

import time

from platforms import itmt_pid_platform

PLATFORM = itmt_pid_platform("<Kp>25</Kp><Kd>0</Kd><ScaleWithRange>0</ScaleWithRange>"
                             "<SetPointOffset>0</SetPointOffset>"
                             "<BackstopOffset>0</BackstopOffset>"
                             "<CutFromLastLimit>1</CutFromLastLimit>")
PLATFORM["gddv"]["ppcc"]["TCPU.D0"][4] = 100  # PL1 step in mW


def run(g):
    g.wait_ready()
    g.wait_until(lambda: g.pl1("mmio") == 41, 30, "initial PL1")
    g.set_demand(34)
    time.sleep(3)
    g.set_temp("SEN2", 51.55)
    g.wait_until(lambda: g.pl1("mmio") < 41, 15, "first PID cut")
    limit = g.pl1("mmio")
    g.check(33.9 < limit < 34.1, "first cut from 41 W at 34 W drawn: %.6f W" % limit)
    for gap in (0.3, 0.9):
        g.set_demand(limit - gap)
        g.wait_until(lambda: g.pl1("mmio") < limit, 15, "next PID cut")
        cut = limit - g.pl1("mmio")
        g.check(cut < 0.02, "cut %.6f W with the load %.1f W below PL1" % (cut, gap))
        limit = g.pl1("mmio")
