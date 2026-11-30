"""Reads 40b_steam_dogrudan's renders back and asserts what the switchable
direct path promised. Every number is printed, pass or fail.

LEVEL is RMS over both ears from 400 to 1200 ms: past the file's onset and
the first blocks, and before the shutdown fade that follows the render.

CLICKS are counted on (render - hand render) with yansima_kontrol's
second-difference detector (440 Hz, 4x margin): what steam, or the toggle,
added to the hand path. The bound is Task 3's: no more than 5% of the hand
path's own events.

HASHES. 40b_hash_* repeat 39_yansima's hash renders with the wall loaded
after 20 ms in which steam was on; 40b_ref_* are the same without steam. Equal
hashes prove hand mode after steam is hand mode; 39_yansima's own hash check
against the fcc3d97 constants proves hand mode is the build before."""
import hashlib
import math
import sys

from wav_kontrol import oku
from yansima_kontrol import tik_say


def kanallar(ad):
    kanal, hiz, ornek = oku("out/40b_%s.wav" % ad)
    if kanal < 2:
        raise SystemExit("stereo degil: " + ad)
    return ornek[0::kanal], ornek[1::kanal], hiz


def rms(x):
    return (sum(v * v for v in x) / len(x)) ** 0.5 if x else 0.0


def db(a, b):
    return 20.0 * math.log10((a + 1e-15) / (b + 1e-15))


def seviye(ad):
    s, r, hiz = kanallar(ad)
    a, z = int(0.4 * hiz), int(1.2 * hiz)
    return rms(s[a:z] + r[a:z]), rms(s[a:z]), rms(r[a:z])


def main():
    gecen = basarisiz = 0

    def kontrol(kosul, ad):
        nonlocal gecen, basarisiz
        if kosul:
            gecen += 1
            print("OK   " + ad)
        else:
            basarisiz += 1
            print("FAIL " + ad)

    for m in ("1", "5", "20"):
        e = seviye("el_" + m)[0]
        st = seviye("steam_" + m)[0]
        print("     %s m: el %.4e, steam %.4e, fark %+.3f dB" % (m, e, st, db(st, e)))
        kontrol(abs(db(st, e)) <= 0.5, "(c) steam with no scene equals hand within 0.5 dB at %s m" % m)
    e = seviye("yan_el")[0]
    st = seviye("yan_steam")[0]
    print("     yan duvar 5 m: fark %+.3f dB" % db(st, e))
    kontrol(abs(db(st, e)) <= 0.5, "(c) steam with a wall off the path equals hand within 0.5 dB")

    bos = seviye("bos_steam")[0]
    duvar = seviye("duvar_steam")[0]
    print("     duvar: steam %+.1f dB against no wall" % db(duvar, bos))
    kontrol(db(duvar, bos) <= -10.0, "(a) 0.5 m concrete in steam mode: >= 10 dB lower")

    s1, r1, _ = kanallar("el_duvar")
    s0, r0, _ = kanallar("el_5")
    esit = len(s1) == len(s0) and all(s1[i] == s0[i] and r1[i] == r0[i] for i in range(len(s1)))
    kontrol(esit, "(b) hand mode with the wall and no script occlusion: identical to no wall")

    y = seviye("duvar_yansima")[0]
    print("     duvar + yansima: %+.1f dB against no wall" % db(y, bos))
    kontrol(db(y, bos) <= -10.0, "(e) steam with reflections on: the dry path is still >= 10 dB lower")

    b = seviye("st_bos")
    d = seviye("st_duvar")
    print("     stereo: sol %+.1f dB, sag %+.1f dB" % (db(d[1], b[1]), db(d[2], b[2])))
    kontrol(db(d[1], b[1]) <= -10.0 and db(d[2], b[2]) <= -10.0, "(f) stereo source behind the wall: both channels >= 10 dB lower")

    temiz = True
    for ad in ("el_1", "el_5", "el_20", "steam_1", "steam_5", "steam_20", "bos_steam", "duvar_steam",
               "duvar_yansima", "st_bos", "st_duvar", "hareket_el", "hareket_steam", "hareket_gecis"):
        s, r, _ = kanallar(ad)
        kotu = sum(1 for v in s + r if not math.isfinite(v))
        tepe = max(max(abs(v) for v in s), max(abs(v) for v in r))
        if kotu or tepe >= 0.99:
            temiz = False
            print("     %s: %d non-finite samples, peak %.4f" % (ad, kotu, tepe))
    kontrol(temiz, "no NaN/Inf or clipping in any render")

    s0, r0, hiz = kanallar("hareket_el")
    n0, t0, _ = tik_say(s0, r0, hiz)
    for ad in ("hareket_steam", "hareket_gecis"):
        s1, r1, _ = kanallar(ad)
        m = min(len(s1), len(s0))
        n, t, ilk = tik_say([s1[i] - s0[i] for i in range(m)], [r1[i] - r0[i] for i in range(m)], hiz)
        print("     tik: el %d (tepe %.3f); %s - el: %d (tepe %.3f, ilk %.1f ms)" % (n0, t0, ad, n, t, ilk))
        kontrol(n <= n0 * 0.05, "(d) %s adds no more than 5%% of the hand path's clicks" % ad)

    for ad in ("mono", "stereo", "duz_mono"):
        hs = []
        for on in ("hash", "ref"):
            with open("out/40b_%s_%s.wav" % (on, ad), "rb") as f:
                hs.append(hashlib.sha256(f.read()).hexdigest())
        print("     %s: steam sonrasi %s, el %s" % (ad, hs[0][:16], hs[1][:16]))
        kontrol(hs[0] == hs[1], "%s: hand after steam is byte-identical to hand without it" % ad)

    print("")
    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
