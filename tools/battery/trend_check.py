#!/usr/bin/env python3
"""How right was the battery %? Checks a radio's "[BAT] trend" lines against what was really
left, once the radio has switched itself off empty.

    python tools/battery/trend_check.py <unit log> [--from "12-03 17:50"] [--every 30]
    ssh kicad-vm cat rscon/logs/TDP-17CC.log | python tools/battery/trend_check.py -

The unit log is the relay's copy of the radio's console (VM105 ~/rscon/logs/<unit>.log) or a
serial capture with "MM-DD HH:MM:SS" at the start of each line. The run is the last stretch on
battery that ends with "[BAT] empty (" (the switch-off at 3.40 V).

For each trend line (every 5 min) the mAh that still came out until the switch-off is counted
from the current in the following lines (mA x time). With the capacity the run shows (the mAh
from the first line to empty, scaled by the % shown there, or --cap) that is the true %:
    true % = mAh still to come / capacity
and the table shows it next to the shown %, the gauge-only and the voltage-only %, so the
one that tracks best can be seen. --coulomb takes the mAh to come from the gauge's own counter
("rem") instead of mA x time: use it when the relay was cut off for a while and sent the
buffered lines all at once (they then share one time stamp). No third-party packages.
"""
import argparse
import re
import sys
from datetime import datetime

TREND = re.compile(r"^(\d\d-\d\d \d\d:\d\d:\d\d) \[BAT\] trend shown (-?\d+) unscaled (-?\d+) gauge (-?[\d.]+) "
                   r"volt (-?[\d.]+) \| ([\d.]+) V (-?\d+) mA rem (\d+) fcc (\d+) raw (-?\d+) fullcal (\d+) "
                   r"empty (\d+) usable (\d+)([md]) usb (\d) chg (\d) done (\d)")
EMPTY = re.compile(r"^(\d\d-\d\d \d\d:\d\d:\d\d) \[BAT\] empty \(")


def ts(s):
    return datetime.strptime("2026-" + s, "%Y-%m-%d %H:%M:%S")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--from", dest="since", default=None, help='"MM-DD HH:MM": ignore earlier lines')
    ap.add_argument("--every", type=int, default=30, help="minutes between table rows")
    ap.add_argument("--coulomb", action="store_true", help="mAh to come from the gauge counter, not mA x time")
    ap.add_argument("--cap", type=float, default=None, help="capacity in mAh for the true %% (default: from the run)")
    a = ap.parse_args()
    f = sys.stdin if a.log == "-" else open(a.log, encoding="utf-8", errors="replace")
    rows, empty_at = [], None
    for line in f:
        if a.since and line[:11] < a.since:
            continue
        m = TREND.match(line)
        if m:
            g = m.groups()
            rows.append(dict(t=ts(g[0]), shown=int(g[1]), unscaled=int(g[2]), gauge=float(g[3]), volt=float(g[4]),
                             v=float(g[5]), ma=int(g[6]), rem=int(g[7]), usb=int(g[14])))
            continue
        m = EMPTY.match(line)
        if m:
            empty_at = ts(m.group(1))
            run = [r for r in rows if r["t"] <= empty_at]
            # the stretch on battery that ends here
            i = len(run)
            while i > 0 and not run[i - 1]["usb"]:
                i -= 1
            last_run = (run[i:], empty_at)
    if not empty_at:
        print("no empty switch-off ([BAT] empty) in the log: the run is not over")
        return 1
    run, end = last_run
    if len(run) < 3:
        print("too few trend lines on battery before the switch-off (%d)" % len(run))
        return 1
    # mAh to come from each line: trapezoid over the following lines, the last one held to the end
    left = [0.0] * len(run)
    acc = 0.0
    for k in range(len(run) - 1, -1, -1):
        t1 = run[k + 1]["t"] if k + 1 < len(run) else end
        ma = -run[k]["ma"] if run[k]["ma"] < 0 else 0
        ma_next = (-run[k + 1]["ma"] if run[k + 1]["ma"] < 0 else 0) if k + 1 < len(run) else ma
        acc += (ma + ma_next) / 2.0 * (t1 - run[k]["t"]).total_seconds() / 3600.0
        left[k] = acc
    if a.coulomb:                      # the counter's drop to the last line, plus the bit after it
        tail = left[-1]
        left = [r["rem"] - run[-1]["rem"] + tail for r in run]
    first = run[0]
    cap = a.cap or (left[0] * 100.0 / first["shown"] if first["shown"] > 0 else left[0])
    hrs = (end - first["t"]).total_seconds() / 3600.0
    mean_ma = left[0] / hrs if hrs > 0 else 0
    print("run %s -> empty %s: %.1f h, %.0f mAh at %.0f mA mean; capacity used for the true %%: %.0f mAh%s"
          % (first["t"].strftime("%m-%d %H:%M"), end.strftime("%m-%d %H:%M"), hrs, left[0], mean_ma, cap,
             "" if a.cap else " (from the first line's shown %)"))
    print("%-11s %6s %6s %6s %6s %6s %7s %6s %7s" % ("time", "true", "shown", "unscl", "gauge", "volt", "V", "mA", "h left"))
    errs = {"shown": [], "unscaled": [], "gauge": [], "volt": []}
    last_print = None
    for r, lft in zip(run, left):
        true = lft * 100.0 / cap
        for k in errs:
            errs[k].append(r[k] - true)
        if last_print is None or (r["t"] - last_print).total_seconds() >= a.every * 60 - 30:
            last_print = r["t"]
            print("%-11s %6.1f %6d %6d %6.1f %6.1f %7.3f %6d %7.1f" % (
                r["t"].strftime("%m-%d %H:%M"), true, r["shown"], r["unscaled"], r["gauge"], r["volt"], r["v"],
                r["ma"], (end - r["t"]).total_seconds() / 3600.0))
    print("error against the true %% (mean / worst), %d lines:" % len(run))
    for k, e in errs.items():
        print("  %-9s mean %+5.1f  mean abs %4.1f  worst %+5.1f" % (k, sum(e) / len(e), sum(abs(x) for x in e) / len(e),
                                                                     max(e, key=abs)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
