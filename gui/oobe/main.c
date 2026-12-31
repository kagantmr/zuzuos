#include <zgfx/lv_win.h>
#include <zgfx/zz_widgets.h>

#include <fs/fsd_client.h>
#include <net/config.h>
#include <string.h>
#include <wm/logo.h>
#include <zuzu/zuzu.h>

#define SETUP_DONE_PATH "/settings/setup"
#define BANNER_W 176
#define PAGES 5
#define SMALL_LOGO 160 /* 256 is full size. */

static lv_obj_t *g_banner;
static lv_obj_t *g_heading;
static lv_obj_t *g_body;
static lv_obj_t *g_back;
static lv_obj_t *g_next;
static lv_obj_t *g_next_label;
static lv_obj_t *g_steps[PAGES];
static lv_obj_t *g_logo;
static lv_obj_t *g_net_labels[3];
static lv_timer_t *g_net_timer;
static Handle g_netd = -1;
static int g_page;

static void ShowPage(int page);

static void MarkDone(void)
{
    FsdConn fsd = {0};
    if (ConnectFs(&fsd, FSD_SHM_DEFAULT) != ZUZU_OK)
        return;
    uint32_t fd;
    if (OpenFile(&fsd, SETUP_DONE_PATH, FSD_MODE_WRITE | FSD_MODE_CREATE_ALWAYS, &fd) == ZUZU_OK) {
        uint32_t put = 0;
        WriteFile(&fsd, fd, "done\n", 5, &put);
        CloseFile(&fsd, fd);
    }
    DisconnectFs(&fsd);
}

static lv_obj_t *Paragraph(const char *text)
{
    lv_obj_t *label = lv_label_create(g_body);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t *Logo(lv_obj_t *parent, uint32_t rgb)
{
    static const lv_image_dsc_t kLogo = {
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8, .w = LOGO_W,
                   .h = LOGO_H, .stride = LOGO_W},
        .data_size = sizeof(k_logo),
        .data = k_logo,
    };
    lv_obj_t *image = lv_image_create(parent);
    lv_image_set_src(image, &kLogo);
    lv_obj_set_style_image_recolor(image, GetZzColor(rgb), 0);
    lv_obj_set_style_image_recolor_opa(image, LV_OPA_COVER, 0);
    return image;
}

static lv_obj_t *Hero(void)
{
    lv_obj_t *box = lv_obj_create(g_body);
    lv_obj_remove_style_all(box);
    lv_obj_set_width(box, LV_PCT(100));
    lv_obj_set_flex_grow(box, 1);
    return box;
}

static void WelcomePage(void)
{
    Paragraph("Welcome to the zuzuOS Out-of-Box-Experience wizard! This wizard will help you configure and personalize"
              " your zuzuOS to your personal needs.");
    g_logo = Logo(Hero(), GetZzTheme()->accent);
    lv_obj_center(g_logo);
}

static void ThemePage(void)
{
    Paragraph("Select a theme to preview how it would look on your Desktop.");
    CreateZzThemePicker(g_body, NULL);
}

static void NetRefresh(lv_timer_t *timer)
{
    (void)timer;
    if (g_net_labels[0] == NULL)
        return;
    NetIf nif;
    Err rc = g_netd >= 0 ? ZUZU_OK : FindService(NET_SERVICE, TIMEOUT_POLL, &g_netd);
    if (rc == ZUZU_OK) {
        rc = GetNetInterface(g_netd, 0, &nif);
        if (rc == ERR_DEAD)
            CloseHandle(&g_netd);
    }
    if (rc != ZUZU_OK) {
        lv_label_set_text(g_net_labels[0], "none");
        lv_label_set_text(g_net_labels[1], "-");
        lv_label_set_text(g_net_labels[2], "-");
        return;
    }
    char ip[20];
    FormatIpv4(nif.ip, ip);
    lv_label_set_text_fmt(g_net_labels[0], "%s", nif.name[0] ? nif.name : "none");
    lv_label_set_text_fmt(g_net_labels[1], "%s", nif.link_up ? "connected" : "unplugged");
    lv_label_set_text(g_net_labels[2], nif.ip ? ip : "waiting for IP");
}

static void NetPage(void)
{
    Paragraph("zuzuOS sets up the network by itself. If the information below doesn't look right, make sure"
              " your network devices are configured correctly.");
    lv_obj_t *box = CreateZzGroup(g_body, NULL);
    lv_obj_set_width(box, LV_PCT(100));
    static const char *const kKeys[] = {"Adapter", "Cable", "Address"};
    for (int i = 0; i < 3; i++)
        g_net_labels[i] = CreateZzKeyValue(box, kKeys[i]);
    NetRefresh(NULL);
    g_net_timer = lv_timer_create(NetRefresh, 1000, NULL);
}

static void ZonePage(void)
{
    Paragraph("Pick the region and city closest to you.");
    CreateZzZonePicker(g_body);
}

static void ReadyPage(void)
{
    Paragraph("Double-click an icon on the desktop to open a program.");
    Paragraph("The Welcome icon will re-run this wizard.");
    lv_obj_t *tick = lv_label_create(Hero());
    lv_obj_set_style_text_font(tick, &lv_font_montserrat_28, 0);
    lv_label_set_text(tick, LV_SYMBOL_OK);
    lv_obj_set_size(tick, 72, 72);
    lv_obj_set_style_pad_top(tick, 20, 0);
    lv_obj_set_style_text_align(tick, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_radius(tick, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(tick, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(tick, GetZzColor(GetZzTheme()->accent), 0);
    lv_obj_set_style_text_color(tick, GetZzColor(GetZzTheme()->text_on_accent), 0);
    lv_obj_center(tick);
}

static const struct {
    const char *step;
    const char *heading;
    void (*build)(void);
} k_pages[PAGES] = {
    {"Welcome", "Welcome to zuzuOS", WelcomePage}, {"Look", "Choose a look", ThemePage},
    {"Clock", "Set your time", ZonePage},         {"Network", "Network", NetPage},
    {"Ready", "You're all set!", ReadyPage},
};

static void MarkSteps(void)
{
    const Theme *t = GetZzTheme();
    for (int i = 0; i < PAGES; i++) {
        lv_label_set_text_fmt(g_steps[i], "%s  %s", i < g_page ? LV_SYMBOL_OK : LV_SYMBOL_RIGHT,
                              k_pages[i].step);
        lv_obj_set_style_text_color(g_steps[i], GetZzColor(t->title_text), 0);
        lv_obj_set_style_text_opa(g_steps[i], i == g_page ? LV_OPA_COVER : 140, 0);
        lv_obj_set_state(g_steps[i], LV_STATE_CHECKED, i == g_page);
    }
}

static void ShowPage(int page)
{
    int32_t from = page > g_page ? 28 : page < g_page ? -28 : 0;
    g_page = page;
    if (g_net_timer) {
        lv_timer_delete(g_net_timer);
        g_net_timer = NULL;
    }
    memset(g_net_labels, 0, sizeof(g_net_labels));
    g_logo = NULL;
    lv_obj_clean(g_body);
    lv_label_set_text(g_heading, k_pages[page].heading);
    k_pages[page].build();
    if (from)
        EnterZz(g_body, from, 0);
    MarkSteps();
    lv_obj_set_state(g_back, LV_STATE_DISABLED, page == 0);
    lv_label_set_text(g_next_label, page == PAGES - 1 ? "Finish" : "Next");
}

static void Back(lv_event_t *e)
{
    (void)e;
    if (g_page > 0)
        ShowPage(g_page - 1);
}

static void Next(lv_event_t *e)
{
    (void)e;
    if (g_page < PAGES - 1) {
        ShowPage(g_page + 1);
        return;
    }
    MarkDone();
    QuitLvWin();
}

static void Cancel(lv_event_t *e)
{
    (void)e;
    QuitLvWin();
}

static lv_obj_t *Button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, lv_obj_t **label)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, 88, 28);
    lv_obj_t *l = lv_label_create(btn);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    if (label)
        *label = l;
    return btn;
}

static void Rethemed(void)
{
    const Theme *t = GetZzTheme();
    bool glass = t->shape == THEME_SHAPE_GLASS;
    lv_obj_set_style_bg_color(g_banner, GetZzColor(t->title), 0);
    lv_obj_set_style_bg_grad_color(g_banner, GetZzColor(t->title_end), 0);
    lv_obj_set_style_bg_opa(g_banner, glass ? 150 : LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(g_banner, GetZzColor(t->title_text), 0);
    lv_obj_set_style_image_recolor(lv_obj_get_child(g_banner, 0), GetZzColor(t->title_text), 0);
    if (g_logo)
        lv_obj_set_style_image_recolor(g_logo, GetZzColor(t->accent), 0);
    MarkSteps();
}

static void Build(lv_obj_t *root)
{
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *top = lv_obj_create(root);
    lv_obj_remove_style_all(top);
    lv_obj_set_width(top, LV_PCT(100));
    lv_obj_set_flex_grow(top, 1);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);

    g_banner = lv_obj_create(top);
    lv_obj_remove_style_all(g_banner);
    lv_obj_set_size(g_banner, BANNER_W, LV_PCT(100));
    lv_obj_set_style_bg_grad_dir(g_banner, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_pad_all(g_banner, 12, 0);
    lv_obj_set_style_pad_row(g_banner, 6, 0);
    lv_obj_set_flex_flow(g_banner, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(g_banner, false);
    lv_obj_t *mark = Logo(g_banner, 0xffffff);
    lv_obj_set_size(mark, LOGO_W * SMALL_LOGO / 256, LOGO_H * SMALL_LOGO / 256);
    lv_image_set_inner_align(mark, LV_IMAGE_ALIGN_CENTER);
    lv_image_set_scale(mark, SMALL_LOGO);
    lv_obj_set_style_margin_bottom(mark, 14, 0);
    for (int i = 0; i < PAGES; i++) {
        g_steps[i] = lv_label_create(g_banner);
        lv_obj_set_width(g_steps[i], LV_PCT(100));
        lv_obj_set_style_pad_hor(g_steps[i], 10, 0);
        lv_obj_set_style_pad_ver(g_steps[i], 6, 0);
        AddZzSelectable(g_steps[i]);
    }

    lv_obj_t *page = lv_obj_create(top);
    lv_obj_remove_style_all(page);
    lv_obj_set_height(page, LV_PCT(100));
    lv_obj_set_flex_grow(page, 1);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(page, 18, 0);
    lv_obj_set_style_pad_row(page, 14, 0);
    g_heading = lv_label_create(page);
    lv_obj_set_style_text_font(g_heading, &lv_font_montserrat_28, 0);
    g_body = lv_obj_create(page);
    lv_obj_remove_style_all(g_body);
    lv_obj_set_width(g_body, LV_PCT(100));
    lv_obj_set_flex_grow(g_body, 1);
    lv_obj_set_flex_flow(g_body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(g_body, 8, 0);

    lv_obj_t *rule = lv_obj_create(root);
    lv_obj_remove_style_all(rule);
    lv_obj_set_size(rule, LV_PCT(100), 2);
    AddZzSunken(rule);

    lv_obj_t *buttons = lv_obj_create(root);
    lv_obj_remove_style_all(buttons);
    lv_obj_set_size(buttons, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(buttons, 10, 0);
    lv_obj_set_style_pad_column(buttons, 6, 0);
    g_back = Button(buttons, "Back", Back, NULL);
    g_next = Button(buttons, "Next", Next, &g_next_label);
    lv_obj_t *cancel = Button(buttons, "Cancel", Cancel, NULL);
    lv_obj_set_style_margin_left(cancel, 8, 0);

    Rethemed();
    ShowPage(0);
}

int main(void)
{
    WinSpec spec = {.width = 660, .height = 440, .layer = WM_LAYER_NORMAL, .title = "Welcome"};
    if (OpenLvWin(&spec) != ZUZU_OK)
        return 1;
    Build(CreateZzRoot());
    SetLvWinThemeHandler(Rethemed);
    RunLvWin();
    return 0;
}
