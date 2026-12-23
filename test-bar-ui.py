"""Run in a GTK desktop session. Exercise the settings pages offscreen."""
import sys
from pathlib import Path

root = Path(__file__).resolve().parent
sys.path.insert(0, str(root / 'modules/bar/.config/waybar/scripts'))
import customize as ui

Gtk, GLib, Gdk = ui.Gtk, ui.GLib, ui.Gdk
ui.a.NIRI = root / 'modules/niri/.config/niri/config.kdl'
panel = ui.Panel.__new__(ui.Panel)
panel.style = Gtk.CssProvider()
Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), panel.style, 800)
panel.paint()
panel.jobs, panel.tiles, panel.opened = [], [], False
panel.status, panel.s = Gtk.Label(), ui.a.DEFAULT.copy()
win = Gtk.OffscreenWindow()
body = ui.box(True)
body.set_size_request(280, 362)
win.add(body)
panel.head = ui.box()
body.add(panel.head)
panel.stack = Gtk.Stack()
body.pack_start(panel.stack, True, True, 0)

def visit(title):
    panel.page(title)
    win.show_all()
    loop = GLib.MainLoop()
    GLib.timeout_add(220, loop.quit)
    loop.run()
    assert len(panel.stack.get_children()) == 1
    sc = panel.stack.get_visible_child()
    return sc, sc.get_child().get_child()

sc, home = visit('Appearance')
assert not sc.get_vscrollbar().get_mapped()
buttons = [item for item in home if item.get_name() == 'nav']
assert len(buttons) == 3
for button in buttons:
    icon = button.get_child().get_children()[0]
    assert button.get_allocated_height() == 28
    assert icon.get_allocated_height() == icon.get_allocated_width() == 22
    assert icon.translate_coordinates(button, 0, 0) == (3, 3)
scales = [w for row in home for w in row if isinstance(w, ui.DragScale)]
assert len(scales) == 5
for scale in scales:
    for direction in (Gdk.ScrollDirection.UP, Gdk.ScrollDirection.DOWN, Gdk.ScrollDirection.SMOOTH):
        event = Gdk.Event.new(Gdk.EventType.SCROLL)
        event.window = scale.get_window()
        event.direction = direction
        event.delta_y = 1.
        before = scale.get_value()
        scale.emit('scroll-event', event)
        assert scale.get_value() == before

sc, keys = visit('Keybinds')
search = panel.head.get_children()[-1]
assert search.get_allocation().x + search.get_allocated_width() == body.get_allocated_width()
assert sc.get_vscrollbar().get_allocated_width() == 3
rows = [r for r in keys if isinstance(r, Gtk.Box)]
assert rows and all(r.get_allocated_width() < sc.get_vscrollbar().get_allocation().x for r in rows)
search.set_text('clipboard')
assert any(r.get_visible() for r in rows)
assert not all(r.get_visible() for r in rows)
win.destroy()
print('Settings geometry, scroll isolation and shortcut search passed')
