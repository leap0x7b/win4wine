# Linux application themes

Theme and icon assets imported from
[xfce-winxp-tc](https://github.com/rozniak/xfce-winxp-tc) (commit
`cac82ae0fd2fbe99ffff3196f158c860f4c6f0c2`) for native Linux applications
running in the Windows XP shell.

- `luna/blue/` — the Windows XP style (Blue) theme source from
  `themes/luna/blue`, with the GTK 2 and GTK 3 stylesheets and `Resources`
  built from `themes/build-common` (installed as `win4wine-xp-luna`).
- `native/` — the Windows Classic theme source from `themes/native`, with
  the GTK 2 and GTK 3 stylesheets and `Resources` built from
  `themes/build-common` (installed as `win4wine-xp-classic`).
- `../icons/luna/` — the Luna icon theme from `icons/luna`: the original
  `res/` images, `index.theme` and `mappings`. The alias tree is generated on
  install (installed as `win4wine-xp-icons`).

`install.sh` installs these under `/usr/share/themes` and `/usr/share/icons`
(or below `--dest DIR`). `scripts/setup.sh` runs it for the XP shell only.
The session supervisor (`session/theme.c` and `session/supervisor.c`) reads the
active XP visual style from the prefix's `ThemeManager` key and selects the
matching GTK theme, icon theme and UI font for Linux applications in the XP
session. Other shells keep their own base for now; the Classic theme is kept
generic enough to be reused by them later.

The text and source files from xfce-winxp-tc are GPL-2.0 (see `LICENCE`); image
assets from Windows are Microsoft's copyright, as noted in that licence.
