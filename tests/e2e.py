#!/usr/bin/env python3
"""Gesamttest ohne Brille, Sensor und iRacing.

Spielt den echten Ablauf mit nachgebauten Gegenstellen durch: Layer einrichten, Menü in der
Brille, Übergabe an die Simulation, Hände im Rennen, Rückkehr ins Menü, Layer entfernen.

ACHTUNG: Verändert Registry und Programmordner (OpenXR-Laufzeit, LeapC.dll). Nur auf
Wegwerf-Systemen ausführen (CI oder eigenes Wine-Präfix).

    python tests/e2e.py <Build-Ordner> <Ausgabe-Ordner> [Abschnitt ...]
"""
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

build, out = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
tests = build / "tests"
out.mkdir(parents=True, exist_ok=True)
wine = None if os.name == "nt" else "wine"
prefix = Path(os.environ.get("WINEPREFIX", Path.home() / ".wine")) / "drive_c"
program_files = Path(os.environ["ProgramW6432"]) if not wine else prefix / "Program Files"
app_data = (Path(os.environ["LOCALAPPDATA"]) if not wine else
            next((prefix / "users").glob("[!P]*")) / "AppData" / "Local") / "VR-Assistent"
leap_dll = program_files / "Ultraleap/LeapSDK/lib/x64/LeapC.dll"
installed = program_files / "VR-Assistent"
OPENXR = r"HKLM\SOFTWARE\Khronos\OpenXR\1"
failures = []
chosen = set(sys.argv[3:])  # leer: alle Abschnitte


def wanted(part):
    return not chosen or part in chosen


def win(path):
    return str(path) if not wine else "Z:" + str(path).replace("/", "\\")


def start(exe, *args, **env):
    command = ([wine] if wine else []) + [str(exe), *map(str, args)]
    return subprocess.Popen(command, env={**os.environ, "MOCK_OUT": win(out), **env},
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def run(exe, *args, timeout=60, **env):
    return start(exe, *args, **env).wait(timeout)


def stop(process, exe):
    subprocess.run([*([wine] if wine else []), "taskkill", "/f", "/im", exe], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    process.wait(15)


def configure(text):
    (app_data / "config.ini").write_text(text)


def reg(*args):
    command = ([wine] if wine else []) + ["reg", *args]
    return subprocess.run(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode


def check(ok, text):
    print(("  ok      " if ok else "  FEHLER  ") + text, flush=True)
    if not ok:
        failures.append(text)


def read(path):
    return path.read_text(encoding="utf-8", errors="replace") if path.exists() else ""


def wait_for(condition, seconds):
    end = time.time() + seconds
    while time.time() < end:
        if condition():
            return True
        time.sleep(0.1)
    return False


def simulate(name, exe=tests / "iRacingSim64DX11.exe", frames=90, shots="", **env):
    """Startet die iRacing-Attrappe und liefert (Exitcode, Ausgabe, Bilder, Bilder mit Händen, Verstöße)."""
    result = out / f"{name}.txt"
    result.unlink(missing_ok=True)
    code = run(exe, frames, win(result), timeout=150, MOCK_NAME=name, MOCK_SHOTS=shots, **env)
    log = read(out / f"{name}_laufzeit.log")
    # Die Attrappe startet OpenXR wie iRacing zweimal, es zählt der letzte Start.
    end = ([None] + list(re.finditer(r"ENDE: (\d+) Bilder, davon (\d+) mit Haenden, (\d+) Verstoesse", log)))[-1]
    for line in [*read(result).splitlines(), *log.splitlines()]:
        if "FEHLER" in line or "ABBRUCH" in line or "VERSTOSS" in line:
            print("          " + line)
    return (code, read(result).strip(), *(map(int, end.groups()) if end else (0, 0, 999)))


def pixel_share(path, matches):
    """Anteil der Pixel, für die matches(rot, grün, blau) gilt."""
    pixels = path.read_bytes()[54:] if path.exists() else b""
    hits = sum(1 for b, g, r in zip(pixels[0::3], pixels[1::3], pixels[2::3]) if matches(r, g, b))
    return hits / max(len(pixels) // 3, 1)


def color_share(path, red, green, blue):
    """Anteil der Pixel in (ungefähr) dieser Farbe."""
    return pixel_share(path, lambda r, g, b: abs(r - red) < 12 and abs(g - green) < 12 and abs(b - blue) < 12)


def green_share(path):
    """Anteil des grünen Lenkrad-Umrisses."""
    return pixel_share(path, lambda r, g, b: g > 60 and g > 1.3 * r and g > 1.3 * b)


def bar_side(path):
    """Blaue Pixel in der unteren und der oberen Hälfte der Anleitung, ohne ihren Rand: Der Balken gehört nach unten."""
    data = path.read_bytes()
    width = int.from_bytes(data[18:22], "little")
    row = (width * 3 + 3) & ~3
    blue = [(x, y) for y in range((len(data) - 54) // row) for x in range(width // 2)
            if data[54 + y * row + x * 3] > 225 and abs(data[55 + y * row + x * 3] - 150) < 24 and abs(data[56 + y * row + x * 3] - 70) < 24]
    if not blue:
        return 0, 0
    low, high = min(y for _, y in blue), max(y for _, y in blue)
    edge, middle = (high - low) * 0.09, (low + high) / 2
    inside = [y for _, y in blue if low + edge < y < high - edge]
    sides = sum(1 for y in inside if y > middle), sum(1 for y in inside if y < middle)  # Zeile 0 ist oben
    both = min(sides)  # der seitliche Rand steht in beiden Hälften
    return sides[0] - both, sides[1] - both


def hand_share(path):
    """Anteil der Pixel, die nicht das leere Cockpit der Attrappe zeigen."""
    pixels = path.read_bytes()[54:] if path.exists() else b""
    empty = pixels[:3]
    return pixel_share(path, lambda r, g, b: abs(r - empty[2]) + abs(g - empty[1]) + abs(b - empty[0]) > 24)


def brightness_change(first, second):
    """Je Auge der Anteil der Pixel, die im zweiten Bild deutlich dunkler oder heller sind."""
    if not first.exists() or not second.exists():
        return [0, 0], [1, 1]
    a, b = first.read_bytes(), second.read_bytes()
    width = int.from_bytes(a[18:22], "little")
    row = (width * 3 + 3) & ~3
    lines = (len(a) - 54) // row
    darker, brighter = [0, 0], [0, 0]
    for y in range(lines):
        for x in range(width):
            at = 54 + y * row + x * 3
            if a[at:at + 3] != b[at:at + 3]:
                change = sum(b[at:at + 3]) - sum(a[at:at + 3])
                darker[2 * x // width] += change < -6
                brighter[2 * x // width] += change > 6
    return [n * 2 / (width * lines) for n in darker], [n * 2 / (width * lines) for n in brighter]


def difference(first, second, side):
    """Anteil der Pixel auf der linken (0) oder rechten (1) Seite, in denen sich zwei Bilder des linken Auges unterscheiden."""
    if not first.exists() or not second.exists():
        return 1
    a, b = first.read_bytes(), second.read_bytes()
    width = int.from_bytes(a[18:22], "little")  # beide Augen nebeneinander
    row, part = (width * 3 + 3) & ~3, width // 4
    lines = (len(a) - 54) // row
    changed = 0
    for y in range(lines):
        at = 54 + y * row + side * part * 3
        x, z = a[at:at + part * 3], b[at:at + part * 3]
        if x != z:
            changed += sum(1 for i in range(0, part * 3, 3) if sum(abs(p - q) for p, q in zip(x[i:i + 3], z[i:i + 3])) > 24)
    return changed / (part * lines)


print("Vorbereitung")
for pattern in ("*_laufzeit.log", "*_[0-9]*.bmp"):  # Ergebnisse früherer Läufe zählen nicht
    for old in out.glob(pattern):
        old.unlink()
shutil.rmtree(app_data, ignore_errors=True)
# Testrechner haben keine Grafikkarte. Kleinste Auflösung, damit die Attrappen trotzdem flüssig laufen;
# das Aussehen in voller Auflösung zeigt hand_preview.
app_data.mkdir(parents=True)
# Sensor fest am Rig, dann liegen die Hände dort, wo die Grundeinstellung das Lenkrad vermutet.
base = "hands_resolution = 256\nwheel_bmwm4gt3_enabled = 1\nwheel_dallarap217_enabled = 1\n"
config = base + "sensor_position = 1\n"
leap_dll.parent.mkdir(parents=True, exist_ok=True)
shutil.copy(tests / "LeapC.dll", leap_dll)
reg("add", OPENXR, "/v", "ActiveRuntime", "/t", "REG_SZ", "/d", win(tests / "mock_runtime.json"), "/f")

print("Layer einrichten")
check(run(build / "bin" / "VR-Assistent.exe", "--install-layer") == 0, "Einrichtung meldet Erfolg")
check((installed / "VrAssistentLayer.dll").exists() and (installed / "VrAssistentLayer.json").exists(), "Dateien liegen im Programmordner")

if wanted("rennen"):
    print("Rennen mit Händen")
    configure(config)
    # Die Hände erscheinen erst, wenn Modell und Shader im Hintergrund fertig sind, daher die Ladezeit.
    code, text, frames, hands, bad = simulate("rennen", shots="80", SIM_LOADING_MS="3000", SIM_CAR="bmwm4gt3")
    check(code == 0 and text.endswith("OK"), f"iRacing-Attrappe läuft fehlerfrei, Direct3D-Zustand unverändert ({text!r})")
    check(hands > 30, f"Hände in {hands} von {frames} Bildern")
    check(bad == 0, f"{bad} Regelverstöße gegen OpenXR")
    check("Lenkrad: BMW M4 GT3" in read(app_data / "layer.log"), "Auto wird an der Telemetrie erkannt")
    check(green_share(out / "rennen_80.bmp") < 0.0001, "Das Lenkrad selbst bleibt unsichtbar")

if wanted("vorsichtig"):
    print("Betrieb der Layer: vorsichtig und nur geladen")
    for mode, name in ((1, "vorsichtig"), (2, "nur_geladen")):
        (app_data / "layer.log").unlink(missing_ok=True)
        configure(config + f"layer_mode = {mode}\n")
        code, text, frames, hands, bad = simulate(name, frames=60, SIM_LOADING_MS="3000", SIM_CAR="bmwm4gt3", SIM_DEPTH="1")
        log = read(app_data / "layer.log")
        check(code == 0 and bad == 0, f"{name}: keine Fehler")
        check((hands > 20) == (mode == 1), f"{name}: Hände in {hands} von {frames} Bildern")
        check("Instanz fuer iRacing-Attrappe, 2 Erweiterungen" in read(out / f"{name}_laufzeit.log"), f"{name}: Die Laufzeit bekommt genau die Wünsche des Spiels")
        check("Tiefenbild" not in log, f"{name}: Das Tiefenbild bleibt unberührt")
        check(("Sitzung läuft" in log) == (mode == 1), f"{name}: Protokoll passt")
        print(*("          " + l[11:] for l in log.splitlines()), sep="\n")

if wanted("stabil"):
    print("Hand-Stabilisator, ein eigenes Programm")
    (out / "hinweise.txt").unlink(missing_ok=True)
    (app_data / "layer.log").unlink(missing_ok=True)
    (out / "halt").unlink(missing_ok=True)
    # Ausgeblendet werden die Hände trotzdem gelesen, und ohne Grafikkarte geht es so viel schneller.
    configure(config + "hands_enabled = 0\n")
    helper = start(build / "bin" / "Hand-Stabilisator.exe", LEAP_FLICKER="1")
    check(wait_for(lambda: "hand_on_object" in read(out / "hinweise.txt"), 20), f"bittet Ultraleap um den Modus für haltende Hände ({read(out / 'hinweise.txt').strip()})")
    run(tests / "stream_check.exe", win(out / "strom.txt"), LEAP_FLICKER="1")
    stream = [float(n) for n in re.findall(r"[\d.]+", read(out / "strom.txt"))]
    print("          " + read(out / "strom.txt").strip())
    check(len(stream) == 6 and stream[0] > 200 and stream[1] >= 0.97 * stream[0], "liefert beide Hände, obwohl der Sensor jede fast ein Fünftel der Zeit verliert")
    check(len(stream) == 6 and stream[4] > 0.1 * stream[0] and stream[5] < 25, "füllt die Lücken ohne Sprünge")
    (out / "stabil.txt").unlink(missing_ok=True)
    sim = start(tests / "iRacingSim64DX11.exe", 100000, win(out / "stabil.txt"), MOCK_NAME="stabil", SIM_STOP=win(out / "halt"), SIM_LOADING_MS="3000", SIM_CAR="bmwm4gt3", LEAP_FLICKER="1")
    check(wait_for(lambda: "kommen vom Hand-Stabilisator" in read(app_data / "layer.log"), 40), "die Layer in iRacing übernimmt seine Hände")
    time.sleep(2)
    stop(helper, "Hand-Stabilisator.exe")
    check(wait_for(lambda: "kommen wieder direkt vom Sensor" in read(app_data / "layer.log"), 20), "und liest den Sensor wieder selbst, wenn er beendet wird")
    (out / "halt").write_text("")
    check(sim.wait(60) == 0 and "VERSTOSS" not in read(out / "stabil_laufzeit.log"), "das Rennen läuft dabei fehlerfrei weiter")

if wanted("verloren"):
    print("Sensor verliert die Hände, dann wird geschaltet")
    configure(config)
    # Ab Bild 45 sieht der Sensor nichts mehr, ab Bild 80 geht es mit jedem Bild einen Gang hoch.
    code, text, frames, hands, bad = simulate("verloren", frames=110, shots="40,74,78,98", SIM_LOADING_MS="3000", SIM_CAR="bmwm4gt3",
                                              SIM_LOSE="45", SIM_SHIFT="80", MOCK_STILL="1")
    seen, parked, later, shifted = (out / f"verloren_{n}.bmp" for n in (40, 74, 78, 98))
    before, after = hand_share(seen), hand_share(parked)
    check(after > 0.5 * before > 0.005, f"Hände bleiben zu sehen ({before:.1%} des Bildes gemessen, {after:.1%} ohne Sensor)")
    still = [difference(parked, later, side) for side in (0, 1)]
    check(max(still) < 0.0001, f"und halten still (links {still[0]:.3%}, rechts {still[1]:.3%} verändert)")
    moved = [difference(later, shifted, side) for side in (0, 1)]
    check(moved[0] < 0.0001 and moved[1] > 0.001, f"Hochschalten bewegt nur die rechte Hand (links {moved[0]:.3%}, rechts {moved[1]:.3%} verändert)")
    check(code == 0 and bad == 0, "auch damit keine Fehler")

if wanted("umriss"):
    print("Lenkrad ausrichten")
    configure(config + "wheel_outline = 1\n")
    code, text, frames, hands, bad = simulate("umriss", shots="80", SIM_LOADING_MS="3000", SIM_CAR="dallarap217")
    check("Lenkrad: Dallara P217" in read(app_data / "layer.log"), "Anderes Auto, anderes Lenkrad")
    check(green_share(out / "umriss_80.bmp") > 0.005, f"Umriss ist zu sehen ({green_share(out / 'umriss_80.bmp'):.2%} des Bildes)")
    check(code == 0 and bad == 0, "auch damit keine Fehler")

if wanted("buttonbox"):
    print("Nummernpad als Buttonbox")
    # Rote Tasten, grün ist die 5. Die Attrappe hält sie in den Bildern 80 bis 99 gedrückt.
    configure(config + "pad_enabled = 1\npad_size_percent = 200\npad_5_color = 2\npad_5_label = Pit Limiter\n" +
                                         "".join(f"pad_{key}_color = 1\n" for key in (1, 2, 3, 4, 6, 7, 8, 9)))
    code, text, frames, hands, bad = simulate("buttonbox", frames=110, shots="70,90", SIM_LOADING_MS="3000", SIM_KEY="101")
    shots = [out / "buttonbox_70.bmp", out / "buttonbox_90.bmp"]
    red = pixel_share(shots[1], lambda r, g, b: r > 110 and g < 60 and b < 60)
    check(red > 0.002, f"Tasten sind im Cockpit zu sehen ({red:.2%} des Bildes)")
    loose, held = (pixel_share(shot, lambda r, g, b: g > 150 and r < 110 and b < 140) for shot in shots)
    check(loose < 0.00002 and held > 0.0002, f"Gedrückte Taste leuchtet ({loose:.3%} des Bildes vorher, {held:.3%} gedrückt)")
    check(code == 0 and bad == 0, "auch damit keine Fehler")

if wanted("tausch"):
    print("Getauschte und neue Funktionen")
    # 4 und 5 getauscht, auf 8 die Werkstaste F3, auf 1 ein Boxenbefehl, 2 wie aufgedruckt. Auf 00 liegt eine
    # Funktion, die das Signal einer freien Taste bekommt (/), daneben muss die 0 eine 0 bleiben.
    configure(config + """pad_enabled = 1
pad_size_percent = 200
pad_4_label = ABS
pad_4_signal = 101
pad_5_label = TC
pad_5_color = 2
pad_5_signal = 100
pad_8_label = Abstand
pad_8_signal = 114
pad_1_label = Reifen links
pad_1_command = 5
pad_2_label = Licht
pad_doublezero_label = Funk
""")
    app = start(build / "bin" / "VR-Assistent.exe", "--tray", MOCK_NAME="tausch_app")
    check(wait_for(lambda: "gestartet" in read(app_data / "app.log"), 20), "Programm läuft im Infobereich")
    code, text, frames, hands, bad = simulate("tausch", frames=182, shots="50,64", SIM_LOADING_MS="4000", SIM_CAR="bmwm4gt3",
                                              SIM_KEYS="101,100,104,97,98,00,96")
    received = dict(line.split(":", 1) for line in text.splitlines() if ":" in line)
    print("          gedrückt: 5 4 8 1 2 00 0, angekommen:", received)
    expected = "100 100- 101 101- 114 114- 98 98- 111 111- 96 96-"
    check(received.get("Nachrichten", "").split() == expected.split(), "iRacing bekommt die Tasten der getauschten Funktionen")
    if not wine:  # Wine reicht Rohdaten weiter, bevor ein Programm die Taste ersetzen kann
        check(received.get("Rohdaten", "").split() == expected.split(), "auch in den Rohdaten der Tastatur")
    check(received.get("Befehle", "").split() == ["9/3/0", "9/5/0"], "Boxenbefehl wählt die linken Reifen an")
    loose, held = (pixel_share(out / f"tausch_{n}.bmp", lambda r, g, b: g > 150 and r < 110 and b < 140) for n in (50, 64))
    check(loose < 0.00002 and held > 0.0002, f"die wirklich gedrückte Taste leuchtet ({loose:.3%} des Bildes vorher, {held:.3%} gedrückt)")
    check(code == 0 and bad == 0, "auch damit keine Fehler")
    stop(app, "VR-Assistent.exe")

if wanted("abgelehnt"):
    print("Laufzeit lehnt die Hand-Ebenen ab")
    configure(base)
    code, text, frames, hands, bad = simulate("abgelehnt", SIM_LOADING_MS="3000", MOCK_REJECT="1")
    check("mit Händen abgelehnt" in read(app_data / "layer.log"), "Laufzeit hat die Hände wirklich abgelehnt")
    check(code == 0 and frames >= 90 and bad == 0, "Spiel läuft ohne Hände normal weiter")

if wanted("grafik"):
    print("Spiel ohne Direct3D 11")
    configure(base)
    code, text, frames, hands, bad = simulate("grafik", frames=30, SIM_OTHER_GRAPHICS="1")
    check(code == 0 and frames >= 30 and hands == 0 and bad == 0, f"läuft ungestört ohne Hände ({text!r})")

# Welche Achsen das Spiel für sein Cockpit benutzt, ist ihm überlassen. Für den Fahrer darf das keinen Unterschied machen.
for part, roll in (("kalibrieren", "0"), ("verdreht", "180")):
    if not wanted(part):
        continue
    print("Selbstkalibrierung" + (", Achsen des Spiels stehen auf dem Kopf" if roll != "0" else ""))
    # Lenkrad und Sensor stehen woanders als eingestellt (rigWheel und rigMount in test_hands.h).
    # Hände aus: Gemessen wird trotzdem, und ohne Grafikkarte liefe es sonst mit 4 Bildern je Sekunde.
    configure("hands_enabled = 0\nhands_mode = 1\nhands_resolution = 256\npad_enabled = 1\n")
    for name in ("halt", "zentriert"):
        (out / name).unlink(missing_ok=True)

    def setting(name):
        found = re.search(rf"^{name} = (-?[\d.]+)", read(app_data / "config.ini"), re.M)
        return float(found.group(1)) if found else 0.0

    def off(**wanted_values):
        return max(abs(setting(name) - value) for name, value in wanted_values.items())

    app = start(build / "bin" / "VR-Assistent.exe", "--tray", MOCK_NAME=part + "_app")
    sim = start(tests / "iRacingSim64DX11.exe", 100000, win(out / f"{part}.txt"), MOCK_NAME=part, SIM_SPACE_ROLL=roll, SIM_CAR="bmwm4gt3",
                MOCK_SHOTS=",".join(str(n) for n in range(100, 2000, 300)), SIM_STEER="1", SIM_STOP=win(out / "halt"), LEAP_STEER="1", MOCK_LOOK="1",
                MOCK_RECENTER=win(out / "zentriert"))
    begin = time.time()
    check(wait_for(lambda: setting("real_wheel_known") == 1, 90), "beginnt im stehenden Auto von selbst und gelingt")
    print(f"          nach {time.time() - begin:.0f} s")
    position = off(real_wheel_x_mm=25, real_wheel_y_mm=-310, real_wheel_z_mm=-470)
    angle = off(real_wheel_tilt_deg=28, real_wheel_yaw_deg=-4)
    check(position < 20 and angle < 3, f"findet das Lenkrad (höchstens {position:.0f} mm und {angle:.1f}° daneben)")
    angle = off(sensor_tilt_down_deg=9, sensor_yaw_deg=-4, sensor_roll_deg=3)
    check(angle < 3, f"und den Sitz des Sensors (höchstens {angle:.1f}° daneben)")
    check(setting("wheel_bmwm4gt3_enabled") == 1 and setting("wheel_outline") == 1, "zeigt danach den Umriss zum Prüfen")
    time.sleep(3)
    before = setting("real_wheel_x_mm")
    (out / "zentriert").write_text("")  # verschiebt alles um 8 cm und dreht es um 0,15 Radiant
    shifted = 25 * 0.989 + -470 * 0.149 - 80
    check(wait_for(lambda: abs(setting("real_wheel_x_mm") - shifted) < 25, 20), f"folgt neuem Zentrieren ({before:.0f} -> {setting('real_wheel_x_mm'):.0f}, soll {shifted:.0f} mm)")
    (out / "halt").write_text("")
    check(sim.wait(60) == 0, "Rennen läuft daneben fehlerfrei")
    stop(app, "VR-Assistent.exe")
    shots = sorted(out.glob(part + "_[0-9]*.bmp"), key=lambda path: int(path.stem.split("_")[1]))
    panel = max((pixel_share(shot, lambda r, g, b: abs(r - 70) < 14 and abs(g - 150) < 14 and b > 235) for shot in shots), default=0)
    check(panel > 0.0005, f"Anleitung ist in der Brille zu sehen ({panel:.2%} des Bildes)")
    upright, turned = map(sum, zip(*map(bar_side, shots)))
    check(upright > 3 * turned and upright > 20, f"und steht richtig herum (Balken unten {upright}, oben {turned} Pixel)")
    report = read(app_data / "testfahrt.txt")
    (out / f"{part}_fahrt.txt").write_text(report, encoding="utf-8")
    check("Laufzeit: Pimax OpenXR (Test)" in report and "SolarAltitude | Typ 4" in report and "neu zentriert" in report and "UserName" not in report,
          "Protokoll der Fahrt ist vollständig und ohne Namen")
    check("VERSTOSS" not in read(out / f"{part}_laufzeit.log"), "keine Regelverstöße gegen OpenXR")

if wanted("verdecken"):
    print("Vom Cockpit verdeckt")
    # Die Attrappe zeichnet ihr Lenkrad (gameWheel in test_hands.h) und gibt die Tiefe dazu ab. Sie muss die
    # abgelegten Hände genauso verdecken wie das nachgebaute Lenkrad an derselben Stelle.
    # Ohne Schatten: Die gäbe es nur mit Tiefenbild auch auf dem Cockpit.
    here = config + "hands_shadows = 0\n" + "".join(f"wheel_bmwm4gt3_{k} = {v}\n" for k, v in {"x_mm": -15, "y_mm": -285, "z_mm": -500, "tilt_deg": 22}.items())
    runs = {"modell": ("hands_game_depth = 0\n", "bmwm4gt3", {}), "tiefe": ("", "bmwm4gt3", {}), "kopie": ("", "bmwm4gt3", {"MOCK_DEPTH_COPY": "1"}),
            "fremd_ohne": ("hands_game_depth = 0\n", "ferrari296gt3", {}), "fremd_mit": ("", "ferrari296gt3", {})}
    shots = {}
    for name, (extra, car, env) in runs.items():
        configure(here + extra)
        # Die ersten 30 Bilder wird geladen, erst danach sind die Hände sicher gemessen. Abgelegt brauchen
        # sie einen Moment, bis sie ganz ruhig liegen.
        lose, last = ({"SIM_LOSE": "40"}, 95) if car == "bmwm4gt3" else ({}, 40)
        code, text, frames, hands, bad = simulate("verdecken_" + name, frames=last + 2, shots=str(last), LEAP_STILL="1", SIM_LOADING_MS="3000", SIM_CAR=car, SIM_DEPTH="1",
                                                  MOCK_STILL="1", **lose, **env)
        shots[name] = out / f"verdecken_{name}_{last}.bmp"
        check(code == 0 and bad == 0 and hands > 20, f"{name}: keine Fehler, Hände in {hands} von {frames} Bildern")
    log = read(app_data / "layer.log")
    check("Tiefenbild des Spiels ist brauchbar" in log, "Tiefenbild wird erkannt und geprüft")
    compare = lambda one, two: max(difference(shots[one], shots[two], side) for side in (0, 1))
    check(compare("tiefe", "kopie") < 0.0001, f"auch über eine Kopie gleich ({compare('tiefe', 'kopie'):.3%} verändert)")
    check(compare("tiefe", "modell") < 0.002, f"verdeckt wie das nachgebaute Lenkrad ({compare('tiefe', 'modell'):.3%} verändert)")
    # Dort verschwinden nur Daumen und Fingerteile hinter dem Kranz. Gleiche Szenen unterscheiden sich um höchstens 0,005 %.
    check(compare("fremd_mit", "fremd_ohne") > 0.0005, f"verdeckt auch in einem fremden Auto ({compare('fremd_mit', 'fremd_ohne'):.3%} verändert)")

if wanted("schatten"):
    print("Schatten der Hände und Arme")
    # Buttonbox dicht unter der rechten Hand, damit auch auf ihr ein Schatten liegt.
    scene = config + "pad_enabled = 1\npad_x_mm = 150\npad_y_mm = -430\npad_z_mm = -380\npad_tilt_deg = 60\n"
    runs = {"aus": "hands_shadows = 0\n", "an": "", "ohne_tiefe": "hands_game_depth = 0\n", "ohne_tiefe_aus": "hands_game_depth = 0\nhands_shadows = 0\n"}
    shots = {}
    for name, extra in runs.items():
        configure(scene + extra)
        code, text, frames, hands, bad = simulate("schatten_" + name, frames=42, shots="40", LEAP_STILL="1", SIM_LOADING_MS="3000", SIM_CAR="bmwm4gt3", SIM_DEPTH="1",
                                                  MOCK_STILL="1")
        shots[name] = out / f"schatten_{name}_40.bmp"
        check(code == 0 and bad == 0 and hands > 20, f"{name}: keine Fehler, Hände in {hands} von {frames} Bildern")
        # So lange hält die Layer den Spiel-Thread auf. Ohne Grafikkarte zeichnet die CPU nebenher, das verfälscht nach oben.
        spent = sorted(map(int, re.findall(r"Layer +(\d+) us .*Haende 2", read(app_data / "testfahrt.txt"))))
        print(f"          Zeit im Spiel je Bild: {spent[len(spent) // 2] if spent else '?'} Mikrosekunden (Mitte aus {spent})")
    darker, brighter = brightness_change(shots["aus"], shots["an"])
    check(min(darker) > 0.003 and max(brighter) < 0.0002, f"verdunkeln nur, in beiden Augen ({darker[0]:.2%} und {darker[1]:.2%} dunkler, {max(brighter):.3%} heller)")
    alone, brighter = brightness_change(shots["ohne_tiefe_aus"], shots["ohne_tiefe"])
    check(0.0005 < min(alone) and max(alone) < min(darker) and max(brighter) < 0.0002, f"ohne Tiefenbild nur auf Händen und Buttonbox ({min(alone):.2%} dunkler)")

if wanted("finden"):
    print("Lenkrad im Spiel finden")

    def setting(name):
        found = re.search(rf"^{name} = (-?[\d.]+)", read(app_data / "config.ini"), re.M)
        return float(found.group(1)) if found else 0.0

    for name, car, key, radius in (("unbekanntes Auto", "ferrari296gt3", "wheel_other1_", 16), ("BMW M4 GT3", "bmwm4gt3", "wheel_bmwm4gt3_", 15)):
        configure("hands_enabled = 0\nhands_mode = 1\nhands_resolution = 256\nreal_wheel_known = 1\n")
        (out / "halt").unlink(missing_ok=True)
        app = start(build / "bin" / "VR-Assistent.exe", "--tray", MOCK_NAME="finden_app")
        sim = start(tests / "iRacingSim64DX11.exe", 100000, win(out / "finden.txt"), MOCK_NAME="finden", SIM_CAR=car, SIM_STEER="1", SIM_DEPTH="1",
                    SIM_STOP=win(out / "halt"), LEAP_STEER="1", MOCK_LOOK="1")
        begin = time.time()
        check(wait_for(lambda: setting(key + "found") == 1, 60), f"{name}: gelingt im stehenden Auto von selbst")
        print(f"          nach {time.time() - begin:.0f} s")
        place = max(abs(setting(key + k) - v) for k, v in {"x_mm": -15, "y_mm": -285, "z_mm": -500}.items())
        angle = max(abs(setting(key + "tilt_deg") - 22), abs(setting(key + "yaw_deg")))
        check(place < 8 and angle < 1.5, f"Lage stimmt (höchstens {place:.0f} mm und {angle:.1f}° daneben)")
        thick = setting(key + "grip_radius_mm")
        check(abs(thick - radius) < 3, f"Griff stimmt ({thick * 2:.0f} statt {radius * 2} mm dick)")
        (out / "halt").write_text("")
        check(sim.wait(60) == 0, "Rennen läuft daneben fehlerfrei")
        stop(app, "VR-Assistent.exe")
        check("VERSTOSS" not in read(out / "finden_laufzeit.log"), "keine Regelverstöße gegen OpenXR")

if wanted("werte"):
    print("Werte aus dem Auto auf den Tasten")
    keys = config + "hands_enabled = 0\npad_enabled = 1\npad_size_percent = 200\npad_x_mm = -60\npad_y_mm = 0\npad_z_mm = -220\npad_tilt_deg = 0\npad_lean_deg = 0\npad_7_label = TC +\npad_8_label = Bremse vorne\npad_9_label = ABS +\n"
    amber = lambda path: pixel_share(path, lambda r, g, b: r > 120 and 0.55 * r < g < 0.85 * r and b < 0.5 * r)
    configure(keys)
    # Ab Bild 60 schaltet die Attrappe in jedem Bild hoch und verstellt dabei die Traktionskontrolle.
    code, text, frames, hands, bad = simulate("werte", shots="55,85", SIM_LOADING_MS="3000", SIM_CAR="bmwm4gt3", SIM_SHIFT="60", MOCK_STILL="1")
    first, second = out / "werte_55.bmp", out / "werte_85.bmp"
    check(code == 0 and bad == 0, "keine Fehler")
    check(amber(first) > 0.0003, f"Werte sind zu sehen ({amber(first):.3%} des Bildes)")
    change = max(difference(first, second, side) for side in (0, 1))
    check(0.0001 < change < 0.01, f"und folgen dem Auto ({change:.3%} verändert)")
    configure(keys + "pad_values = 0\n")
    code, text, frames, hands, bad = simulate("werte_aus", shots="55", SIM_LOADING_MS="3000", SIM_CAR="bmwm4gt3", MOCK_STILL="1")
    check(code == 0 and amber(out / "werte_aus_55.bmp") < 0.00001, "lassen sich abschalten")

if wanted("greifen"):
    print("Ungesehene Hand greift zur Buttonbox")
    # Die Attrappe hält die 5 in den Bildern 80 bis 99 gedrückt, da sieht der Sensor schon lange nichts mehr.
    moved = {}
    for name, extra in (("greifen", ""), ("greifen_aus", "pad_reach = 0\n")):
        configure(config + "pad_enabled = 1\n" + extra)
        code, text, frames, hands, bad = simulate(name, frames=102, shots="79,98", SIM_LOADING_MS="3000", SIM_CAR="bmwm4gt3", SIM_LOSE="40", SIM_KEY="101",
                                                  MOCK_STILL="1")
        check(code == 0 and bad == 0, f"{name}: keine Fehler")
        moved[name] = [difference(out / f"{name}_79.bmp", out / f"{name}_98.bmp", side) for side in (0, 1)]
    left, right = moved["greifen"]
    check(right > 0.01 > 10 * left, f"rechte Hand geht zur Taste, linke bleibt am Lenkrad (links {left:.3%}, rechts {right:.3%} verändert)")
    check(moved["greifen_aus"][1] < 0.3 * right, f"lässt sich abschalten (rechts {moved['greifen_aus'][1]:.3%} verändert)")
    yellow = pixel_share(out / "greifen_79.bmp", lambda r, g, b: r > 90 and 0.6 * r < g < r and b < 0.45 * g)
    check(yellow > 0.0005, f"Handschuhe tragen die Farbe des Rennanzugs ({yellow:.2%} des Bildes gelb)")

if wanted("kerb"):
    print("Zittern auf dem Kerb")
    moved = {}
    for name, extra in (("kerb", ""), ("kerb_aus", "hands_shake = 0\n")):
        configure(config + extra)
        code, text, frames, hands, bad = simulate(name, frames=84, shots="78,79,80", SIM_LOADING_MS="3000", SIM_CAR="bmwm4gt3", SIM_LOSE="40", SIM_KERB="1",
                                                  MOCK_STILL="1")
        check(code == 0 and bad == 0, f"{name}: keine Fehler")
        moved[name] = max(difference(out / f"{name}_78.bmp", out / f"{name}_{n}.bmp", side) for side in (0, 1) for n in (79, 80))
    spent = [float(v) for v in re.findall(r"256 Pixel (\d+\.\d+) ms", read(app_data / "testfahrt.txt"))]
    check(max(spent, default=0) > 0, f"Zeichenzeit der Grafikkarte wird gemessen ({max(spent, default=0):.1f} ms)")
    check(moved["kerb"] > 0.0005, f"Hände zittern ({moved['kerb']:.3%} verändert)")
    check(moved["kerb_aus"] < 0.0001, f"lässt sich abschalten ({moved['kerb_aus']:.3%} verändert)")

if wanted("fremd"):
    print("Fremdes OpenXR-Programm")
    configure(base)
    other = tests / "AnderesSpiel.exe"
    shutil.copy(tests / "iRacingSim64DX11.exe", other)
    code, text, frames, hands, bad = simulate("fremd", exe=other, frames=30)
    check(code == 0 and hands == 0 and bad == 0, "Layer bleibt dort untätig")

if wanted("ohne_sensor"):
    print("Ohne Ultraleap-Software")
    configure(base)
    leap_dll.unlink()
    code, text, frames, hands, bad = simulate("ohne_sensor", frames=30)
    check(code == 0 and hands == 0 and bad == 0, "Spiel läuft ohne Hände")
    shutil.copy(tests / "LeapC.dll", leap_dll)

if wanted("menue"):
    print("Menü in der Brille und Übergabe an das Rennen")
    configure(base)
    app_log = app_data / "app.log"
    ui = start(tests / "iRacingUI.exe")
    app = start(build / "bin" / "VR-Assistent.exe", MOCK_NAME="menue", MOCK_SHOTS="90")
    check(wait_for(lambda: "Brille übernommen" in read(app_log), 30), "Menü erscheint automatisch, sobald iRacing offen ist")
    check(wait_for(lambda: (out / "menue_90.bmp").exists(), 90), "Bilder kommen in der Brille an")
    if not wine:  # Wine kann keine Fenster aufnehmen
        # Farben aus fake_ui.cpp
        share = color_share(out / "menue_90.bmp", 230, 60, 40)
        check(share > 0.003, f"iRacing-Fenster ist auf der Leinwand zu sehen (rote Schaltfläche: {share:.3%} des Bildes)")
        print("          Windows meldet:", read(out / "zeiger.txt").strip())
        share = color_share(out / "menue_90.bmp", 0, 255, 0)
        check(share > 0.0001, f"Mauszeiger ist auf der Leinwand zu sehen (grüner Zeiger: {share:.3%} des Bildes)")
    begin = time.time()
    sim = start(tests / "iRacingSim64DX11.exe", 200, win(out / "uebergabe.txt"), MOCK_NAME="uebergabe")
    check(wait_for(lambda: "Brille freigegeben" in read(app_log), 10), "Brille wird beim Start der Simulation freigegeben")
    print(f"          nach {time.time() - begin:.1f} s")
    # Ohne Grafikkarte zeichnet der Prozessor die Hände langsamer, als die Attrappe Bilder abgibt. Der
    # Rückstand wird beim Beenden aufgeholt (ohne Hände endet sie sofort), daher die lange Frist.
    check(sim.wait(180) == 0, "Rennen läuft daneben fehlerfrei")
    check(wait_for(lambda: read(app_log).count("Brille übernommen") >= 2, 15), "Nach dem Rennen kommt das Menü zurück")
    log = read(out / "menue_laufzeit.log")
    sessions = [tuple(map(int, m)) for m in re.findall(r"ENDE: (\d+) Bilder, davon (\d+) mit Haenden, (\d+) Verstoesse", log)]
    check(len(sessions) >= 1 and sessions[0][0] >= 90 and "VERSTOSS" not in log and all(s[2] == 0 for s in sessions),
          f"keine Regelverstöße gegen OpenXR im Menü (abgeschlossene Sitzungen: {sessions})")
    print(*("          " + l for l in log.splitlines() if "VERSTOSS" in l), sep="\n")
    stop(app, "VR-Assistent.exe")
    stop(ui, "iRacingUI.exe")

print("Layer entfernen")
check(run(build / "bin" / "VR-Assistent.exe", "--uninstall-layer") == 0, "Entfernen meldet Erfolg")
check(not installed.exists(), "Programmordner ist aufgeräumt")
code, text, frames, hands, bad = simulate("ohne_layer", frames=30)
check(code == 0 and hands == 0, "Spiel läuft danach ohne Layer")

leap_dll.unlink(missing_ok=True)
reg("delete", OPENXR, "/v", "ActiveRuntime", "/f")
for name in ("app.log", "layer.log", "testfahrt.txt", "kalibrierung.txt", "config.ini"):
    if (app_data / name).exists():
        shutil.copy(app_data / name, out / name)
print("\nALLES BESTANDEN" if not failures else f"\n{len(failures)} FEHLGESCHLAGEN")
sys.exit(1 if failures else 0)
