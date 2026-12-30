#!/usr/bin/env python3
# Prueft alle FL-Plugins mit probe.mm. Aendert nichts an FL Studio, Logic oder den installierten Plugins.
# Ergebnis: ~/Downloads/fl-plugins.csv
import csv, os, re, subprocess, sys, tempfile
from pathlib import Path
here = Path(__file__).resolve().parent
def find_fl():
    found = []
    for app in Path("/Applications").glob("FL Studio*.app"):
        n = re.match(r"FL Studio (\d+)", app.name)
        found.append((int(n[1]) if n else 0, app / "Contents/Resources/FL"))
    return max(found)[1] if found else sys.exit("FL Studio nicht gefunden")
# Vorhandene, vollstaendige Ergebnisse werden behalten. Mit "alle" als Argument wird alles neu geprueft.
OUT = Path.home() / "Downloads/fl-plugins.csv"
old = {}
if OUT.exists() and "alle" not in sys.argv:
    with open(OUT, encoding="utf-8") as f:
        old = {(r["art"], r["name"]): r for r in csv.DictReader(f, delimiter=";") if r["fertig"] and r["speichern"] != "0/6"}
# In Logic ohne Nutzen
POINTLESS = re.compile(r"^(VFX |Fruity (Envelope|Keyboard|Voltage|Formula|Peak|X-Y|X-Y-Z) Controller|Control Surface|Dashboard|MIDI Out|Fruity (HTML )?NoteBook|Fruity (Send|Big Clock|Video Player|Dance))")
SKIP = {"Fruity Wrapper", "Patcher", "ReWired", "Razer Chroma", "FL Studio Mobile", "FL Studio Mobile Rack", "FL Studio Mobile Rack FX"}
fl = Path(os.environ.get("FPW_FL_DIR") or find_fl())
tmp = Path(tempfile.mkdtemp())
mac = sys.platform == "darwin"
for effect in (0, 1):
    for gate in (0, 1):
        print(f"Baue Pruefprogramm {effect * 2 + gate + 1}/4 ...", flush=True)
        cmd = ["clang++" if mac else "g++", "-std=c++17", "-O1", "-w", "-pthread", f'-DFPW_NAME=(getenv("FPW_PROBE"))', f"-DFPW_EFFECT={effect}", f"-DFPW_GATE={gate}"]
        cmd += ["-mmacosx-version-min=11.0", "-framework", "Cocoa"] if mac else []
        src = ["-x", "objective-c++" if mac else "c++", str(here / "../src/PluginEngine.cpp"), str(here / "probe.mm")]
        subprocess.run(cmd + src + ["-x", "none", "-o", str(tmp / f"probe{effect}{gate}")] + ([] if mac else ["-ldl"]), check=True)

def probe(name, effect, gate):
    env = dict(os.environ, FPW_PROBE=name, CFFIXED_USER_HOME=os.environ["HOME"])
    try:
        p = subprocess.run([str(tmp / f"probe{effect}{gate}")], env=env, capture_output=True, text=True, errors="replace", timeout=40)
        out, code = p.stdout, p.returncode
    except subprocess.TimeoutExpired as e:
        out, code = (e.stdout or b"").decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or ""), "Zeitlimit"
    r = dict(line.split("=", 1) for line in out.splitlines() if re.match(r"[a-z]+=", line))
    r["code"] = code
    return r

rows = []
for effect, kind in enumerate(("Generators", "Effects")):
    names = sorted(d.name for d in (fl / "Plugins/Fruity" / kind).iterdir() if (d / f"{d.name}_x64.dylib").exists() and d.name not in SKIP and not POINTLESS.match(d.name))
    for i, name in enumerate(names):
        if (kind, name) in old:
            rows.append(old[(kind, name)]); continue
        print(f"{kind} {i + 1}/{len(names)}: {name}", flush=True)
        best = None
        for gate in (1, 0):
            r = probe(name, effect, gate); r["gate"] = gate
            if best is None or len(r) > len(best): best = r
            if r.get("fertig"): break
        rows.append({"art": kind, "name": name, **{k: best.get(k, "") for k in ("gate", "start", "regler", "pegel", "zustand", "speichern", "fenster", "fertig", "code")}})
        with open(OUT, "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, rows[0].keys(), delimiter=";"); w.writeheader(); w.writerows(rows)
print("Fertig, Ergebnis liegt in Downloads/fl-plugins.csv")
