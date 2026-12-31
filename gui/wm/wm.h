#ifndef WM_INTERNAL_H
#define WM_INTERNAL_H

#include <gfx/input.h>
#include <msg/session.h>
#include <proto/wm.h>
#include <stdbool.h>
#include <stdint.h>
#include <zuzu/types.h>
#include <zgfx/theme.h>

#define WM_TITLE_H ((int32_t)g_theme.title_h)
#define WM_BORDER ((int32_t)g_theme.border)

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8U) << 8) | (((g) & 0xFCU) << 3) | ((b) >> 3)))

typedef struct {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} Rect;

#define SHOW_FULL 255U

/** @brief How far a window has faded in, and where that is going. */
typedef struct {
    uint64_t start;
    int32_t slide;
    uint8_t show;
    uint8_t from;
    uint8_t to;
    bool active;
} Fade;

typedef struct {
    bool used;
    uint32_t id;
    uint32_t layer;
    Rect surf;
    char title[WM_TEXT_MAX];
    Session *session;
    WmShm *shm;
    const uint16_t *px;
    const uint8_t *alpha;
    InputWriter input;
    bool minimized;
    bool drawn;
    bool frame_due;
    Fade fade;
} Window;

/** @brief A closed window's last picture while it fades out. */
typedef struct {
    Window win;
    uint16_t *pixels;
    bool focused;
} Ghost;

extern Theme g_theme;
extern Window g_win[WM_MAX_WINDOWS];
extern int g_stack[WM_MAX_WINDOWS];
extern int g_nstack;
extern int g_focus;
extern int32_t g_screen_w;
extern int32_t g_screen_h;

bool RectEmpty(Rect r);
Rect RectIntersect(Rect a, Rect b);
Rect RectUnion(Rect a, Rect b);
bool RectContains(Rect r, int32_t x, int32_t y);

Rect WinOuter(const Window *w);
Rect WinTitleBar(const Window *w);
Rect WinCloseButton(const Window *w);
Rect WinMinButton(const Window *w);
bool WinVisible(const Window *w);

void ComposeInit(uint16_t *fb, uint32_t stride_px);
void ComposeSetTheme(const Theme *theme);
void ComposeSetWallpaper(uint32_t kind, const Shm *shm, int32_t w, int32_t h);
uint16_t Rgb565(uint32_t rgb);
bool Glass(void);
void Bevel(Rect clip, Rect r, bool sunken);
void Damage(Rect r);
void Blend(Rect clip, int32_t x, int32_t y, const uint8_t *mask, int32_t w, int32_t h,
           uint32_t rgb, uint32_t opacity);
void Fill(Rect clip, Rect r, uint16_t color);
int32_t TextWidth(const char *s);
void Text(Rect clip, int32_t x, int32_t y, const char *s, int32_t max_w, uint32_t rgb,
          uint32_t opacity);
uint16_t Lerp565(uint32_t a, uint32_t b, int32_t num, int32_t den);
void DamageAll(void);
bool ComposeDirty(void);
void ComposeFlush(bool to_screen);
void CursorMove(int32_t x, int32_t y, bool to_screen);

Rect AnimReach(const Window *w);
void AnimShow(Window *w, bool restored);
void AnimHide(Window *w);
void AnimClose(const Window *w, bool focused);
const Ghost *AnimGhost(int i);
void AnimTick(void);
bool AnimRunning(void);

void WinSignal(int i, uint32_t events);
void WinNotifyAll(uint32_t events);
void WinNotifyEvery(uint32_t events);
void WinRaise(int i);
void WinFocus(int i);
void WinFocusTopmost(void);
void WinMinimize(int i);
void WinDestroy(int i);
int WinAt(int32_t x, int32_t y);

extern bool g_booting;
void ComposeSetBrightness(uint32_t level);
void SplashStart(uint64_t now);
bool SplashTick(uint64_t now);
void SplashPaint(Rect clip);
void SplashStatus(const char *text);
void SplashFinish(void);
void SplashEnd(void);

Err WmServe(Loop *loop);

void InputPointer(int32_t x, int32_t y);
void InputButton(uint16_t code, bool down);
void InputKey(uint16_t usage, bool down);
void InputSync(void);
void InputWindowGone(int i);

#endif /* WM_INTERNAL_H */
