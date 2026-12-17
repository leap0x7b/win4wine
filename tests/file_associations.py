#!/usr/bin/env python3
"""Check file-associations (session/file-associations.c) and linux-open
(session/linux-open.c) without Wine.

A made-up prefix, a fake wine that records the .reg files it imports, a made-up
XDG data and configuration directory with one application that handles two new
extensions, and stand-ins for linux-apps (which writes a small icon), xdg-open
and the application itself. Build first: bridge-wm/build.sh.

    tests/file_associations.py
"""
import os
from pathlib import Path
import stat
import subprocess
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
FILE_ASSOCIATIONS = ROOT / '.local/bridge/file-associations'
LINUX_OPEN = ROOT / '.local/bridge/linux-open'

FAKE_WINE = r'''#!/bin/sh
printf "%s\n" "$*" >> "$FAKE_LOG"
case "$1" in *regedit*)
    unix=$(printf '%s' "$3" | sed 's|^Z:||; s|\\|/|g')
    n=$(ls "$FAKE_LOG".reg.* 2>/dev/null | wc -l)
    cp "$unix" "$FAKE_LOG.reg.$n";;
esac
'''

# Writes the .ico it is asked for; records what was asked.
FAKE_LINUX_APPS = r'''#!/bin/sh
printf "%s\n" "$*" >> "$ICON_LOG"
printf "ico" > "$3"
'''

FAKE_XDG_OPEN = r'''#!/bin/sh
printf "%s\n" "$@" > "$OPEN_LOG"
'''

EDITOR = r'''#!/bin/sh
printf "args:%s\npwd:%s\n" "$*" "$(pwd)" > "$APP_LOG"
'''


def write_executable(path, text):
    path.write_text(text)
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


class FileAssociations(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (FILE_ASSOCIATIONS.is_file() and LINUX_OPEN.is_file()):
            raise unittest.SkipTest('build first: bridge-wm/build.sh')

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(dir=ROOT / '.local')
        base = self.base = Path(self.tmp.name)
        self.prefix = base / 'prefix'
        (self.prefix / 'drive_c/windows/syswow64').mkdir(parents=True)
        (self.prefix / 'drive_c/windows/syswow64/regedit.exe').write_bytes(b'MZ')
        (self.prefix / 'xp-shell.json').write_text('{}')
        (self.prefix / 'drive_c/xp/linux-apps').mkdir(parents=True)
        (self.prefix / 'drive_c/xp/linux-apps/state.json').write_text(
            '{"links": {"w4w-editor.desktop": {"link": "Accessories\\\\Editor (Linux).lnk", '
            '"launcher": "w4w-editor.desktop.exe", "arguments": "true", "icon": "w4w-test"}}}\n')
        (self.prefix / 'system.reg').write_text(r'''[Software\\Classes\\.txt]
@="txtfile"

[Software\\Classes\\.w4wwin]
@="W4W.WinDoc"

[Software\\Classes\\W4W.WinDoc]
@="W4W Document"

[Software\\Classes\\W4W.WinDoc\\shell\\open\\command]
@="\"C:\\Program Files\\W4W\\w4w.exe\" \"%1\""

[Software\\Classes\\.w4wkeep]
@="W4W.Keep"

[Software\\Classes\\W4W.Keep\\shell\\open\\command]
@="\"C:\\Program Files\\W4W\\keep.exe\" \"%1\""

[Software\\Classes\\w4wuri]
@="W4W URI"
"URL Protocol"=""

[Software\\Classes\\w4wuri\\shell\\open\\command]
@="\"C:\\Program Files\\W4W\\w4w.exe\" \"%1\""

[Software\\Classes\\w4wkeepuri]
@="W4W Keep URI"
"URL Protocol"=""

[Software\\Classes\\w4wkeepuri\\shell\\open\\command]
@="\"C:\\Program Files\\W4W\\keep.exe\" \"%1\""
''')
        (self.prefix / 'user.reg').write_text('')
        self.bridge = base / 'bridge'
        self.bridge.mkdir()
        (self.bridge / 'linux-launch.exe').write_bytes(b'MZ launcher')
        (self.bridge / 'linux-open').write_bytes(b'native opener')
        (self.bridge / 'linux-open').chmod(0o755)
        (self.bridge / 'desktop-icon.dll').write_bytes(b'MZ icon handler')
        (self.bridge / 'desktop-icon64.dll').write_bytes(b'MZ icon handler 64')
        (self.bridge / 'open-with.exe').write_bytes(b'MZ open with')
        write_executable(self.bridge / 'linux-apps', FAKE_LINUX_APPS)
        write_executable(self.bridge / 'desktop-icon', '#!/bin/sh\n')
        self.bin = base / 'bin'
        self.bin.mkdir()
        write_executable(self.bin / 'w4w-editor', '#!/bin/sh\nexit 0\n')
        self.wine = self.bin / 'fake-wine'
        write_executable(self.wine, FAKE_WINE)
        self.log = base / 'wine.log'
        self.data = base / 'data'
        self.user_data = base / 'user-data'
        (self.data / 'applications').mkdir(parents=True)
        (self.data / 'applications/w4w-editor.desktop').write_text(
            '[Desktop Entry]\nType=Application\nName=W4W Editor\nExec=w4w-editor %F\n'
            'Icon=w4w-test\nMimeType=text/x-w4w;image/x-w4w;text/plain;x-scheme-handler/w4wtest;\n')
        (self.data / 'mime').mkdir()
        (self.data / 'mime/globs2').write_text(
            '80:text/x-w4w:*.w4wtest\n80:text/x-w4w:*.w4wkeep\n80:image/x-w4w:*.w4wimg\n'
            '80:text/plain:*.txt\n80:application/x-desktop:*.desktop\n')
        self.config = base / 'config'
        self.config.mkdir()
        (self.config / 'mimeapps.list').write_text(
            '[Default Applications]\ntext/x-w4w=w4w-editor.desktop\nimage/x-w4w=w4w-editor.desktop\n'
            'text/plain=w4w-editor.desktop\nx-scheme-handler/w4wtest=w4w-editor.desktop\n'
            'x-scheme-handler/w4wkeepuri=w4w-editor.desktop\n')
        self.app = base / 'w4w-editor'
        write_executable(self.app, EDITOR)
        self.env = dict(os.environ, WIN4WINE_BRIDGE=str(self.bridge), XDG_DATA_HOME=str(self.user_data),
                        XDG_DATA_DIRS=str(self.data), XDG_CONFIG_HOME=str(self.config),
                        XDG_CONFIG_DIRS=str(self.config), HOME=str(base / 'home'),
                        PATH=f'{self.bin}:{os.environ["PATH"]}', FAKE_LOG=str(self.log),
                        ICON_LOG=str(base / 'icons.log'))
        self.env.pop('XDG_CURRENT_DESKTOP', None)

    def tearDown(self):
        self.tmp.cleanup()

    def run_app(self, *args):
        return subprocess.run([str(FILE_ASSOCIATIONS), *args], capture_output=True, text=True, env=self.env)

    def regs(self):
        return [p.read_bytes().decode('utf-16') for p in sorted(self.log.parent.glob('wine.log.reg.*'))]

    def test_print(self):
        result = self.run_app(str(self.prefix), '--print')
        self.assertEqual(result.returncode, 0, result.stderr)
        text = result.stdout.replace('\r\n', '\n')
        self.assertIn('[HKEY_CLASSES_ROOT\\.desktop]\n@="Win4Wine.DesktopEntry"', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\Win4Wine.DesktopEntry]\n@="Linux Application"\n'
                      '"FriendlyTypeName"="Linux Application"\n"IsShortcut"=""\n"NeverShowExt"=""', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\Win4Wine.DesktopEntry\\shell\\open\\command]\n'
                      '@="\\"C:\\\\xp\\\\linux-apps\\\\linux-launch.exe\\" --open \\"%1\\""', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\.w4wtest]\n@="Win4Wine.Linux.w4w-editor"\n'
                      '"Content Type"="text/x-w4w"\n"PerceivedType"="text"', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\Win4Wine.Linux.w4w-editor]\n@="W4W Editor"', text)
        self.assertIn('DefaultIcon]\n@="C:\\\\xp\\\\linux-apps\\\\file-icons\\\\'
                      'Win4Wine.Linux.w4w-editor.ico,0"', text)
        self.assertIn('HKEY_CLASSES_ROOT\\*\\shell\\LinuxOpen', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\*\\shell\\OpenWith]\n@="Open With..."', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\*\\shell\\OpenWith\\command]\n'
                      '@="\\"C:\\\\xp\\\\linux-apps\\\\open-with.exe\\" \\"%1\\""', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\Unknown\\shell\\openas]', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\Unknown\\shell]\n@="open"', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\CLSID\\{6E6D3C8B-2F4A-4D7E-9E4B-5A1C7D2B8F31}'
                      '\\InprocServer32]\n@="C:\\\\xp\\\\linux-apps\\\\desktop-icon.dll"\n'
                      '"ThreadingModel"="Apartment"', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\Win4Wine.DesktopEntry\\shellex\\IconHandler]\n'
                      '@="{6E6D3C8B-2F4A-4D7E-9E4B-5A1C7D2B8F31}"', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\w4wtest]\n@="W4W Editor"\n"URL Protocol"=""', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\w4wtest\\shell\\open\\command]\n'
                      '@="\\"C:\\\\xp\\\\linux-apps\\\\linux-launch.exe\\" --open \\"%1\\""', text)
        # An extension Windows associates keeps its class in this mode.
        self.assertNotIn('[HKEY_CLASSES_ROOT\\.txt]', text)
        # --print changes nothing.
        self.assertFalse(self.log.exists())

    def test_japanese_words(self):
        (self.prefix / 'xp-shell.json').write_text('{"language": "ja"}')
        result = self.run_app(str(self.prefix), '--print')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('@="Linux のアプリケーションで開く(&L)"', result.stdout)
        self.assertIn('@="Linux のファイル"', result.stdout)

    def test_windows_to_linux(self):
        result = self.run_app(str(self.prefix), '--wine', str(self.wine))
        self.assertEqual(result.returncode, 0, result.stderr)
        desktop = self.user_data / 'applications/win4wine-extension-w4wwin.desktop'
        package = self.user_data / 'mime/packages/x-win4wine-extension-w4wwin.xml'
        self.assertTrue(desktop.is_file())
        text = desktop.read_text()
        self.assertIn('MimeType=application/x-win4wine-extension-w4wwin;', text)
        self.assertIn(f'Exec=env "WINEPREFIX={self.prefix}" "{self.wine}" start '
                      '/ProgIDOpen "W4W.WinDoc" %f', text)
        self.assertIn('X-Win4Wine-Extension=.w4wwin', text)
        self.assertTrue(package.is_file())
        self.assertIn('<glob pattern="*.w4wwin"/>', package.read_text())
        mimeapps = (self.config / 'mimeapps.list').read_text()
        self.assertIn('application/x-win4wine-extension-w4wwin=win4wine-extension-w4wwin.desktop', mimeapps)
        uri = self.user_data / 'applications/win4wine-uri-w4wuri.desktop'
        self.assertTrue(uri.is_file())
        uri_text = uri.read_text()
        self.assertIn('MimeType=x-scheme-handler/w4wuri;', uri_text)
        self.assertIn(f'Exec=env "WINEPREFIX={self.prefix}" "{self.wine}" start %u', uri_text)
        self.assertIn('X-Win4Wine-URI=w4wuri', uri_text)
        self.assertIn('x-scheme-handler/w4wuri=win4wine-uri-w4wuri.desktop', mimeapps)
        # A Linux default of its own is not overwritten, for files or URIs.
        self.assertFalse((self.user_data / 'applications/win4wine-extension-w4wkeep.desktop').exists())
        self.assertFalse((self.user_data / 'applications/win4wine-uri-w4wkeepuri.desktop').exists())
        self.assertIn('text/x-w4w=w4w-editor.desktop', mimeapps)
        self.assertIn('x-scheme-handler/w4wkeepuri=w4w-editor.desktop', mimeapps)
        # A changed ProgID updates the mirror.
        (self.prefix / 'system.reg').write_text(
            (self.prefix / 'system.reg').read_text().replace('W4W.WinDoc', 'W4W.WinDoc2'))
        result = self.run_app(str(self.prefix), '--wine', str(self.wine))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('/ProgIDOpen "W4W.WinDoc2"', desktop.read_text())
        # Removing the Windows association removes its Linux mirror.
        (self.prefix / 'system.reg').write_text(r'''[Software\\Classes\\.txt]
@="txtfile"

[Software\\Classes\\.w4wkeep]
@="W4W.Keep"
''')
        result = self.run_app(str(self.prefix), '--wine', str(self.wine))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(desktop.exists())
        self.assertFalse(package.exists())
        self.assertFalse(uri.exists())

    def test_install_second_run_and_remove(self):
        result = self.run_app(str(self.prefix), '--wine', str(self.wine))
        self.assertEqual((result.returncode, result.stdout), (0, 'file-associations: registered\n'), result.stderr)
        regs = self.regs()
        self.assertEqual(len(regs), 2)  # the 64-bit and 32-bit registry views
        self.assertIn('@="Win4Wine.Linux.w4w-editor"', regs[0])
        state_dir = self.prefix / 'drive_c/xp/linux-apps'
        for name in ('linux-launch.exe', 'linux-open', 'linux-apps', 'desktop-icon', 'desktop-icon.dll',
                     'open-with.exe'):
            self.assertTrue((state_dir / name).is_file(), name)
        self.assertTrue((state_dir / 'file-icons/Win4Wine.Linux.w4w-editor.ico').is_file())
        self.assertTrue((state_dir / 'file-icons/Win4Wine.DesktopEntry.ico').is_file())
        self.assertIn('Editor (Linux)\tw4w-editor.desktop', (state_dir / 'open-with.tsv').read_text())
        state = (state_dir / 'file-associations.json').read_text()
        self.assertIn('".w4wtest": "Win4Wine.Linux.w4w-editor"', state)
        self.assertIn('".desktop": "Win4Wine.DesktopEntry"', state)
        # Nothing changes the second time.
        self.log.unlink()
        result = self.run_app(str(self.prefix), '--wine', str(self.wine))
        self.assertEqual((result.returncode, result.stdout), (0, ''), result.stderr)
        self.assertFalse(self.log.exists())
        # --remove takes the classes and files back and restores .desktop's
        # default (there was none).
        result = self.run_app(str(self.prefix), '--wine', str(self.wine), '--remove')
        self.assertEqual((result.returncode, result.stdout), (0, 'file-associations: removed\n'), result.stderr)
        text = self.regs()[-1]
        self.assertIn('[-HKEY_CLASSES_ROOT\\Win4Wine.Linux.w4w-editor]', text)
        self.assertIn('[-HKEY_CLASSES_ROOT\\Win4Wine.DesktopEntry]', text)
        self.assertIn('[-HKEY_CLASSES_ROOT\\w4wtest]', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\.w4wtest]\r\n@=-', text)
        self.assertIn('[-HKEY_CLASSES_ROOT\\*\\shell\\LinuxOpen]', text)
        self.assertIn('[-HKEY_CLASSES_ROOT\\*\\shell\\OpenWith]', text)
        self.assertIn('[-HKEY_CLASSES_ROOT\\Unknown\\shell\\openas]', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\.desktop]\r\n@=-', text)
        self.assertFalse((state_dir / 'file-associations.json').exists())
        self.assertFalse((state_dir / 'linux-open').exists())
        self.assertFalse((state_dir / 'desktop-icon.dll').exists())
        self.assertTrue((state_dir / 'linux-launch.exe').is_file())
        self.assertFalse((self.user_data / 'applications/win4wine-extension-w4wwin.desktop').exists())
        self.assertFalse((self.user_data / 'mime/packages/x-win4wine-extension-w4wwin.xml').exists())
        self.assertFalse((self.user_data / 'applications/win4wine-uri-w4wuri.desktop').exists())

    def test_existing_association_and_prefer_linux(self):
        # --prefer-linux claims .txt and remembers txtfile for --remove.
        result = self.run_app(str(self.prefix), '--wine', str(self.wine), '--prefer-linux')
        self.assertEqual(result.returncode, 0, result.stderr)
        text = self.regs()[0]
        self.assertIn('[HKEY_CLASSES_ROOT\\.txt]\r\n@="Win4Wine.Linux.w4w-editor"', text)
        self.assertIn('".txt": "txtfile"', (self.prefix / 'drive_c/xp/linux-apps/file-associations.json').read_text())
        state = self.prefix / 'drive_c/xp/linux-apps/file-associations.json'
        # The prefix now has our .txt class: a plain run leaves it.
        (self.prefix / 'system.reg').write_text('[Software\\\\Classes\\\\.txt]\n@="Win4Wine.Linux.w4w-editor"\n')
        self.log.unlink()
        self.assertEqual(self.run_app(str(self.prefix), '--wine', str(self.wine)).stdout, '')
        self.assertFalse(self.log.exists())
        # Removing it restores txtfile.
        self.run_app(str(self.prefix), '--wine', str(self.wine), '--remove')
        self.assertIn('[HKEY_CLASSES_ROOT\\.txt]\r\n@="txtfile"', self.regs()[-1])
        self.assertTrue(state.exists() is False)

    def test_stale_extension_is_taken_back(self):
        self.assertEqual(self.run_app(str(self.prefix), '--wine', str(self.wine)).returncode, 0)
        (self.data / 'mime/globs2').write_text('80:application/x-desktop:*.desktop\n')
        # No extension uses the application class now, so its key goes too.
        self.log.unlink()
        result = self.run_app(str(self.prefix), '--wine', str(self.wine))
        self.assertEqual(result.returncode, 0, result.stderr)
        text = self.regs()[-1]
        self.assertIn('[-HKEY_CLASSES_ROOT\\Win4Wine.Linux.w4w-editor]', text)
        self.assertIn('[HKEY_CLASSES_ROOT\\.w4wtest]\r\n@=-', text)

    def open_file(self, path):
        return subprocess.run([str(LINUX_OPEN), str(path)], capture_output=True, text=True, env=self.env)

    def test_linux_open(self):
        xdg = self.base / 'bin/xdg-open'
        write_executable(xdg, FAKE_XDG_OPEN)
        plain = self.base / 'plain.w4wtest'
        plain.write_text('hello')
        log = self.base / 'open.log'
        env = dict(self.env, OPEN_LOG=str(log))
        result = subprocess.run([str(LINUX_OPEN), str(plain)], capture_output=True, text=True, env=env)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(log.read_text().strip(), str(plain))
        # A desktop entry starts its Exec in its Path, with the file field gone.
        app_log = self.base / 'app.log'
        desktop = self.base / 'editor.desktop'
        desktop.write_text(f'[Desktop Entry]\nType=Application\nName=Editor\nExec={self.app} %f\n'
                           f'Path={self.base}\n')
        result = subprocess.run([str(LINUX_OPEN), str(desktop)], capture_output=True, text=True,
                                env=dict(env, APP_LOG=str(app_log)))
        self.assertEqual(result.returncode, 0, result.stderr)
        for _ in range(50):
            if app_log.exists():
                break
            time.sleep(0.1)
        self.assertEqual(app_log.read_text(), f'args:\npwd:{self.base}\n')
        # --desktop also takes a launcher with another name.
        named = self.base / 'launcher'
        named.write_text(f'[Desktop Entry]\nType=Application\nName=Editor\nExec={self.app}\n')
        app_log.unlink()
        result = subprocess.run([str(LINUX_OPEN), '--desktop', str(named)], capture_output=True, text=True,
                                env=dict(env, APP_LOG=str(app_log)))
        self.assertEqual(result.returncode, 0, result.stderr)
        for _ in range(50):
            if app_log.exists():
                break
            time.sleep(0.1)
        self.assertTrue(app_log.exists())
        # A Type=Link entry hands its URL to xdg-open.
        link = self.base / 'link.desktop'
        link.write_text('[Desktop Entry]\nType=Link\nName=Link\nURL=https://example.invalid/x\n')
        log.unlink()
        result = subprocess.run([str(LINUX_OPEN), str(link)], capture_output=True, text=True, env=env)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(log.read_text().strip(), 'https://example.invalid/x')
        # Not a desktop entry: it is an error, not an editor.
        broken = self.base / 'broken.desktop'
        broken.write_text('not a desktop entry\n')
        self.assertNotEqual(self.open_file(broken).returncode, 0)


if __name__ == '__main__':
    unittest.main()
