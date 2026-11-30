"""Reads 40_stereo_kaynak's renders back and asserts what the stereo chain
promised. Every number is printed, pass or fail: the point of this suite is
the measurement, and a bare OK hides how close a check came.

LEVELS over 100..500 ms of each render. Not to the end of the file: shutdown
appends ~60 ms of digital silence after the 600 ms render, and an RMS taken
over it read the near-field level 0.51 dB low on a render that matched the
source to 2.5e-5 sample for sample.

THE OLD PATH, which every comparison is against. Before the stereo chain a
stereo file was averaged to mono and spatialised as one source. Two facts make
the mono renders the reference without a second build:
  - the chain is linear, so a file with a signal in one channel only took the
    old path as that signal at half amplitude: same IMAGE as the mono file;
  - an L=R file averaged to exactly its own channel, while a MONO file reaches
    the DSP through FMOD's 1 -> 2 upmix at -3.01 dB per channel (measured here:
    an L=R render at distance 0 is +3.010 dB over the mono one). So the old
    level of an L=R file is the mono render + 3.0103 dB.
Both were also checked once against a build of the previous source: L=R
rendered +3.01 dB over the mono file in both ears, ahead at 3 and at 0, and a
one-channel file -3.01 dB."""
import math
import sys

from wav_kontrol import oku

BAS_S = 0.1
SON_S = 0.5
YUKARI = 20.0 * math.log10(2.0 ** 0.5)   # FMOD's mono upmix, 3.0103 dB


def kanallar(ad):
    kanal, hiz, ornek = oku("out/40_%s.wav" % ad)
    if kanal < 2:
        raise SystemExit("stereo degil: " + ad)
    ornek = ornek[int(hiz * BAS_S) * kanal:int(hiz * SON_S) * kanal]
    return ornek[0::kanal], ornek[1::kanal], hiz


def rms(x):
    return (sum(v * v for v in x) / len(x)) ** 0.5 if x else 0.0


def db(a, b):
    return 20.0 * math.log10((a + 1e-12) / (b + 1e-12))


def seviye(ad):
    s, r, _ = kanallar(ad)
    return rms(s), rms(r)


def ild(ad):
    """Left minus right, dB. Positive = louder on the left."""
    s, r = seviye(ad)
    return db(s, r)


def fark(a, b, ofset=0.0):
    """Per ear dB(a) - dB(b) - ofset."""
    sa, ra = seviye(a)
    sb, rb = seviye(b)
    return db(sa, sb) - ofset, db(ra, rb) - ofset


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

    """1. ONE CHANNEL, SOURCE STRAIGHT AHEAD AT 3 UNITS. The L chain points
    18.4 deg left of the source, so the left ear must gain against the old
    image at the same spot. Noise for the assertion; the HRTF is not symmetric
    straight ahead (the mono reference below is not 0 dB), so the shift
    against the old image is what is asserted, not the raw difference."""
    eski = ild("gmono_3")
    gsol = ild("gsol_3")
    gsag = ild("gsag_3")
    print("     gurultu, onde 3:  L-only sol-sag %+.2f dB, R-only %+.2f dB, eski yol %+.2f dB"
          % (gsol, gsag, eski))
    print("     eski yola gore kayma: L-only %+.2f dB, R-only %+.2f dB" % (gsol - eski, gsag - eski))
    kontrol(gsol - eski > 3.0, "L-only kaynak eski goruntuye gore sola kaydi (> 3 dB)")
    kontrol(gsag - eski < -3.0, "R-only kaynak eski goruntuye gore saga kaydi (< -3 dB)")
    kontrol(abs(eski) < 3.0, "eski yol ayni dosyayi ortada calardi (|sol-sag| < 3 dB)")
    tsol, tsag, teski = ild("tsol_3"), ild("tsag_3"), ild("tmono_3")
    print("     1 kHz ton, onde 3: L-only %+.2f dB, R-only %+.2f dB, eski yol %+.2f dB "
          "(kayma %+.2f / %+.2f)" % (tsol, tsag, teski, tsol - teski, tsag - teski))
    kontrol(tsol > tsag + 3.0, "1 kHz tonda da L-only R-only'den solda (> 3 dB)")

    """2. WIDTH NARROWS WITH DISTANCE: 5.7 deg either side at 10 units
    against 18.4 at 3."""
    y3 = gsol - gsag
    y10 = ild("gsol_10") - ild("gsag_10")
    print("     L-only ile R-only arasi fark: 3 birimde %.2f dB, 10 birimde %.2f dB" % (y3, y10))
    kontrol(y10 < y3 - 2.0, "genislik 10 birimde 3 birimdekinden dar (> 2 dB)")
    kontrol(y10 > 0.5, "10 birimde de stereo izi kaliyor (> 0.5 dB)")

    """3. NEAR FIELD: at distance 0 the output IS the file. Channel volume
    -6 dB, distance gain at 0 is unity: the left ear carries
    10^(-6/20) * the tone and the right ear nothing - and the same sample for
    sample, the tone regenerated here and aligned by the best lag."""
    beklenen = 10 ** (-6.0 / 20.0) * 0.5 / math.sqrt(2.0)
    s0, r0 = seviye("tsol_0")
    s0r, r0r = seviye("tsag_0")
    print("     mesafe 0, L-only: sol %+.3f dB, sag %.1f dB (beklenene gore)"
          % (db(s0, beklenen), db(r0, beklenen)))
    print("     mesafe 0, R-only: sag %+.3f dB, sol %.1f dB" % (db(r0r, beklenen), db(s0r, beklenen)))
    kontrol(abs(db(s0, beklenen)) < 0.1, "mesafe 0: L sol kulakta orijinal seviyede (+/-0.1 dB)")
    kontrol(abs(db(r0r, beklenen)) < 0.1, "mesafe 0: R sag kulakta orijinal seviyede (+/-0.1 dB)")
    kontrol(db(r0, beklenen) < -60.0, "mesafe 0: L sag kulaga sizmiyor (< -60 dB)")
    kontrol(db(s0r, beklenen) < -60.0, "mesafe 0: R sol kulaga sizmiyor (< -60 dB)")
    sol, _, hiz = kanallar("tsol_0")
    g = 10 ** (-6.0 / 20.0) * 0.5
    bas = int(hiz * BAS_S)
    en_iyi = None
    for gec in range(0, 48):
        hata = max(abs(sol[i] - g * math.sin(2.0 * math.pi * 1000.0 * (i + bas - gec) / hiz))
                   for i in range(0, 4800))
        if en_iyi is None or hata < en_iyi:
            en_iyi = hata
    print("     mesafe 0, sol kulak ile orijinal ton arasi en buyuk fark: %.6f" % en_iyi)
    kontrol(en_iyi < 2e-3, "mesafe 0: sol kulak orijinal dalga bicimi (fark < 2e-3)")

    """4. LEVEL: an L=R file against the old path's level of it.

    250 Hz is ASSERTED within +/-0.5 dB at every distance: below the first
    comb notch the two directional copies add in phase.

    1 kHz and noise are REPORTED, and this is the price of two directional
    sources rather than a defect to tune away: each ear hears the L and R
    copies a fraction of a millisecond apart, so their sum is a comb filter
    whose first notch sits near 2 kHz at 3 units (18.4 deg each side) and
    moves above 8 kHz at 10. No gain fixes it - it is a different gain per
    frequency. Distance 0 has no comb (each ear hears one copy) and is
    asserted at 1 kHz too."""
    for ad in ("0", "1.5", "3", "10", "yan"):
        fs, fr = fark("t250lr_" + ad, "t250mono_" + ad, YUKARI)
        print("     250 Hz L=R / eski yol, %-4s sol %+.3f dB, sag %+.3f dB" % (ad, fs, fr))
        kontrol(abs(fs) < 0.5 and abs(fr) < 0.5,
                "250 Hz L=R eski seviyede, mesafe %s (+/-0.5 dB)" % ad)
    for ad in ("0", "1.5", "3", "10"):
        fs, fr = fark("tlr_" + ad, "tmono_" + ad, YUKARI)
        gs, gr = fark("glr_" + ad, "gmono_" + ad, YUKARI)
        print("     L=R / eski yol, mesafe %-4s 1 kHz sol %+.2f sag %+.2f dB | gurultu sol %+.2f sag %+.2f dB"
              % (ad, fs, fr, gs, gr))
    fs, fr = fark("tlr_0", "tmono_0", YUKARI)
    kontrol(abs(fs) < 0.5 and abs(fr) < 0.5, "1 kHz L=R eski seviyede, mesafe 0 (+/-0.5 dB)")

    """5. HRTF OFF: each channel panned with its own direction. A pan law has
    no delay, so no comb: the level match holds at 1 kHz at every distance."""
    d_sol = ild("duz_tsol_3")
    d_sag = ild("duz_tsag_3")
    print("     duz yol, onde 3: L-only sol-sag %+.2f dB, R-only %+.2f dB" % (d_sol, d_sag))
    kontrol(d_sol > 3.0, "duz yol: L-only sola panlaniyor (> 3 dB)")
    kontrol(d_sag < -3.0, "duz yol: R-only saga panlaniyor (< -3 dB)")
    for ad in ("0", "1.5", "3", "10"):
        fs, fr = fark("duz_tlr_" + ad, "duz_tmono_" + ad, YUKARI)
        print("     duz yol 1 kHz L=R / eski yol, %-4s sol %+.3f dB, sag %+.3f dB" % (ad, fs, fr))
        kontrol(abs(fs) < 0.5 and abs(fr) < 0.5,
                "duz yol: L=R eski seviyede, mesafe %s (+/-0.5 dB)" % ad)

    """6. DECORRELATED NOISE, reported: L and R carry different noise. The
    old path averaged them (-3 dB in power per ear against either channel),
    the near field now plays each channel to its own ear at full level, so
    this prints how much quieter the far image is than the near one, beyond
    the distance law itself (-2.4 dB at 3 units)."""
    a0 = seviye("gayri_0")
    a3 = seviye("gayri_3")
    print("     ilintisiz gurultu: mesafe 3 / mesafe 0 = sol %+.2f dB, sag %+.2f dB "
          "(mesafe yasasi -2.40 dB)" % (db(a3[0], a0[0]), db(a3[1], a0[1])))

    for ad in ("gsol_3", "gsag_3", "gsol_10", "gsag_10", "tsol_0", "tsag_0",
               "tlr_3", "glr_3", "tlr_0", "duz_tlr_3", "gayri_0", "gayri_3"):
        s, r, _ = kanallar(ad)
        tepe = max(max(abs(v) for v in s), max(abs(v) for v in r))
        if not (0.0 < tepe < 0.99):
            kontrol(False, "%s tepe %.4f: sessiz, NaN ya da kirpilmis" % (ad, tepe))

    print("")
    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
