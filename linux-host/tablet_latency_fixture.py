import time

import gi
gi.require_version("Gdk", "4.0")
gi.require_version("Gtk", "4.0")
from gi.repository import Gdk, GLib, Gtk

def draw(_area, cr, _width, _height):
    now = time.monotonic_ns()
    stamp = (0xA5 << 32) | (now // 1_000_000 & 0xFFFFFFFF)
    cr.set_source_rgb(.85, .85, .85)
    cr.paint()
    cr.set_source_rgb(.1, .2, .65)
    cr.rectangle(100 + (now / 2_000_000) % 1600, 460, 210, 200)
    cr.fill()
    for i in range(40):
        value = (stamp >> (39 - i)) & 1
        cr.set_source_rgb(value, value, value)
        cr.rectangle(80 + i * 32, 80, 28, 32)
        cr.fill()

def activate(app):
    app.hold()
    monitors = Gdk.Display.get_default().get_monitors()
    def attach():
        for monitor in monitors:
            if not (monitor.get_connector() or "").startswith("Meta-"):
                continue
            window = Gtk.ApplicationWindow(application=app)
            area = Gtk.DrawingArea()
            area.set_draw_func(draw)
            def tick(widget, _clock):
                widget.queue_draw()
                return True
            area.add_tick_callback(tick)
            window.set_child(area)
            window.fullscreen_on_monitor(monitor)
            window.present()
            print("Animated timestamp fixture started", flush=True)
            return False
        return True
    GLib.timeout_add(25, attach)

app = Gtk.Application()
app.connect("activate", activate)
app.run([])
