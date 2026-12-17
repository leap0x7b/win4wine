#!/usr/bin/env python3
"""Check session/xsettings.c, the session's XSETTINGS manager.

xvfb-run -a python3 tests/xsettings.py

The settings are read back from the selection owner's _XSETTINGS_SETTINGS
and decoded as the XSETTINGS specification lays them out; a second manager
leaves the first one alone. With GTK 3's Python bindings, GTK must take the
theme, icons, font and cursor theme from XSETTINGS over a settings.ini that
names others (the reason for the manager).
"""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from c_build import build  # noqa: E402
import ctypes  # noqa: E402
from Xlib import X, display  # noqa: E402

lib = build(['xsettings.c'], ('glib-2.0', 'xcb'))
if isinstance(lib, str):
    raise unittest.SkipTest(f'session/xsettings.c needs {lib} to build')
xcb = ctypes.CDLL('libxcb.so.1')
xcb.xcb_connect.restype = ctypes.c_void_p
xcb.xcb_connect.argtypes = [ctypes.c_char_p, ctypes.POINTER(ctypes.c_int)]
xcb.xcb_disconnect.argtypes = [ctypes.c_void_p]
lib.xsettings_serve.restype = ctypes.c_uint32
lib.xsettings_serve.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_int]


class Settings(ctypes.Structure):
    _fields_ = [
        ('cursor_theme', ctypes.c_char_p),
        ('cursor_size', ctypes.c_int),
        ('theme', ctypes.c_char_p),
        ('icon_theme', ctypes.c_char_p),
        ('font', ctypes.c_char_p),
        ('decoration_layout', ctypes.c_bool),
    ]


lib.xsettings_serve_settings.restype = ctypes.c_uint32
lib.xsettings_serve_settings.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(Settings)]


class xsettings:
    """session/xsettings.c with a connection of its own (it lasts as long as the test)."""
    connections = []

    @classmethod
    def serve(cls, settings=None, **options):
        screen = ctypes.c_int()
        connection = xcb.xcb_connect(None, ctypes.byref(screen))
        cls.connections.append(connection)
        if settings is None:
            values = dict(options)
            if 'cursor_theme' in values and isinstance(values['cursor_theme'], str):
                values['cursor_theme'] = values['cursor_theme'].encode()
            for key in ('theme', 'icon_theme', 'font'):
                if key in values and isinstance(values[key], str):
                    values[key] = values[key].encode()
            struct = Settings(**{'cursor_size': -1, **values})
            return lib.xsettings_serve_settings(connection, screen.value, ctypes.byref(struct)) or None
        return lib.xsettings_serve(connection, screen.value, settings['Gtk/CursorThemeName'].encode(),
                                   settings.get('Gtk/CursorThemeSize', -1)) or None

    @classmethod
    def close(cls):
        for connection in cls.connections:
            xcb.xcb_disconnect(connection)
        cls.connections.clear()


def decode(data):
    """The settings in an _XSETTINGS_SETTINGS value: {name: int or str}."""
    order = '<' if data[0] == 0 else '>'
    _, count = struct.unpack_from(order + 'II', data, 4)
    at, settings = 12, {}
    for _ in range(count):
        kind, length = struct.unpack_from(order + 'BxH', data, at)
        name = data[at + 4:at + 4 + length].decode()
        at += 4 + length + (-length % 4) + 4
        if kind == 0:
            settings[name] = struct.unpack_from(order + 'i', data, at)[0]
            at += 4
        else:
            size = struct.unpack_from(order + 'I', data, at)[0]
            settings[name] = data[at + 4:at + 4 + size].decode()
            at += 4 + size + (-size % 4)
    return settings


class XSettings(unittest.TestCase):
    def setUp(self):
        self.d = display.Display()
        self.addCleanup(self.d.close)
        self.addCleanup(xsettings.close)

    def test_settings(self):
        wanted = {'Gtk/CursorThemeName': 'win4wine-xp', 'Gtk/CursorThemeSize': 32}
        window = xsettings.serve(wanted)
        self.assertIsNotNone(window)
        other = display.Display()
        self.addCleanup(other.close)
        owner = other.get_selection_owner(other.intern_atom(f'_XSETTINGS_S{other.get_default_screen()}'))
        self.assertEqual(owner.id, window)
        prop = owner.get_full_property(other.intern_atom('_XSETTINGS_SETTINGS'), X.AnyPropertyType)
        self.assertEqual(decode(bytes(prop.value)), wanted)
        # Another manager (the user's own) keeps the selection.
        self.assertIsNone(xsettings.serve({'Gtk/CursorThemeName': 'other'}))

    def test_theme_settings(self):
        wanted = {
            'Gtk/CursorThemeName': 'win4wine-xp',
            'Gtk/CursorThemeSize': 32,
            'Gtk/DecorationLayout': ':',
            'Gtk/FontName': 'Tahoma 8',
            'Net/IconThemeName': 'win4wine-xp-icons',
            'Net/ThemeName': 'win4wine-xp-luna',
        }
        window = xsettings.serve(cursor_theme='win4wine-xp', cursor_size=32,
                                 theme='win4wine-xp-luna', icon_theme='win4wine-xp-icons',
                                 font='Tahoma 8', decoration_layout=True)
        self.assertIsNotNone(window)
        other = display.Display()
        self.addCleanup(other.close)
        owner = other.get_selection_owner(other.intern_atom(f'_XSETTINGS_S{other.get_default_screen()}'))
        prop = owner.get_full_property(other.intern_atom('_XSETTINGS_SETTINGS'), X.AnyPropertyType)
        self.assertEqual(decode(bytes(prop.value)), wanted)

    def test_gtk(self):
        probe = ('import gi; gi.require_version("Gtk", "3.0"); from gi.repository import Gtk; '
                 's = Gtk.Settings.get_default(); '
                 'print(s.props.gtk_cursor_theme_name, s.props.gtk_theme_name, '
                 's.props.gtk_icon_theme_name, s.props.gtk_font_name, s.props.gtk_decoration_layout)')
        if subprocess.run([sys.executable, '-c', probe], capture_output=True).returncode:
            self.skipTest('no GTK 3 bindings')
        xsettings.serve(cursor_theme='win4wine-xp', cursor_size=32, theme='win4wine-xp-luna',
                        icon_theme='win4wine-xp-icons', font='Tahoma 8', decoration_layout=True)
        with tempfile.TemporaryDirectory() as config:
            (Path(config) / 'gtk-3.0').mkdir()
            (Path(config) / 'gtk-3.0/settings.ini').write_text(
                '[Settings]\ngtk-cursor-theme-name=breeze_cursors\n'
                'gtk-theme-name=Adwaita\ngtk-icon-theme-name=Adwaita\n'
                'gtk-font-name=Noto Sans 10\ngtk-decoration-layout=menu:minimize,maximize,close\n')
            done = subprocess.run([sys.executable, '-c', probe], capture_output=True, text=True,
                                  env=dict(os.environ, XDG_CONFIG_HOME=config, GDK_BACKEND='x11'))
        self.assertEqual(done.stdout.strip(), 'win4wine-xp win4wine-xp-luna win4wine-xp-icons Tahoma 8 :',
                         done.stderr)


if __name__ == '__main__':
    unittest.main()
