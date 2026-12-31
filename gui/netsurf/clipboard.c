/**
 * @file
 * @brief NetSurf's clipboard on wm's, in place of the framebuffer frontend's private one.
 */

#include <stdlib.h>
#include <string.h>

#include "netsurf/browser_window.h"
#include "netsurf/clipboard.h"

#include "framebuffer/clipboard.h"

#include "zuzu_netsurf.h"

static const WinConn *g_conn;

static void Get(char **buffer, size_t *length)
{
    *buffer = NULL;
    *length = 0;
    ClipboardText clip;
    if (GetClipboard(g_conn, &clip) != ZUZU_OK)
        return;
    *buffer = malloc(clip.len);
    if (*buffer) {
        memcpy(*buffer, clip.text, clip.len);
        *length = clip.len;
    }
    FreeClipboard(&clip);
}

static void Set(const char *buffer, size_t length, nsclipboard_styles styles[], int n_styles)
{
    (void)styles;
    (void)n_styles;
    (void)SetClipboard(g_conn, buffer, length);
}

void UseZuzuClipboard(const WinConn *conn)
{
    g_conn = conn;
    framebuffer_clipboard_table->get = Get;
    framebuffer_clipboard_table->set = Set;
}
