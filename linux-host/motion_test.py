import math
import time

import gi
gi.require_version("Gdk", "4.0")
gi.require_version("Gtk", "4.0")
from gi.repository import Gdk, GLib, Gtk

app = Gtk.Application()
first = time.monotonic()
ticks = 0
last_report = first

def paint(area, cr, width, height):
    elapsed = time.monotonic() - first
    cr.set_source_rgb(0.03, 0.07, 0.15)
    cr.paint()
    for index in range(12):
        phase = elapsed * (0.5 + index * 0.06) + index
        cr.set_source_rgb((index % 3) / 2, 0.3 + (index % 4) / 6, 0.9)
        cr.arc(width * (0.5 + 0.42 * math.sin(phase)),
               height * (0.5 + 0.4 * math.cos(phase * 1.2)), 70, 0, 2 * math.pi)
        cr.fill()

def tick(area, clock):
    global ticks, last_report
    ticks += 1
    now = time.monotonic()
    area.queue_draw()
    if now - last_report >= 3:
        print(f"Animation frame callbacks: {ticks}; {ticks / (now - last_report):.1f}/s", flush=True)
        ticks = 0
        last_report = now
    return True

def activate(application):
    application.hold()
    monitors = Gdk.Display.get_default().get_monitors()

    def attach():
        global last_report
        for monitor in monitors:
            connector = monitor.get_connector() or ""
            model = monitor.get_model() or ""
            if not (connector.startswith("Meta-") or "Virtual remote monitor" in model):
                continue
            window = Gtk.ApplicationWindow(application=application)
            area = Gtk.DrawingArea()
            area.set_draw_func(paint)
            area.add_tick_callback(tick)
            window.set_child(area)
            window.fullscreen_on_monitor(monitor)
            window.present()
            last_report = time.monotonic()
            print(f"Animation started on {connector} ({model})", flush=True)
            return False
        return True

    GLib.timeout_add(40, attach)

app.connect("activate", activate)
app.run([])
