#!/usr/bin/env python3
"""Check the XP shell's Linux application theme: session/theme.c and
themes/install.sh.

Runs without Wine and without root: themes/install.sh installs into a
temporary --dest, and the C functions find the theme and icons there through
XDG_DATA_HOME. The active theme comes from the prefix's ThemeManager key.
"""
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from c_build import build  # noqa: E402
import ctypes  # noqa: E402

TEMP = tempfile.TemporaryDirectory(prefix='linux-theme-')
DEST = Path(TEMP.name) / 'share'
subprocess.run([str(ROOT / 'themes/install.sh'), '--dest', str(DEST)], check=True,
               stdout=subprocess.DEVNULL)
os.environ['XDG_DATA_HOME'] = str(DEST)
lib = build(['theme.c'], ('glib-2.0',))
if isinstance(lib, str):
    TEMP.cleanup()
    raise unittest.SkipTest(f'session/theme.c needs {lib} to build')
lib.xp_linux_theme.argtypes = [ctypes.c_char_p]
lib.xp_linux_theme.restype = ctypes.c_char_p
lib.theme_gtk3_css.argtypes = [ctypes.c_char_p]
lib.theme_gtk3_css.restype = ctypes.c_char_p
lib.theme_gtk2_rc.argtypes = [ctypes.c_char_p]
lib.theme_gtk2_rc.restype = ctypes.c_char_p
lib.icon_theme_installed.argtypes = [ctypes.c_char_p]
lib.icon_theme_installed.restype = ctypes.c_bool
lib.theme_font_name.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
lib.theme_font_name.restype = ctypes.c_char_p
lib.theme_qt_gtk_available.restype = ctypes.c_bool

USER = '''WINE REGISTRY Version 2

[Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\ThemeManager] 1
{values}
'''


class XpTheme(unittest.TestCase):
    @classmethod
    def tearDownClass(cls):
        TEMP.cleanup()

    def prefix(self, values):
        directory = Path(tempfile.mkdtemp(dir=TEMP.name))
        (directory / 'user.reg').write_text(USER.format(values=values))
        return directory

    def active(self, values):
        return lib.xp_linux_theme(os.fsencode(self.prefix(values))).decode()

    def test_luna_and_classic(self):
        luna = '"ThemeActive"="1"\n"DllName"="C:\\\\windows\\\\Resources\\\\Themes\\\\Luna\\\\Luna.msstyles"\n'
        classic = '"ThemeActive"="0"\n"DllName"="C:\\\\windows\\\\Resources\\\\Themes\\\\Luna\\\\Luna.msstyles"\n'
        self.assertEqual(self.active(luna), 'win4wine-xp-luna')
        self.assertEqual(self.active(classic), 'win4wine-xp-classic')
        self.assertEqual(self.active('"ThemeActive"=dword:00000001\n'), 'win4wine-xp-luna')
        self.assertEqual(self.active('"ThemeActive"=dword:00000000\n'), 'win4wine-xp-classic')
        # The default before a theme was chosen is Luna.
        self.assertEqual(self.active(''), 'win4wine-xp-luna')

    def test_installed_assets(self):
        css = lib.theme_gtk3_css(b'win4wine-xp-luna').decode()
        self.assertTrue(css.endswith('/themes/win4wine-xp-luna/gtk-3.0/gtk.css'), css)
        self.assertTrue(Path(css).is_file())
        rc = lib.theme_gtk2_rc(b'win4wine-xp-classic').decode()
        self.assertTrue(rc.endswith('/themes/win4wine-xp-classic/gtk-2.0/gtkrc'), rc)
        self.assertTrue(Path(rc).is_file())
        self.assertTrue(lib.icon_theme_installed(b'win4wine-xp-icons'))
        self.assertFalse(lib.icon_theme_installed(b'w4w-no-such-icons'))
        self.assertEqual(lib.theme_font_name(b'Tahoma', b'en').decode(), 'Tahoma 8')
        self.assertEqual(lib.theme_font_name(b'MS UI Gothic', b'ja').decode(), 'MS UI Gothic 9')
        self.assertIsNone(lib.theme_font_name(b'', b'en'))
        # The icon theme's aliases are relative symlinks into res/.
        icon = DEST / 'icons/win4wine-xp-icons/16x16/actions/add.png'
        self.assertTrue(icon.is_symlink())
        self.assertEqual(os.readlink(icon), '../../res/16x16/add.png')
        self.assertTrue(icon.is_file())
        symbolic = DEST / 'icons/win4wine-xp-icons/symbolic/ui/pan-down-symbolic.svg'
        self.assertEqual(os.readlink(symbolic), '../../res/svg/arrow_down_symbolic.svg')
        self.assertTrue(symbolic.is_file())
        # Optional Qt integration must at least not crash when absent.
        self.assertIn(lib.theme_qt_gtk_available(), (True, False))

    def test_remove(self):
        dest = Path(tempfile.mkdtemp(dir=TEMP.name))
        subprocess.run([str(ROOT / 'themes/install.sh'), '--dest', str(dest)], check=True,
                       stdout=subprocess.DEVNULL)
        subprocess.run([str(ROOT / 'themes/install.sh'), '--dest', str(dest), '--remove'], check=True,
                       stdout=subprocess.DEVNULL)
        self.assertFalse((dest / 'themes/win4wine-xp-luna').exists())
        self.assertFalse((dest / 'themes/win4wine-xp-classic').exists())
        self.assertFalse((dest / 'icons/win4wine-xp-icons').exists())


if __name__ == '__main__':
    unittest.main()
