/* An XSETTINGS manager for the session's theme, icons, font and cursor.
 *
 * GTK takes its theme, icon theme, font and cursor theme from XSETTINGS,
 * before the user's settings.ini (gtk-theme-name, gtk-icon-theme-name,
 * gtk-cursor-theme-name, which desktops such as KDE Plasma write there), and
 * only then from the environment (GTK_THEME, XCURSOR_THEME). The session owns
 * the XSETTINGS selection with the XP shell's settings, so that GTK
 * applications look like the shell. Settings it does not name, such as
 * Xft/DPI, fall back to the X resources (session/supervisor.c), as without a
 * manager. See https://specifications.freedesktop.org/xsettings-spec/ for the
 * format. */
#include "xsettings.h"

#include <glib.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static xcb_atom_t atom(xcb_connection_t *c, const char *name)
{
    xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, strlen(name), name), NULL);
    xcb_atom_t a = r ? r->atom : XCB_NONE;
    free(r);
    return a;
}

static xcb_window_t owner(xcb_connection_t *c, xcb_atom_t selection)
{
    xcb_get_selection_owner_reply_t *r = xcb_get_selection_owner_reply(c, xcb_get_selection_owner(c, selection), NULL);
    xcb_window_t w = r ? r->owner : XCB_NONE;
    free(r);
    return w;
}

static void padded(GByteArray *out, const char *data, size_t length)
{
    static const guint8 zero[4] = { 0 };
    g_byte_array_append(out, (const guint8 *)data, length);
    g_byte_array_append(out, zero, (4 - length % 4) % 4);
}

static void put32(GByteArray *out, uint32_t value)
{
    g_byte_array_append(out, (const guint8 *)&value, 4);
}

static void head(GByteArray *out, guint8 kind, const char *name)
{
    guint8 bytes[2] = { kind, 0 };
    uint16_t length = strlen(name);
    g_byte_array_append(out, bytes, 2);
    g_byte_array_append(out, (const guint8 *)&length, 2);
    padded(out, name, length);
    put32(out, 0); /* serial */
}

typedef struct {
    const char *name;
    bool text;
    const char *string;
    int32_t integer;
} Setting;

static void add_text(GArray *settings, const char *name, const char *value)
{
    if (!value || !*value)
        return;
    Setting s = { .name = name, .text = true, .string = value, .integer = 0 };
    g_array_append_val(settings, s);
}

static void add_int(GArray *settings, const char *name, int32_t value)
{
    Setting s = { .name = name, .text = false, .integer = value };
    g_array_append_val(settings, s);
}

static gint compare_name(gconstpointer a, gconstpointer b)
{
    return strcmp(((const Setting *)a)->name, ((const Setting *)b)->name);
}

xcb_window_t xsettings_serve_settings(xcb_connection_t *c, int screen, const XSettings *settings)
{
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(c));
    for (int i = 0; i < screen; i++)
        xcb_screen_next(&it);
    xcb_window_t root = it.data->root;
    char *name = g_strdup_printf("_XSETTINGS_S%d", screen);
    xcb_atom_t selection = atom(c, name);
    g_free(name);
    if (owner(c, selection) != XCB_NONE)
        return XCB_NONE;
    GArray *entries = g_array_new(FALSE, FALSE, sizeof(Setting));
    if (settings->cursor_theme)
        add_text(entries, "Gtk/CursorThemeName", settings->cursor_theme);
    if (settings->cursor_size >= 0)
        add_int(entries, "Gtk/CursorThemeSize", settings->cursor_size);
    add_text(entries, "Net/ThemeName", settings->theme);
    add_text(entries, "Net/IconThemeName", settings->icon_theme);
    add_text(entries, "Gtk/FontName", settings->font);
    if (settings->decoration_layout)
        add_text(entries, "Gtk/DecorationLayout", ":");
    /* The specification asks for the settings in ascending name order. */
    g_array_sort(entries, compare_name);
    xcb_window_t w = xcb_generate_id(c);
    uint32_t values[] = { 1, XCB_EVENT_MASK_PROPERTY_CHANGE };
    xcb_create_window(c, XCB_COPY_FROM_PARENT, w, root, -1, -1, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      XCB_COPY_FROM_PARENT, XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK, values);
    /* The value, in this machine's byte order, which its first byte names. */
    GByteArray *data = g_byte_array_new();
    uint16_t one = 1;
    guint8 order[4] = { *(guint8 *)&one ? 0 : 1, 0, 0, 0 };
    g_byte_array_append(data, order, 4);
    put32(data, 0);
    put32(data, entries->len);
    for (guint i = 0; i < entries->len; i++) {
        const Setting *s = &g_array_index(entries, Setting, i);
        if (s->text) {
            head(data, 1, s->name);
            put32(data, strlen(s->string));
            padded(data, s->string, strlen(s->string));
        } else {
            head(data, 0, s->name);
            put32(data, (uint32_t)s->integer);
        }
    }
    g_array_free(entries, TRUE);
    xcb_atom_t settings_atom = atom(c, "_XSETTINGS_SETTINGS");
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, settings_atom, settings_atom, 8, data->len, data->data);
    g_byte_array_free(data, TRUE);
    xcb_set_selection_owner(c, w, selection, XCB_CURRENT_TIME);
    if (owner(c, selection) != w) {
        xcb_destroy_window(c, w);
        xcb_flush(c);
        return XCB_NONE;
    }
    /* The specification's MANAGER message tells running clients. */
    xcb_client_message_event_t message = { 0 };
    message.response_type = XCB_CLIENT_MESSAGE;
    message.format = 32;
    message.window = root;
    message.type = atom(c, "MANAGER");
    message.data.data32[0] = XCB_CURRENT_TIME;
    message.data.data32[1] = selection;
    message.data.data32[2] = w;
    xcb_send_event(c, 0, root, XCB_EVENT_MASK_STRUCTURE_NOTIFY, (const char *)&message);
    xcb_flush(c);
    return w;
}

xcb_window_t xsettings_serve(xcb_connection_t *c, int screen, const char *theme, int size)
{
    XSettings settings = { .cursor_theme = theme, .cursor_size = size };
    return xsettings_serve_settings(c, screen, &settings);
}
