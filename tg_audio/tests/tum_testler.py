"""Runs the whole tg_audio test suite and prints one line per test.

Every test gets a fresh render: a stale wav from a previous run has twice
caused a wrong conclusion in this project, so the output files are deleted
before anything runs.

Scripts named kulak_* are NOT run here. They play on the real sound card and
only a person can judge them; a suite that played audio would also block for
its duration.
"""
import glob
import os
import subprocess
import sys

NVGT = r"C:\nvgt\nvgt.exe"


def kos(komut):
    r = subprocess.run(komut, capture_output=True, text=True, timeout=180)
    return (r.stdout or "") + (r.stderr or "")


def main():
    os.chdir(os.path.dirname(os.path.abspath(__file__)))
    for f in glob.glob("out/*.wav"):
        os.remove(f)
    if not glob.glob("audio/*.wav"):
        kos([sys.executable, "ton_uret.py"])

    betikler = sorted(glob.glob("[0-9]*.nvgt"))
    gecen = basarisiz = 0
    for b in betikler:
        ad = os.path.splitext(b)[0]
        cikti = kos([NVGT, "-q", b])
        sonuc = [l for l in cikti.splitlines() if l.startswith("SONUC")]
        kotu = [l for l in cikti.splitlines()
                if "system exception" in l or "ERROR" in l]
        """These render instead of asserting in-script; the assertion lives
        in python because only python can read the wav back."""
        render = {"04b_stop_fade": "out/04b_kesme.wav",
                  "04c_shutdown_fade": "out/04c_kapanis.wav"}
        if ad in render:
            cikti2 = kos([sys.executable, "basamak_kontrol.py", render[ad]])
            sonuc = [l for l in cikti2.splitlines() if l.startswith("SONUC")]
            kotu += [l for l in cikti2.splitlines() if l.startswith("  BASAMAK")]
        satir = sonuc[0] if sonuc else "SONUC YOK"
        if sonuc and "fail=0" in satir and not kotu:
            gecen += 1
            print("OK    %-22s %s" % (ad, satir))
        else:
            basarisiz += 1
            print("FAIL  %-22s %s" % (ad, satir))
            for l in kotu[:4]:
                print("        " + l.strip())
    print("")
    print("TAKIM gecen=%d basarisiz=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
