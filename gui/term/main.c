#include <dev/hid.h>
#include <dev/keymap.h>
#include <fs/fsd_client.h>
#include <proto/fs.h>
#include <stdio.h>
#include <string.h>
#include <tty/client.h>
#include <util/font12x16.h>
#include <util/spawn.h>
#include <util/vterm.h>
#include <zgfx/win.h>
#include <zuzu/shm_ring.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "term"
#include <util/log.h>

#define COLS 84
#define ROWS 34
#define BIT_WIN 0
#define BIT_TTY 8
#define BIT_CHILD 9
#define WAKE_BITS ((1U << BIT_WIN) | (1U << BIT_TTY) | (1U << BIT_CHILD))
#define TERM_FG 0xC618U
#define TERM_BG 0x0000U
#define DEFAULT_PROGRAM "/bin/zzsh"
#define INPUT_BATCH 16
#define ENV_MAX 128
#define PASTE_RETRY_MS 10

static WinConn g_conn;
static Win g_win;
static Handle g_event = -1;
static VTerm g_vt;
static TtyConn g_tty;
static KeymapState g_keymap;
static char g_alias[TTY_NAME_MAX];
static Handle g_task = -1;
static Spid g_pid = -1;
static uint32_t g_ptr_cell;
static uint32_t g_sel_from;
static uint32_t g_sel_to;
static bool g_selecting;
static bool g_selected;
static ClipboardText g_paste;
static size_t g_pasted;
static bool g_frame_pending;
static bool g_dirty;
static int32_t g_dx1;
static int32_t g_dy1;
static int32_t g_dx2;
static int32_t g_dy2;

/** @brief How opaque the terminal's background is; its text always is. */
static uint8_t g_opacity = 255;

static void ReadTheme(void)
{
    Theme theme;
    if (GetWmTheme(&g_conn, &theme) == ZUZU_OK)
        g_opacity = (uint8_t)theme.opacity;
}

static void Dirty(int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    if (!g_dirty) {
        g_dx1 = x1;
        g_dy1 = y1;
        g_dx2 = x2;
        g_dy2 = y2;
        g_dirty = true;
        return;
    }
    g_dx1 = x1 < g_dx1 ? x1 : g_dx1;
    g_dy1 = y1 < g_dy1 ? y1 : g_dy1;
    g_dx2 = x2 > g_dx2 ? x2 : g_dx2;
    g_dy2 = y2 > g_dy2 ? y2 : g_dy2;
}

static void Present(void)
{
    if (!g_dirty || g_frame_pending)
        return;
    if (DamageWindow(&g_win, g_dx1, g_dy1, (uint32_t)(g_dx2 - g_dx1 + 1),
                     (uint32_t)(g_dy2 - g_dy1 + 1)) == ZUZU_OK)
        g_frame_pending = true;
    g_dirty = false;
}

static void DrawCell(void *ctx, uint32_t col, uint32_t row, char ch, uint16_t fg, uint16_t bg)
{
    (void)ctx;
    uint32_t idx = (uint8_t)ch;
    if (idx < FONT_FIRST_CHAR || idx > FONT_LAST_CHAR)
        idx = ' ';
    const uint16_t *glyph = FONT12X16[idx - FONT_FIRST_CHAR];
    int32_t x = (int32_t)col * FONT_GLYPH_W;
    int32_t y = (int32_t)row * FONT_GLYPH_H;
    for (int32_t gy = 0; gy < FONT_GLYPH_H; gy++) {
        size_t at = ((size_t)(y + gy) * g_win.width) + (size_t)x;
        uint16_t *dst = g_win.px + at;
        uint16_t bits = glyph[gy];
        for (int32_t gx = 0; gx < FONT_GLYPH_W; gx++)
            dst[gx] = ((bits >> (FONT_GLYPH_W - 1 - gx)) & 1U) ? fg : bg;
        for (int32_t gx = 0; gx < FONT_GLYPH_W; gx++)
            g_win.alpha[at + (size_t)gx] = dst[gx] == TERM_BG ? g_opacity : 255;
    }
    Dirty(x, y, x + FONT_GLYPH_W - 1, y + FONT_GLYPH_H - 1);
}

static void ClearRow(void *ctx, uint32_t row, uint16_t color)
{
    (void)ctx;
    int32_t y = (int32_t)row * FONT_GLYPH_H;
    uint16_t *dst = g_win.px + ((size_t)y * g_win.width);
    for (size_t i = 0; i < (size_t)FONT_GLYPH_H * g_win.width; i++)
        dst[i] = color;
    memset(g_win.alpha + ((size_t)y * g_win.width), color == TERM_BG ? g_opacity : 255,
           (size_t)FONT_GLYPH_H * g_win.width);
    Dirty(0, y, (int32_t)g_win.width - 1, y + FONT_GLYPH_H - 1);
}

static void ScrollUp(void *ctx, uint16_t color)
{
    (void)ctx;
    size_t line = (size_t)g_win.width * FONT_GLYPH_H;
    size_t total = (size_t)g_win.width * g_win.height;
    memmove(g_win.px, g_win.px + line, (total - line) * sizeof(uint16_t));
    for (size_t i = total - line; i < total; i++)
        g_win.px[i] = color;
    memmove(g_win.alpha, g_win.alpha + line, total - line);
    memset(g_win.alpha + total - line, color == TERM_BG ? g_opacity : 255, line);
    Dirty(0, 0, (int32_t)g_win.width - 1, (int32_t)g_win.height - 1);
}

/** @brief Applies the theme's opacity to what is already drawn. */
static void Rethemed(void)
{
    ReadTheme();
    size_t total = (size_t)g_win.width * g_win.height;
    for (size_t i = 0; i < total; i++)
        g_win.alpha[i] = g_win.px[i] == TERM_BG ? g_opacity : 255;
    Dirty(0, 0, (int32_t)g_win.width - 1, (int32_t)g_win.height - 1);
}

static const VTermOps k_ops = {.draw_cell = DrawCell, .clear_row = ClearRow, .scroll_up = ScrollUp};

static void DrawSelection(bool on)
{
    uint32_t lo = g_sel_from < g_sel_to ? g_sel_from : g_sel_to;
    uint32_t hi = g_sel_from < g_sel_to ? g_sel_to : g_sel_from;
    for (uint32_t i = lo; i <= hi; i++) {
        uint32_t row = i / COLS;
        uint32_t col = i % COLS;
        uint16_t fg = g_vt.fg[row][col];
        uint16_t bg = g_vt.bg[row][col];
        DrawCell(NULL, col, row, g_vt.cells[row][col], on ? bg : fg, on ? fg : bg);
    }
}

static void ClearSelection(void)
{
    g_selecting = false;
    if (!g_selected)
        return;
    g_selected = false;
    DrawSelection(false);
    ShowVTermCursor(&g_vt, true);
}

static void ExtendSelection(void)
{
    if (!g_selecting || (g_ptr_cell == g_sel_to && g_selected) ||
        (!g_selected && g_ptr_cell == g_sel_from))
        return;
    if (g_selected)
        DrawSelection(false);
    g_sel_to = g_ptr_cell;
    g_selected = true;
    DrawSelection(true);
}

static void CopySelection(void)
{
    static char text[(COLS + 1) * ROWS];
    if (!g_selected)
        return;
    uint32_t lo = g_sel_from < g_sel_to ? g_sel_from : g_sel_to;
    uint32_t hi = g_sel_from < g_sel_to ? g_sel_to : g_sel_from;
    size_t n = 0;
    for (uint32_t row = lo / COLS; row <= hi / COLS; row++) {
        uint32_t first = row == lo / COLS ? lo % COLS : 0;
        uint32_t last = row == hi / COLS ? hi % COLS : COLS - 1;
        size_t end = n;
        for (uint32_t col = first; col <= last; col++) {
            text[n++] = g_vt.cells[row][col];
            if (g_vt.cells[row][col] != ' ')
                end = n;
        }
        n = end;
        if (row != hi / COLS)
            text[n++] = '\n';
    }
    if (n > 0)
        (void)SetClipboard(&g_conn, text, n);
}

static void StartPaste(void)
{
    FreeClipboard(&g_paste);
    g_pasted = 0;
    (void)GetClipboard(&g_conn, &g_paste);
}

/** @brief Types as much of the paste as the program's input has room for. */
static void PumpPaste(void)
{
    if (g_paste.len == 0)
        return;
    bool sent = false;
    while (g_pasted < g_paste.len && GetShmRingFree(&g_tty.shm->up_hdr) > 0) {
        uint8_t c = (uint8_t)g_paste.text[g_pasted++];
        if (c == '\n')
            c = '\r';
        else if (c == '\r' || (c < 0x20 && c != '\t') || c == 0x7F)
            continue;
        PushShmRing(&g_tty.shm->up_hdr, g_tty.shm->up_data, &c, 1);
        sent = true;
    }
    if (g_pasted >= g_paste.len)
        FreeClipboard(&g_paste);
    if (sent)
        NotifyTty(&g_tty);
}

static void OnPointer(const InputEvent *ev)
{
    static int32_t x;
    static int32_t y;
    if (ev->type == INPUT_EV_ABS) {
        if (ev->code == INPUT_ABS_X)
            x = ev->value;
        else if (ev->code == INPUT_ABS_Y)
            y = ev->value;
        int32_t col = x < 0 ? 0 : x / FONT_GLYPH_W;
        int32_t row = y < 0 ? 0 : y / FONT_GLYPH_H;
        col = col >= COLS ? COLS - 1 : col;
        row = row >= ROWS ? ROWS - 1 : row;
        g_ptr_cell = ((uint32_t)row * COLS) + (uint32_t)col;
    } else if (ev->type == INPUT_EV_BTN && ev->code == INPUT_BTN_LEFT) {
        if (ev->value) {
            ClearSelection();
            g_selecting = true;
            g_sel_from = g_ptr_cell;
        } else {
            ExtendSelection();
            g_selecting = false;
        }
    } else if (ev->type == INPUT_EV_SYN) {
        ExtendSelection();
    }
}

/** @brief Handles Ctrl+Shift+C and Ctrl+Shift+V. @return true if the key was one of them. */
static bool ClipboardKey(const InputEvent *ev)
{
    if (!ev->value || !(g_keymap.mods & (KEYMOD_LCTRL | KEYMOD_RCTRL)) ||
        !(g_keymap.mods & (KEYMOD_LSHIFT | KEYMOD_RSHIFT)))
        return false;
    if (ev->code == HID_KEY_C)
        CopySelection();
    else if (ev->code == HID_KEY_V)
        StartPaste();
    else
        return false;
    return true;
}

static void Print(const char *s)
{
    ShowVTermCursor(&g_vt, false);
    while (*s)
        FeedVTerm(&g_vt, (uint8_t)*s++);
    ShowVTermCursor(&g_vt, true);
}

static void DrainTty(void)
{
    uint8_t buf[256];
    bool any = false;
    if (GetShmRingAvail(&g_tty.shm->down_hdr) > 0)
        ClearSelection();
    ShowVTermCursor(&g_vt, false);
    for (;;) {
        uint32_t n = PopShmRing(&g_tty.shm->down_hdr, g_tty.shm->down_data, buf, sizeof(buf));
        if (n == 0)
            break;
        for (uint32_t i = 0; i < n; i++)
            FeedVTerm(&g_vt, buf[i]);
        any = true;
    }
    ShowVTermCursor(&g_vt, true);
    if (any)
        NotifyTty(&g_tty);
}

static void DrainInput(void)
{
    InputEvent ev[INPUT_BATCH];
    uint32_t n;
    bool sent = false;
    while ((n = ReadWindowInput(&g_win, ev, INPUT_BATCH)) > 0) {
        for (uint32_t i = 0; i < n; i++) {
            if (ev[i].type != INPUT_EV_KEY) {
                OnPointer(&ev[i]);
                continue;
            }
            if (ClipboardKey(&ev[i]))
                continue;
            uint8_t seq[KEYMAP_MAX_SEQ];
            size_t len =
                FeedKeymap(&g_keymap, (uint8_t)ev[i].code, ev[i].value != 0, seq, sizeof(seq));
            if (len > 0) {
                PushShmRing(&g_tty.shm->up_hdr, g_tty.shm->up_data, seq, (uint32_t)len);
                sent = true;
            }
        }
    }
    if (sent)
        NotifyTty(&g_tty);
}

static Err StartChild(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : DEFAULT_PROGRAM;
    FsdConn fsd = {0};
    Err rc = ConnectFs(&fsd, FSD_SHM_DEFAULT);
    if (rc != ZUZU_OK)
        return rc;
    Handle image = -1;
    size_t size = 0;
    rc = ReadImageFile(&fsd, path, &image, &size);
    DisconnectFs(&fsd);
    if (rc != ZUZU_OK)
        return rc;

    char args[256];
    size_t arglen = 0;
    uint32_t nargs = 0;
    for (int i = 1; i < argc || (i == 1 && argc <= 1); i++) {
        const char *a = argc > 1 ? argv[i] : DEFAULT_PROGRAM;
        size_t len = strlen(a) + 1;
        if (arglen + len > sizeof(args))
            break;
        memcpy(args + arglen, a, len);
        arglen += len;
        nargs++;
    }

    char env[ENV_MAX];
    size_t envlen = 0;
    const char *vars[] = {"TTY=", g_alias, NULL, "HOME=/", NULL, "PWD=/", NULL};
    for (size_t i = 0; i < sizeof(vars) / sizeof(vars[0]); i++) {
        if (!vars[i]) {
            env[envlen++] = '\0';
            continue;
        }
        size_t len = strlen(vars[i]);
        memcpy(env + envlen, vars[i], len);
        envlen += len;
    }
    SpawnAttr attr = {.prio = SPAWN_PRIO_INHERIT,
                      .max_prio = SPAWN_PRIO_INHERIT,
                      .envbuf = env,
                      .envbuf_len = envlen,
                      .envc = 3};
    const char *name = strrchr(path, '/');
    rc = SpawnProcessObjAttr(image, size, name ? name + 1 : path, args, arglen, nargs, &attr,
                             &g_pid, &g_task);
    SysCloseHandle(image);
    if (rc != ZUZU_OK)
        return rc;
    return Bind(EVENT_TASK, g_event, g_task, BIT_CHILD);
}

static void StopChild(void)
{
    if (g_task >= 0)
        SysCloseHandle(g_task);
    if (g_pid >= 0)
        DestroyHandle((Handle)g_pid);
    g_task = -1;
    g_pid = -1;
}

static Err Setup(void)
{
    Err rc = ConnectWm(&g_conn, 5000);
    if (rc != ZUZU_OK)
        return rc;
    WinSpec spec = {.width = COLS * FONT_GLYPH_W,
                    .height = ROWS * FONT_GLYPH_H,
                    .layer = WM_LAYER_NORMAL,
                    .title = "zzsh",
                    .alpha = true};
    rc = CreateWindow(&g_conn, &spec, g_event, 1U << BIT_WIN, &g_win);
    if (rc != ZUZU_OK)
        return rc;
    snprintf(g_alias, sizeof(g_alias), "term%u", (unsigned)g_win.id);
    Rethemed();
    InitVTerm(&g_vt, &k_ops, NULL, COLS, ROWS, TERM_FG, TERM_BG);
    InitKeymap(&g_keymap);

    rc = OpenTty(&g_tty, &(TtySpec){.kind = TTY_KIND_PROVIDER,
                                    .name = g_alias,
                                    .flags = TTY_DIR_BOTH | TTY_EP_EXPLICIT,
                                    .event = g_event,
                                    .event_bits = 1U << BIT_TTY});
    if (rc != ZUZU_OK)
        return rc;
    return SetTtyWinsz(&g_tty, COLS, ROWS);
}

int main(int argc, char **argv)
{
    g_event = SysCreateEvent();
    if (g_event < 0)
        return 1;
    Err rc = Setup();
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot open a terminal window: %s", StrToError(rc));
        return 1;
    }
    rc = StartChild(argc, argv);
    if (rc != ZUZU_OK) {
        Print("term: cannot start ");
        Print(argc > 1 ? argv[1] : DEFAULT_PROGRAM);
        Print(": ");
        Print(StrToError(rc));
        Print("\r\n");
    }
    Present();

    for (;;) {
        EventWaitResult w = WaitOnEvent(
            g_event, g_paste.len ? PASTE_RETRY_MS : TIMEOUT_INFINITE, WAKE_BITS, false);
        uint32_t bits = w.status == ZUZU_OK ? w.bits : 0;
        uint32_t events = (bits & (1U << BIT_WIN)) ? GetWindowEvents(&g_win) : 0;
        if (events & WM_EVT_CLOSE)
            break;
        if (events & WM_EVT_THEME)
            Rethemed();
        if (events & WM_EVT_FRAME)
            g_frame_pending = false;
        if (events & WM_EVT_INPUT)
            DrainInput();
        if (bits & (1U << BIT_TTY))
            DrainTty();
        if ((bits & (1U << BIT_CHILD)) && g_task >= 0) {
            DrainTty();
            StopChild();
            break;
        }
        PumpPaste();
        Present();
    }
    StopChild();
    CloseWindow(&g_win);
    return 0;
}
