#include <zgfx/lv_win.h>
#include <zgfx/zz_widgets.h>

#include <fs/fsd_client.h>
#include <img/image.h>
#include <litter/litter.h>
#include <stdio.h>
#include <string.h>
#include <util/spawn.h>
#include <zuzu/zuzu.h>

#define PATH_MAX_LEN 256
#define BATCH 32
#define MAX_ENTRIES 256
#define PREVIEW_MAX 4096

static FsdConn g_fsd;
static bool g_fsd_up;
static char g_path[PATH_MAX_LEN] = "/";
static FsdDirEntry g_entries[MAX_ENTRIES];
static uint32_t g_nentries;
static lv_obj_t *g_where;
static lv_obj_t *g_list;
static lv_obj_t *g_preview;
static lv_obj_t *g_info;
static char g_text[PREVIEW_MAX + 1];
static size_t g_text_len;
static lv_obj_t *g_rename;
static lv_obj_t *g_delete;
static lv_obj_t *g_mkdir;
static lv_obj_t *g_copy;
static lv_obj_t *g_picked_row;
static const FsdDirEntry *g_picked;

static bool Join(char *out, size_t size, const char *dir, const char *name)
{
    size_t n = strlen(dir);
    int len = snprintf(out, size, "%s%s%s", dir, (n > 0 && dir[n - 1] == '/') ? "" : "/", name);
    return len >= 0 && (size_t)len < size;
}

static void Show(void);

static lv_obj_t *AddRow(const char *symbol, uint32_t color, const char *text)
{
    lv_obj_t *row = lv_obj_create(g_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_ver(row, 4, 0);
    lv_obj_set_style_pad_hor(row, 6, 0);
    lv_obj_set_style_pad_column(row, 8, 0);
    AddZzSelectable(row);
    lv_obj_set_clickable(row, true);
    lv_obj_t *icon = lv_label_create(row);
    lv_label_set_text(icon, symbol);
    if (color)
        lv_obj_set_style_text_color(icon, GetZzColor(color), 0);
    lv_obj_t *name = lv_label_create(row);
    lv_label_set_text(name, text);
    return row;
}

static void Up(lv_event_t *e)
{
    (void)e;
    char *slash = strrchr(g_path, '/');
    if (slash == NULL || strcmp(g_path, "/") == 0)
        return;
    if (slash == g_path)
        slash[1] = '\0';
    else
        *slash = '\0';
    Show();
}

static bool Printable(const char *s, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 && c != '\n' && c != '\r' && c != '\t')
            return false;
    }
    return true;
}

static void Preview(const FsdDirEntry *ent)
{
    char path[PATH_MAX_LEN];
    if (!Join(path, sizeof(path), g_path, ent->name)) {
        lv_label_set_text(g_preview, "The path is too long.");
        return;
    }
    lv_label_set_text_fmt(g_info, "%s, %u bytes", ent->name, (unsigned)ent->size);
    if (IsImageName(ent->name)) {
        lv_label_set_text(g_preview, "Picture. Double-click to open it.");
        return;
    }
    uint32_t fd;
    uint32_t got = 0;
    if (OpenFile(&g_fsd, path, FSD_MODE_READ, &fd) != ZUZU_OK) {
        lv_label_set_text(g_preview, "Cannot open this file.");
        return;
    }
    while (got < PREVIEW_MAX) {
        uint32_t n = 0;
        if (ReadFile(&g_fsd, fd, g_text + got, PREVIEW_MAX - got, &n) != ZUZU_OK || n == 0)
            break;
        got += n;
    }
    CloseFile(&g_fsd, fd);
    g_text[got] = '\0';
    if (!Printable(g_text, got))
        lv_label_set_text(g_preview, "Binary file, no preview.");
    else if (got == 0)
        lv_label_set_text(g_preview, "Empty file.");
    else {
        lv_label_set_text_static(g_preview, g_text);
        g_text_len = got;
    }
}

static void Pick(lv_obj_t *row, const FsdDirEntry *ent)
{
    if (g_picked_row)
        lv_obj_remove_state(g_picked_row, LV_STATE_CHECKED);
    if (row)
        lv_obj_add_state(row, LV_STATE_CHECKED);
    g_picked_row = row;
    g_picked = ent;
    g_text_len = 0;
    lv_label_set_text(g_preview, "");
    if (!ent)
        lv_label_set_text(g_info, "Pick a file to preview it.");
    else if (ent->type == FSD_TYPE_DIR)
        lv_label_set_text_fmt(g_info, "%s, folder. Double-click to open it.", ent->name);
    else
        Preview(ent);
    lv_obj_set_state(g_mkdir, LV_STATE_DISABLED, !g_fsd_up);
    lv_obj_set_state(g_rename, LV_STATE_DISABLED, !ent);
    lv_obj_set_state(g_delete, LV_STATE_DISABLED, !ent);
    lv_obj_set_state(g_copy, LV_STATE_DISABLED, g_text_len == 0);
}

static void Clicked(lv_event_t *e)
{
    Pick(lv_event_get_current_target_obj(e),
         &g_entries[(uint32_t)(uintptr_t)lv_event_get_user_data(e)]);
}

/** @brief Shows a picture in the viewer, replacing the one opened before. */
static void OpenPicture(const char *path)
{
    static Spid pid = -1;
    Handle image = HANDLE_NONE;
    size_t size = 0;
    Err rc = ReadImageFile(&g_fsd, "/bin/viewer", &image, &size);
    if (rc == ZUZU_OK) {
        if (pid >= 0)
            DestroyHandle((Handle)pid);
        pid = -1;
        Handle task = HANDLE_NONE;
        char args[PATH_MAX_LEN + 8];
        int n = snprintf(args, sizeof(args), "viewer%c%s", '\0', path);
        rc = SpawnProcessObj(image, size, "viewer", args, (size_t)n + 1u, 2, &pid, &task);
        SysCloseHandle(image);
        if (rc == ZUZU_OK)
            SysCloseHandle(task);
        else
            pid = -1;
    }
    if (rc != ZUZU_OK)
        lv_label_set_text_fmt(g_info, "Cannot open the viewer: %s", StrToError(rc));
}

static void DoubleClicked(lv_event_t *e)
{
    const FsdDirEntry *ent = &g_entries[(uint32_t)(uintptr_t)lv_event_get_user_data(e)];
    char path[PATH_MAX_LEN];
    if (!Join(path, sizeof(path), g_path, ent->name))
        return;
    if (ent->type != FSD_TYPE_DIR) {
        if (IsImageName(ent->name))
            OpenPicture(path);
        return;
    }
    lv_indev_wait_release(lv_indev_active());
    strcpy(g_path, path);
    Show();
}

static lv_obj_t *Button(lv_obj_t *parent, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    return btn;
}

/* ---- changing files ---- */

/** @brief Ends a dialog's work: shows the folder again, or says why it failed. */
static const char *Finish(Err rc)
{
    if (rc == ZUZU_OK) {
        Show();
        return NULL;
    }
    return rc == ERR_BADARG      ? "That name cannot be used."
           : rc == ERR_DUPLICATE ? "There is already something with that name."
           : rc == ERR_BUSY      ? "It is in use by a program."
                                 : StrToError(rc);
}

/** @brief The path of @p name in the shown folder, if @p name can be a new file's name. */
static bool NewPath(char *out, size_t size, const char *name)
{
    if (name[0] == '\0' || name[0] == ' ' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return false;
    for (const char *p = name; *p; p++) {
        if ((unsigned char)*p < 0x20 || strchr("/\\:*?\"<>|", *p))
            return false;
    }
    return Join(out, size, g_path, name);
}

static const char *DoMkdir(const char *name)
{
    char path[PATH_MAX_LEN];
    if (!NewPath(path, sizeof(path), name))
        return Finish(ERR_BADARG);
    return Finish(MakeDirectory(&g_fsd, path));
}

static const char *DoRename(const char *name)
{
    char from[PATH_MAX_LEN];
    char to[PATH_MAX_LEN];
    if (strcmp(name, g_picked->name) == 0)
        return NULL;
    if (!NewPath(to, sizeof(to), name) || !Join(from, sizeof(from), g_path, g_picked->name))
        return Finish(ERR_BADARG);
    return Finish(RenameFile(&g_fsd, from, to));
}

static const char *DoDelete(const char *unused)
{
    (void)unused;
    char path[PATH_MAX_LEN];
    if (!Join(path, sizeof(path), g_path, g_picked->name))
        return Finish(ERR_BADARG);
    return Finish(MoveToLitter(&g_fsd, path));
}

static void Mkdir(lv_event_t *e)
{
    (void)e;
    AskZz("Name of the new folder:", "", "Create", DoMkdir);
}

static void Rename(lv_event_t *e)
{
    (void)e;
    if (g_picked)
        AskZz("New name:", g_picked->name, "Rename", DoRename);
}

static void Delete(lv_event_t *e)
{
    (void)e;
    if (!g_picked)
        return;
    char text[FSD_NAME_MAX + 64];
    snprintf(text, sizeof(text), "Move %s%s to the Litterbox?", g_picked->name,
             g_picked->type == FSD_TYPE_DIR ? " and everything in it" : "");
    AskZz(text, NULL, "Move", DoDelete);
}

static void CopyText(lv_event_t *e)
{
    (void)e;
    if (g_text_len > 0)
        (void)SetClipboard(GetLvWinConn(), g_text, g_text_len);
}

static void Show(void)
{
    lv_label_set_text(g_where, g_path);
    g_picked_row = NULL;
    lv_obj_clean(g_list);
    Pick(NULL, NULL);
    g_nentries = 0;
    if (!g_fsd_up) {
        lv_label_set_text(g_info, "The file system is not available.");
        return;
    }
    while (g_nentries < MAX_ENTRIES) {
        uint32_t got = 0;
        uint32_t want = MAX_ENTRIES - g_nentries < BATCH ? MAX_ENTRIES - g_nentries : BATCH;
        if (ReadDirectory(&g_fsd, g_path, g_nentries, &g_entries[g_nentries], want, &got) !=
                ZUZU_OK ||
            got == 0)
            break;
        g_nentries += got;
    }
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t i = 0; i < g_nentries; i++) {
            FsdDirEntry *ent = &g_entries[i];
            bool dir = ent->type == FSD_TYPE_DIR;
            if (dir != (pass == 0) || strcmp(ent->name, ".") == 0 ||
                strcmp(ent->name, "..") == 0 ||
                (strcmp(g_path, "/") == 0 && strcmp(ent->name, LITTER_NAME) == 0))
                continue;
            lv_obj_t *btn = AddRow(dir                      ? LV_SYMBOL_DIRECTORY
                                   : IsImageName(ent->name) ? LV_SYMBOL_IMAGE
                                                            : LV_SYMBOL_FILE,
                                   dir ? 0xe0b030 : 0, ent->name);
            lv_obj_add_event_cb(btn, Clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
            lv_obj_add_event_cb(btn, DoubleClicked, LV_EVENT_DOUBLE_CLICKED, (void *)(uintptr_t)i);
        }
    }
}

static void Build(lv_obj_t *parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(parent, 8, 0);

    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 8, 0);
    Button(bar, LV_SYMBOL_UP " Up", Up);
    g_mkdir = Button(bar, "New folder", Mkdir);
    g_rename = Button(bar, "Rename", Rename);
    g_delete = Button(bar, "Delete", Delete);
    g_where = lv_label_create(bar);
    lv_obj_set_flex_grow(g_where, 1);
    lv_label_set_long_mode(g_where, LV_LABEL_LONG_MODE_DOTS);

    lv_obj_t *body = lv_obj_create(parent);
    lv_obj_remove_style_all(body);
    lv_obj_set_width(body, LV_PCT(100));
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(body, 8, 0);

    g_list = lv_obj_create(body);
    lv_obj_set_size(g_list, 260, LV_PCT(100));
    lv_obj_set_flex_flow(g_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(g_list, 0, 0);
    AddZzSunken(g_list);

    lv_obj_t *side = CreateZzGroup(body, "Preview");
    lv_obj_set_height(side, LV_PCT(100));
    lv_obj_set_flex_grow(side, 1);
    g_info = lv_label_create(side);
    AddZzStyle(g_info, ZZ_STYLE_DIM);
    lv_obj_t *well = lv_obj_create(side);
    lv_obj_set_width(well, LV_PCT(100));
    lv_obj_set_flex_grow(well, 1);
    AddZzSunken(well);
    g_preview = lv_label_create(well);
    lv_obj_set_width(g_preview, LV_PCT(100));
    lv_label_set_long_mode(g_preview, LV_LABEL_LONG_MODE_WRAP);
    g_copy = Button(side, "Copy text", CopyText);

    g_fsd_up = ConnectFs(&g_fsd, FSD_SHM_DEFAULT) == ZUZU_OK;
    Show();
}

int main(void)
{
    WinSpec spec = {.width = 780, .height = 520, .layer = WM_LAYER_NORMAL, .title = "Filebox"};
    if (OpenLvWin(&spec) != ZUZU_OK)
        return 1;
    Build(CreateZzRoot());
    RunLvWin();
    return 0;
}
