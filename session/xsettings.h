/* The session's XSETTINGS manager (session/xsettings.c). */
#ifndef XSETTINGS_H
#define XSETTINGS_H

#include <stdbool.h>
#include <xcb/xcb.h>

/* The settings for GTK and other XSETTINGS clients. NULL strings are omitted;
 * CURSOR_SIZE < 0 is omitted. */
typedef struct {
    const char *cursor_theme;
    int cursor_size;
    const char *theme;            /* Net/ThemeName */
    const char *icon_theme;       /* Net/IconThemeName */
    const char *font;             /* Gtk/FontName */
    bool decoration_layout;       /* Gtk/DecorationLayout ":" */
} XSettings;

/* Own the XSETTINGS selection of SCREEN with SETTINGS unless another manager
 * has it. The window it returns (XCB_NONE: none) holds them; it lasts as long
 * as C's connection. */
xcb_window_t xsettings_serve_settings(xcb_connection_t *c, int screen, const XSettings *settings);

/* Own the selection with only Gtk/CursorThemeName THEME and, when SIZE >= 0,
 * Gtk/CursorThemeSize SIZE. */
xcb_window_t xsettings_serve(xcb_connection_t *c, int screen, const char *theme, int size);

#endif
