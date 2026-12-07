#!/usr/bin/env python3
"""Radio coverage overlay for the Atlas: predicted signal from a site over the real terrain,
from the USGS 3DEP elevation already on the NAS (M:/ratspeak-maps/dem/1, 1 arc-second, about 30 m).

    python rf_coverage.py --site 35.28330,-86.37000 --height 10 --radius 15 \
        --zooms 10-14 --out <folder>          (then copy <folder>/maps to the SD card's ratdeckpro/)

For each direction (one ray per ~30 m of the circle at --radius) the terrain profile is followed
out from the site, the earth curving at 4/3 of its radius (normal radio refraction).
Default model (--model itu): path loss = the larger of free space and plane-earth (2-ray:
40 log d - 20 log(h1 h2), antenna heights over the path's mean ground), plus terrain
diffraction by the Bullington method of ITU-R P.526 (its method for a general terrain path:
the profile becomes one equivalent knife edge, loss J(v)). The radios' link budget (TX power + antenna gains - loss)
gives the signal at a receiver --rx-height above ground, compared with the LoRa sensitivity for
--sf / --bw (-174 dBm + 10 log BW + 6 dB noise figure + the SF's SNR limit; SF11 / 250 kHz, the
Long Fast preset: -131.5 dBm). Defaults are the T-Deck Pro: 915 MHz, 22 dBm, 0 dBi antennas.
Not modelled: foliage and buildings (use --extra-loss, e.g. 10-20 dB for woods), ground
reflections, time variability; not the full Longley-Rice / ITM model.
--model los: the old plain line of sight (covered when nothing is in the way).

Output: header-less 1-bit tiles (256 x 256, 8192 bytes, bit 1 = black, MSB first) in
<out>/maps/coverage/<z>/<x>/<y>.rmt: a dense dot pattern where the signal is --margin dB or more
over the sensitivity (reliable), a sparse one between the sensitivity and that (marginal; with
--model los all covered ground is dense), nothing elsewhere; tiles with no coverage are not
written. On the unit: Atlas O, row 7 "Radio coverage".
Needs numpy and tifffile (on VM100: ~/mapvenv/bin/python3, MAPROOT=/mnt/maps/ratspeak-maps).
"""
import argparse, glob, math, os, sys

import numpy as np
import tifffile

RE = 6371000.0
K = 4.0 / 3.0


def dem_root():
    root = (os.environ.get("MAPROOT") or "M:/ratspeak-maps").rstrip("/\\")
    return os.path.join(root, "dem", "1")


class Dem:
    """USGS 1 arc-second tiles USGS_1_n<lat>w<lon>.tif (the name is the north-west corner)."""

    def __init__(self, folder):
        self.folder = folder
        self.cache = {}

    def tile(self, lat_n, lon_w):
        key = (lat_n, lon_w)
        if key not in self.cache:
            names = glob.glob(os.path.join(self.folder, "USGS_1_n%02dw%03d*.tif" % (lat_n, lon_w)))
            if not names:
                self.cache[key] = None
            else:
                with tifffile.TiffFile(names[0]) as t:
                    page = t.pages[0]
                    a = page.asarray().astype(np.float32)
                    tie = page.tags["ModelTiepointTag"].value      # (i, j, k, x, y, z)
                    scale = page.tags["ModelPixelScaleTag"].value  # (sx, sy, sz)
                a[a < -1000] = 0.0                                 # no-data
                self.cache[key] = (a, tie[3], tie[4], scale[0], scale[1])
        return self.cache[key]

    def height(self, lat, lon):
        """Ground height in metres (nearest sample) for arrays of lat / lon. 0 where no data."""
        lat = np.asarray(lat, dtype=np.float64)
        lon = np.asarray(lon, dtype=np.float64)
        out = np.zeros(lat.shape, dtype=np.float32)
        lat_n = np.floor(lat).astype(int) + 1
        lon_w = (-np.floor(lon)).astype(int)
        for ln, lw in set(zip(lat_n.ravel().tolist(), lon_w.ravel().tolist())):
            t = self.tile(ln, lw)
            if t is None:
                continue
            a, x0, y0, sx, sy = t
            m = (lat_n == ln) & (lon_w == lw)
            col = np.clip(((lon[m] - x0) / sx).astype(int), 0, a.shape[1] - 1)
            row = np.clip(((y0 - lat[m]) / sy).astype(int), 0, a.shape[0] - 1)
            out[m] = a[row, col]
        return out


def dest(lat, lon, az, d):
    """Points d metres from (lat, lon) in direction az (radians from north), arrays."""
    la1, lo1 = math.radians(lat), math.radians(lon)
    dr = d / RE
    la2 = np.arcsin(np.sin(la1) * np.cos(dr) + np.cos(la1) * np.sin(dr) * np.cos(az))
    lo2 = lo1 + np.arctan2(np.sin(az) * np.sin(dr) * np.cos(la1), np.cos(dr) - np.sin(la1) * np.sin(la2))
    return np.degrees(la2), np.degrees(lo2)


def viewshed(dem, lat, lon, h_ant, h_rx, radius, step):
    n_az = max(360, int(2 * math.pi * radius / step))
    n_d = int(radius / step)
    az = np.linspace(0, 2 * math.pi, n_az, endpoint=False)
    d = (np.arange(n_d) + 1) * step
    AZ, D = np.meshgrid(az, d, indexing="ij")
    la, lo = dest(lat, lon, AZ, D)
    g = dem.height(la, lo)
    hs = float(dem.height(np.array([lat]), np.array([lon]))[0]) + h_ant
    drop = D * D / (2 * K * RE)
    terrain = (g - drop - hs) / D                        # elevation angle of the ground
    target = (g + h_rx - drop - hs) / D                  # ... of a receiver there
    blocked = np.maximum.accumulate(terrain, axis=1)
    prev = np.concatenate([np.full((n_az, 1), -np.inf), blocked[:, :-1]], axis=1)
    vis = target >= prev
    return vis, n_az, step, hs, float(np.count_nonzero(g == 0)) / g.size


# LoRa demodulator SNR limit (dB) per spreading factor (Semtech SX126x).
SNR_LIMIT = {5: -2.5, 6: -5.0, 7: -7.5, 8: -10.0, 9: -12.5, 10: -15.0, 11: -17.5, 12: -20.0}


def lora_sensitivity(sf, bw_hz, nf_db=6.0):
    return -174.0 + 10 * math.log10(bw_hz) + nf_db + SNR_LIMIT[sf]


def diffraction_j(v):
    """ITU-R P.526 knife-edge loss J(v), dB (0 for v <= -0.78)."""
    v = np.asarray(v, dtype=np.float64)
    out = np.zeros(v.shape)
    m = v > -0.78
    w = v[m] - 0.1
    out[m] = 6.9 + 20 * np.log10(np.sqrt(w * w + 1) + w)
    return out


def bullington_loss(g, d, hs, h_rx, lam):
    """Diffraction loss (dB) from the site to every sample of every ray.
    g: (R, n) ground heights along R rays at distances d (n,) metres; hs: antenna height above
    sea level; h_rx: receiver height above ground. ITU-R P.526 Bullington: the steepest slope
    seen from each end defines one equivalent knife edge."""
    R, n = g.shape
    di = d[None, :, None]                                   # intermediate point i
    dj = d[None, None, :]                                   # path end j
    inside = (np.arange(n)[:, None] < np.arange(n)[None, :])[None]   # i < j
    e = g[:, :, None] + di * (dj - di) / (2 * K * RE)       # terrain + earth bulge for the path to j
    hr = (g + h_rx)[:, None, :]                             # receiver above sea level at j
    neg = -1e9
    stim = np.where(inside, (e - hs) / di, neg).max(axis=1)              # (R, n)
    str_ = (g + h_rx - hs) / d[None, :]
    # line of sight: the most obstructing point's v (negative = clear, J > 0 near -0.78..0)
    h = e - (hs * (dj - di) + hr * di) / dj
    v = h * np.sqrt(2 * dj / (lam * di * np.maximum(dj - di, 1e-3)))
    vlos = np.where(inside, v, neg).max(axis=1)
    # beyond line of sight: the equivalent edge where the two steepest lines cross
    srim = np.where(inside, (e - hr) / np.maximum(dj - di, 1e-3), neg).max(axis=1)
    dn = d[None, :]
    db = (g + h_rx - hs + srim * dn) / np.maximum(stim + srim, 1e-9)
    db = np.clip(db, 1.0, dn - 1.0)
    hb = hs + stim * db - (hs * (dn - db) + (g + h_rx) * db) / dn
    vb = hb * np.sqrt(2 * dn / (lam * db * np.maximum(dn - db, 1.0)))
    v = np.where(stim < str_, vlos, vb)
    v[:, 0] = -10.0                                         # first sample: nothing in between
    return diffraction_j(v)


def coverage_itu(dem, lat, lon, a, radius, step):
    """(R, n) levels: 2 = reliable, 1 = marginal, 0 = no signal; plus stats."""
    n_az = max(360, int(2 * math.pi * radius / step))
    n_d = int(radius / step)
    az = np.linspace(0, 2 * math.pi, n_az, endpoint=False)
    d = (np.arange(n_d) + 1) * step
    lam = 299792458.0 / (a.freq * 1e6)
    hs = float(dem.height(np.array([lat]), np.array([lon]))[0]) + a.height
    sens = lora_sensitivity(a.sf, a.bw * 1000)
    budget = a.tx_power + a.tx_gain + a.rx_gain - a.extra_loss
    fspl = 20 * np.log10(4 * math.pi * d / lam)
    level = np.zeros((n_az, n_d), dtype=np.uint8)
    nodata = 0
    batch = max(1, int(4e6 // (n_d * n_d)))                 # each (R, n, n) array ~32 MB
    for r0 in range(0, n_az, batch):
        AZ, D = np.meshgrid(az[r0:r0 + batch], d, indexing="ij")
        la, lo = dest(lat, lon, AZ, D)
        g = dem.height(la, lo).astype(np.float64)
        nodata += int(np.count_nonzero(g == 0))
        # Near the ground the reflected ray cancels the direct one past a few tens of metres:
        # plane-earth loss 40 log d - 20 log(h1 h2) (2-ray), with the heights taken over the
        # path's mean ground so a site on a hill gets its height. Free space where larger.
        mean_g = (hs - a.height + np.cumsum(g, axis=1)) / (np.arange(n_d) + 2)[None, :]
        h1 = np.maximum(a.height, hs - mean_g)
        h2 = np.maximum(a.rx_height, g + a.rx_height - mean_g)
        plane = 40 * np.log10(d)[None, :] - 20 * np.log10(h1 * h2)
        rssi = budget - np.maximum(fspl[None, :], plane) - bullington_loss(g, d, hs, a.rx_height, lam)
        level[r0:r0 + batch] = np.where(rssi >= sens + a.margin, 2, np.where(rssi >= sens, 1, 0))
    return level, n_az, hs, nodata / float(n_az * n_d), sens


def tile_range(lat, lon, radius, z):
    n = 1 << z
    dlat = math.degrees(radius / RE)
    dlon = dlat / max(0.01, math.cos(math.radians(lat)))
    def xy(la, lo):
        x = (lo + 180) / 360 * n
        r = math.radians(la)
        y = (1 - math.log(math.tan(r) + 1 / math.cos(r)) / math.pi) / 2 * n
        return x, y
    x0, y0 = xy(lat + dlat, lon - dlon)
    x1, y1 = xy(lat - dlat, lon + dlon)
    return range(int(x0), int(x1) + 1), range(int(y0), int(y1) + 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--site", required=True, help="lat,lon of the antenna")
    ap.add_argument("--height", type=float, default=2.0, help="antenna height above ground, m (2)")
    ap.add_argument("--rx-height", type=float, default=1.5, help="receiver height above ground, m (1.5)")
    ap.add_argument("--radius", type=float, default=10.0, help="how far, km (10)")
    ap.add_argument("--step", type=float, default=30.0, help="sample spacing, m (30, the DEM)")
    ap.add_argument("--zooms", default="10-14", help="tile zooms, e.g. 10-14")
    ap.add_argument("--out", required=True, help="folder; tiles go to <out>/maps/coverage/<z>/<x>/<y>.rmt")
    ap.add_argument("--dem", default=dem_root(), help="folder of USGS_1_*.tif")
    ap.add_argument("--model", choices=("itu", "los"), default="itu",
                    help="itu: path loss with terrain diffraction (default); los: line of sight only")
    ap.add_argument("--freq", type=float, default=915.0, help="MHz (915)")
    ap.add_argument("--tx-power", type=float, default=22.0, help="dBm (22)")
    ap.add_argument("--tx-gain", type=float, default=0.0, help="site antenna gain, dBi (0)")
    ap.add_argument("--rx-gain", type=float, default=0.0, help="receiver antenna gain, dBi (0)")
    ap.add_argument("--sf", type=int, default=11, choices=sorted(SNR_LIMIT), help="spreading factor (11)")
    ap.add_argument("--bw", type=float, default=250.0, help="bandwidth, kHz (250)")
    ap.add_argument("--extra-loss", type=float, default=0.0, help="dB: foliage, body, cables (0)")
    ap.add_argument("--margin", type=float, default=10.0, help="dB over sensitivity for 'reliable' (10)")
    a = ap.parse_args()
    lat, lon = (float(v) for v in a.site.split(","))
    radius = a.radius * 1000.0
    dem = Dem(a.dem)
    step = a.step
    if a.model == "los":
        vis, n_az, step, hs, nodata = viewshed(dem, lat, lon, a.height, a.rx_height, radius, a.step)
        level = vis.astype(np.uint8) * 2
        print("site %.5f,%.5f antenna %.0f m above sea level, %d rays x %d samples, %.0f%% in line of sight, "
              "%.0f%% no DEM" % (lat, lon, hs, n_az, vis.shape[1], 100.0 * vis.mean(), 100.0 * nodata), flush=True)
    else:
        level, n_az, hs, nodata, sens = coverage_itu(dem, lat, lon, a, radius, step)
        print("site %.5f,%.5f antenna %.0f m above sea level, %d rays x %d samples; sensitivity %.1f dBm "
              "(SF%d %.0f kHz): %.0f%% reliable (+%.0f dB), %.0f%% marginal, %.0f%% no DEM"
              % (lat, lon, hs, n_az, level.shape[1], sens, a.sf, a.bw, 100.0 * (level == 2).mean(), a.margin,
                 100.0 * (level == 1).mean(), 100.0 * nodata), flush=True)
    z0, z1 = (int(v) for v in a.zooms.split("-")) if "-" in a.zooms else (int(a.zooms),) * 2
    py, px = np.mgrid[0:256, 0:256]
    dots = ((px % 4 == 0) & (py % 4 == 0)) | ((px % 4 == 2) & (py % 4 == 2))
    sparse = (px % 8 == 0) & (py % 8 == 0)
    written = 0
    la1 = math.radians(lat)
    for z in range(z0, z1 + 1):
        n = 1 << z
        xs, ys = tile_range(lat, lon, radius, z)
        for tx in xs:
            for ty in ys:
                gx = (tx + (px + 0.5) / 256.0) / n * 360.0 - 180.0
                gy = np.degrees(np.arctan(np.sinh(math.pi * (1 - 2 * (ty + (py + 0.5) / 256.0) / n))))
                la2, lo2 = np.radians(gy), np.radians(gx)
                dlo = lo2 - math.radians(lon)
                # distance and bearing from the site
                h = np.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * np.cos(la2) * np.sin(dlo / 2) ** 2
                dist = 2 * RE * np.arcsin(np.sqrt(np.clip(h, 0, 1)))
                brg = np.arctan2(np.sin(dlo) * np.cos(la2), math.cos(la1) * np.sin(la2) - math.sin(la1) * np.cos(la2) * np.cos(dlo))
                ai = np.round((brg % (2 * math.pi)) / (2 * math.pi) * n_az).astype(int) % n_az
                di = np.round(dist / step).astype(int) - 1
                inside = (di >= 0) & (di < level.shape[1])
                lv = np.zeros((256, 256), dtype=np.uint8)
                lv[inside] = level[ai[inside], di[inside]]
                lv[dist < step] = 2                     # the site itself
                bits = ((lv == 2) & dots) | ((lv == 1) & sparse)
                if not bits.any():
                    continue
                d = os.path.join(a.out, "maps", "coverage", str(z), str(tx))
                os.makedirs(d, exist_ok=True)
                with open(os.path.join(d, "%d.rmt" % ty), "wb") as f:
                    f.write(np.packbits(bits, axis=1).tobytes())
                written += 1
        print("z%d: tiles so far %d" % (z, written), flush=True)
    print("done: %d tiles in %s" % (written, os.path.join(a.out, "maps", "coverage")))


if __name__ == "__main__":
    sys.exit(main())
