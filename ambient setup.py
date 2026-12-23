# Screen ambient light for the ESP32 LED controller
# Install once:  pip install mss numpy pystray pillow      Run:  pythonw ambient_app.py
import json, socket, sys, threading, time, webbrowser, pathlib, urllib.request
import tkinter as tk
import numpy as np
import mss
import pystray
from PIL import Image

RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"

def startup(enable=None):
    """Read or change 'start with Windows' for the current user."""
    import winreg
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_ALL_ACCESS) as key:
        if enable is True:
            exe = pathlib.Path(sys.executable).with_name("pythonw.exe")
            cmd = f'"{exe}" "{pathlib.Path(__file__).resolve()}" --background'
            winreg.SetValueEx(key, "AmbientLEDs", 0, winreg.REG_SZ, cmd)
        elif enable is False:
            try: winreg.DeleteValue(key, "AmbientLEDs")
            except FileNotFoundError: pass
        else:
            try: return bool(winreg.QueryValueEx(key, "AmbientLEDs"))
            except FileNotFoundError: return False

CFG = pathlib.Path.home() / ".ambient_leds.json"
DEFAULTS = {"ESP32 address": "myleds.local", "LEDs on left side": 40, "LEDs on top": 60,
            "LEDs on right side": 40, "LEDs on bottom": 60, "Start shift (LEDs)": 0, "Monitor number": 1}

FPS = 12          # lower (for example 8) uses less CPU
STEP = 8          # read every 8th pixel in each direction

def segments(band, n, axis):
    """Average an edge band into n colours along the given axis."""
    line = band.mean(axis=1 - axis)
    size = len(line)
    a = np.arange(n) * size // max(n, 1)
    b = np.maximum(a + 1, (np.arange(n) + 1) * size // max(n, 1))
    total = np.vstack([np.zeros(3), line.cumsum(axis=0)])
    return (total[b] - total[a]) / (b - a)[:, None]

def sketch_areas(data, w, h):
    """Corners of the screen area to copy for each LED in use, based on the sketch."""
    pts = np.array([q.split(",") for q in data["d"].split(";")], float)
    dist = np.r_[0, np.cumsum(np.hypot(*np.diff(pts, axis=0).T))]
    off = set()
    for item in filter(None, data["k"].split(",")):
        a, _, b = item.partition("-")
        off.update(range(int(a), int(b or a) + 1))
    n = data["n"]
    at = np.array([(i - 0.5) * dist[-1] / n for i in range(1, n + 1) if i not in off])
    xy = np.c_[np.interp(at, dist, pts[:, 0]), np.interp(at, dist, pts[:, 1])]
    low, size = pts.min(axis=0), np.ptp(pts, axis=0)
    uv = (xy - low) / np.maximum(size, 1)
    for k in (0, 1):                       # a nearly straight strip
        if size[k] < 0.15 * size[1 - k]:
            uv[:, k] = 0
    rows = np.arange(len(uv))
    edge = np.argmin(np.c_[uv[:, 0], 1 - uv[:, 0], uv[:, 1], 1 - uv[:, 1]], axis=1)
    uv[rows, edge // 2] = edge % 2         # move to the nearest screen edge
    x = (uv[:, 0] * w * 0.9).astype(int)
    y = (uv[:, 1] * h * 0.9).astype(int)
    return y, np.minimum(y + h // 10 + 1, h), x, np.minimum(x + w // 10 + 1, w)

def area_means(img, areas):
    """Average colour of many areas at once."""
    y0, y1, x0, x1 = areas
    s = np.zeros((img.shape[0] + 1, img.shape[1] + 1, 3), np.int64)
    s[1:, 1:] = img.cumsum(axis=0, dtype=np.int64).cumsum(axis=1)
    return (s[y1, x1] - s[y0, x1] - s[y1, x0] + s[y0, x0]) / ((y1 - y0) * (x1 - x0))[:, None]

class App:
    def __init__(self, root):
        self.root, self.running, self.thread, self.error = root, False, None, ""
        root.title("Screen ambient light")
        try:
            saved = json.loads(CFG.read_text())
        except (OSError, ValueError):
            saved = {}
        self.vars = {}
        for row, (name, value) in enumerate(DEFAULTS.items()):
            tk.Label(root, text=name).grid(row=row, column=0, sticky="w", padx=10, pady=3)
            self.vars[name] = tk.StringVar(value=saved.get(name, value))
            tk.Entry(root, textvariable=self.vars[name]).grid(row=row, column=1, padx=10)
        self.reverse = tk.BooleanVar(value=saved.get("reverse", False))
        tk.Checkbutton(root, text="Strip runs anticlockwise", variable=self.reverse).grid(columnspan=2)
        self.sat = tk.Scale(root, from_=50, to=250, orient="horizontal", label="Colour boost %", length=300)
        self.sat.set(130)
        self.smooth = tk.Scale(root, from_=0, to=90, orient="horizontal", label="Smoothing %", length=300)
        self.smooth.set(50)
        self.sat.grid(columnspan=2)
        self.smooth.grid(columnspan=2)
        self.button = tk.Button(root, text="Start sync", command=self.toggle, width=30)
        self.button.grid(columnspan=2, pady=6)
        tk.Button(root, text="Open colour controls", width=30,
                  command=lambda: webbrowser.open("http://" + self.vars["ESP32 address"].get())).grid(columnspan=2)
        self.status = tk.Label(root, text="Stopped", wraplength=300)
        self.status.grid(columnspan=2, pady=8)
        self.auto = tk.BooleanVar(value=startup())
        tk.Checkbutton(root, text="Start with Windows (hidden)", variable=self.auto,
                       command=lambda: startup(self.auto.get())).grid(columnspan=2, pady=4)
        self.sat.set(saved.get("sat", 130))
        self.smooth.set(saved.get("smooth", 50))
        self.values = (1.3, 0.5)
        self.background = "--background" in sys.argv
        self.requests = []                  # actions asked for from the tray icon
        menu = pystray.Menu(
            pystray.MenuItem("Settings", lambda: self.requests.append(root.deiconify), default=True),
            pystray.MenuItem("Start / stop sync", lambda: self.requests.append(self.toggle)),
            pystray.MenuItem("Quit", lambda: self.requests.append(self.quit)))
        self.icon = pystray.Icon("leds", Image.new("RGB", (64, 64), (255, 128, 48)), "Ambient LEDs", menu)
        self.icon.run_detached()
        root.protocol("WM_DELETE_WINDOW", root.withdraw)      # closing hides to the tray
        root.bind("<Unmap>", lambda e: root.withdraw() if e.widget is root and root.state() == "iconic" else None)
        if self.background:
            root.withdraw()
            root.after(500, self.toggle)
        self.tick()

    def quit(self):
        self.running = False
        self.icon.stop()
        self.root.destroy()

    def tick(self):
        while self.requests:
            action = self.requests.pop(0)
            action()
            if action == self.quit:
                return
        self.values = (self.sat.get() / 100, self.smooth.get() / 100)
        if self.error:
            self.running = False
            self.button.config(text="Start sync")
            self.status.config(text=self.error)
            self.error = ""
            if self.background:             # Wi-Fi may not be ready just after start-up
                self.root.after(10000, lambda: None if self.running else self.toggle())
        self.root.after(250, self.tick)

    def toggle(self):
        if self.running:
            self.running = False
            self.button.config(text="Start sync")
            self.status.config(text="Stopped")
            return
        if self.thread and self.thread.is_alive():
            return
        try:
            cfg = {k: v.get().strip() if k == "ESP32 address" else int(v.get()) for k, v in self.vars.items()}
        except ValueError:
            self.status.config(text="Enter whole numbers in the LED and monitor boxes.")
            return
        cfg["reverse"] = self.reverse.get()
        total = sum(cfg[k] for k in DEFAULTS if k.startswith("LEDs"))
        if not 1 <= total <= 600:
            self.status.config(text="The four sides must add up to 1 to 600 LEDs.")
            return
        CFG.write_text(json.dumps({**cfg, "sat": self.sat.get(), "smooth": self.smooth.get()}))
        self.running = True
        self.button.config(text="Stop sync")
        self.status.config(text=f"Syncing. Set Number of LEDs to {total} on the control page.")
        self.thread = threading.Thread(target=self.sync, args=(cfg,), daemon=True)
        self.thread.start()

    def sync(self, cfg):
        try:
            ip = socket.gethostbyname(cfg["ESP32 address"])
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            with urllib.request.urlopen(f"http://{ip}/api?m=1", timeout=4) as reply:   # switch to Monitor
                data = json.load(reply)
            last = areas = back = previous = None
            packets, still = [], 0
            with mss.mss() as cap:
                mon = cap.monitors[cfg["Monitor number"]]
                while self.running:
                    start = time.time()
                    shot = cap.grab(mon)
                    full = np.frombuffer(shot.raw, np.uint8).reshape(shot.height, shot.width, 4)
                    img = full[::STEP, ::STEP, 2::-1].copy()      # small picture, BGRA to RGB
                    sat, smooth = self.values
                    key = (img.tobytes(), sat, smooth)
                    still = still + 1 if key == previous else 0
                    previous = key
                    if still < FPS * 4:               # recalculate only while something is changing
                        h, w = img.shape[:2]
                        dy, dx = h // 10, w // 10
                        if data["d"]:               # your sketch sets the order
                            areas = areas or sketch_areas(data, w, h)
                            rgb = area_means(img, areas)
                        else:
                            rgb = np.concatenate([
                                segments(img[:, :dx], cfg["LEDs on left side"], 0)[::-1],
                                segments(img[:dy], cfg["LEDs on top"], 1),
                                segments(img[:, -dx:], cfg["LEDs on right side"], 0),
                                segments(img[-dy:], cfg["LEDs on bottom"], 1)[::-1]])
                        top = segments(img[:dy], 100, 1)    # used by "Back only"
                        result = []
                        for colours, old in ((rgb, last), (top, back)):
                            grey = colours.mean(axis=1, keepdims=True)
                            colours = np.clip(grey + (colours - grey) * sat, 0, 255)
                            if old is not None:
                                colours = old * smooth + colours * (1 - smooth)
                            result.append(colours)
                        last, back = result
                        out = last
                        if not data["d"]:
                            out = last[::-1] if cfg["reverse"] else last
                            out = np.roll(out, cfg["Start shift (LEDs)"], axis=0)
                        out = out.astype(np.uint8)
                        packets = [b"AB" + back.astype(np.uint8).tobytes()]
                        for first in range(0, len(out), 400):
                            head = b"AL" + first.to_bytes(2, "big") + bytes([first + 400 >= len(out)])
                            packets.append(head + out[first:first + 400].tobytes())
                    for packet in packets:
                        sock.sendto(packet, (ip, 4210))
                    rate = FPS if still < FPS * 4 else 4     # slow down on a still screen
                    time.sleep(max(0, 1 / rate - (time.time() - start)))
        except Exception as e:
            self.error = f"Sync stopped: {e}"

lock = socket.socket()                      # only one copy at a time
try:
    lock.bind(("127.0.0.1", 47321))
except OSError:
    sys.exit()
root = tk.Tk()
App(root)
root.mainloop()
