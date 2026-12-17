/* The XP shell's Linux application theme (session/theme.c): the imported
 * xfce-winxp-tc themes and icons selected by the prefix's visual style. */
#ifndef THEME_H
#define THEME_H

#include <stdbool.h>

/* Installed by themes/install.sh (keep the names in sync there). */
#define XP_THEME_LUNA "win4wine-xp-luna"
#define XP_THEME_CLASSIC "win4wine-xp-classic"
#define XP_ICON_THEME "win4wine-xp-icons"

/* The GTK theme for the active visual style of the XP prefix: XP_THEME_LUNA or
 * XP_THEME_CLASSIC, from HKCU\Software\Microsoft\Windows\CurrentVersion\ThemeManager
 * (Luna by default, Classic when ThemeActive is off). */
const char *xp_linux_theme(const char *prefix);

/* The installed theme's absolute GTK 3 stylesheet or GTK 2 gtkrc, or NULL if
 * the theme is not installed. */
char *theme_gtk3_css(const char *theme);
char *theme_gtk2_rc(const char *theme);

/* Whether the icon theme NAME with an index.theme is installed. */
bool icon_theme_installed(const char *theme);

/* "FAMILY 8" on Western XP, "FAMILY 9" on Japanese XP: Gtk/FontName. */
char *theme_font_name(const char *family, const char *language);

/* Whether Qt's GTK platform theme plugin is installed. */
bool theme_qt_gtk_available(void);

#endif
