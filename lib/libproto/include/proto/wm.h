/**
 * @file
 * @brief Window manager protocol.
 *
 * Each window is a session (proto/session.h) with both doorbells. Its shared memory is a WmShm page
 * followed by the window's pixels: width * height in RGB565. The client draws into them and reports
 * changes with WM_DAMAGE; wm copies them to the screen and raises WM_EVT_FRAME. wm draws the frame
 * around the window (title bar, close and minimise buttons) and handles moving and focus.
 *
 * Input for a window arrives in its page. Pointer coordinates are relative to the window's top-left
 * pixel and are only sent while the pointer is over the window or a button held there is still
 * down.
 *
 * The ops that are not about one of the caller's own windows need no session.
 *
 * wm also keeps the clipboard: one piece of UTF-8 text, passed in memory objects because it does not
 * fit a message.
 */

#ifndef PROTO_WM_H
#define PROTO_WM_H

#include <proto/input.h>
#include <proto/session.h>

/** @brief Service name of wm. */
#define WM_SERVICE "/svc/wm"

/** @brief Read the screen's size: ProtoRequest in, WmInfoReply out. */
#define WM_INFO PROTO_OP(PROTO_WM, 1)
/** @brief List the windows: ProtoRequest in, WmList out. */
#define WM_LIST PROTO_OP(PROTO_WM, 2)
/** @brief Raise and focus a window, restoring it if minimised: WmIdRequest in, ProtoReply out. */
#define WM_FOCUS PROTO_OP(PROTO_WM, 3)
/** @brief Minimise a window: WmIdRequest in, ProtoReply out. */
#define WM_MINIMIZE PROTO_OP(PROTO_WM, 4)
/** @brief Read the current theme: ProtoRequest in, WmThemeReply out. */
#define WM_GET_THEME PROTO_OP(PROTO_WM, 5)
/** @brief Switch to a built-in theme by name: WmTextRequest in, ProtoReply out. */
#define WM_SET_THEME PROTO_OP(PROTO_WM, 6)
/** @brief Show a line under the boot splash: WmTextRequest in, ProtoReply out. */
#define WM_BOOT_STATUS PROTO_OP(PROTO_WM, 7)
/** @brief End the boot splash and show the desktop: ProtoRequest in, ProtoReply out. */
#define WM_BOOT_DONE PROTO_OP(PROTO_WM, 8)
/** @brief Show changed pixels of the session's window: WmDamageRequest in, ProtoReply out. */
#define WM_DAMAGE PROTO_OP(PROTO_WM, 9)
/** @brief Rename the session's window: WmTextRequest in, ProtoReply out. */
#define WM_SET_TITLE PROTO_OP(PROTO_WM, 10)
/** @brief Replace the clipboard: WmClipboardRequest and a mappable memory object in, ProtoReply
 * out. wm copies the text before it replies. */
#define WM_SET_CLIPBOARD PROTO_OP(PROTO_WM, 11)
/** @brief Read the clipboard: ProtoRequest in, WmClipboardReply and a mappable memory object out;
 * ERR_NOENT if it is empty. */
#define WM_GET_CLIPBOARD PROTO_OP(PROTO_WM, 12)

/** @brief Change the wallpaper: WmWallpaperRequest in, with a mappable memory object for
 * WM_WALLPAPER_IMAGE; ProtoReply out. wm keeps using the object. */
#define WM_SET_WALLPAPER PROTO_OP(PROTO_WM, 13)

/** @brief Wallpaper: the zuzu logo on the desktop colour. */
#define WM_WALLPAPER_LOGO 0u
/** @brief Wallpaper: the desktop colour. */
#define WM_WALLPAPER_PLAIN 1u
/** @brief Wallpaper: small dots. */
#define WM_WALLPAPER_DOTS 2u
/** @brief Wallpaper: a basket weave. */
#define WM_WALLPAPER_WEAVE 3u
/** @brief Wallpaper: a brick wall. */
#define WM_WALLPAPER_BRICKS 4u
/** @brief Wallpaper: a grid of diamonds. */
#define WM_WALLPAPER_DIAMONDS 5u
/** @brief Wallpaper: RGB565 pixels from the client, centred on the screen. */
#define WM_WALLPAPER_IMAGE 6u

/** @brief Event: the window's input ring has new events. */
#define WM_EVT_INPUT (1u << 0)
/** @brief Event: the last damage reached the screen; the client may draw again. */
#define WM_EVT_FRAME (1u << 1)
/** @brief Event: the user asked to close the window. */
#define WM_EVT_CLOSE (1u << 2)
/** @brief Event: the window list changed (focus, title, a window opened or closed). */
#define WM_EVT_WINDOWS (1u << 3)
/** @brief Event: the theme changed; read it again with WM_GET_THEME. */
#define WM_EVT_THEME (1u << 4)

/** @brief Below every normal window, never focused, no frame (the desktop). */
#define WM_LAYER_DESKTOP 0u
/** @brief An ordinary framed window. */
#define WM_LAYER_NORMAL 1u
/** @brief Above every normal window, no frame (the taskbar). */
#define WM_LAYER_PANEL 2u

/** @brief Window flag: one alpha byte per pixel follows the pixels; 0 is see-through. */
#define WM_WINDOW_ALPHA 1u

/** @brief Theme shape: square corners and Windows 98 bevels. */
#define THEME_SHAPE_BEVEL 0u
/** @brief Theme shape: see-through panes with round corners and glossy bars. */
#define THEME_SHAPE_GLASS 1u

/** @brief Most windows wm keeps at once. */
#define WM_MAX_WINDOWS 16u
/** @brief Longest window title or other text, with its NUL. */
#define WM_TEXT_MAX 32u
/** @brief Longest title in a WmList, with its NUL. */
#define WM_LIST_TITLE_MAX 20u

/** @brief Most bytes of text the clipboard holds. */
#define WM_CLIPBOARD_MAX 65536u

/** @brief Longest theme name, including the NUL. */
#define THEME_NAME_MAX 16u

/** @brief One theme. */
typedef struct {
    char name[THEME_NAME_MAX]; /**< Name, as `theme <name>` takes it. */
    uint32_t dark;             /**< Nonzero for light text on dark backgrounds. */
    uint32_t border;           /**< Width of a window's frame, in pixels. */
    uint32_t title_h;          /**< Height of a window's title bar, in pixels. */
    uint32_t desktop;          /**< Desktop colour. */
    uint32_t desktop_text;     /**< Text of desktop icons. */
    uint32_t face;             /**< Window background, buttons and frames. */
    uint32_t surface;          /**< Panels and groups inside a window. */
    uint32_t field;            /**< Text fields, lists and charts. */
    uint32_t text;             /**< Normal text. */
    uint32_t text_dim;         /**< Secondary text: captions and labels. */
    uint32_t text_on_accent;   /**< Text drawn on the accent colour. */
    uint32_t accent;           /**< Selection, focus and highlights. */
    uint32_t good;             /**< Success and "up" states. */
    uint32_t bad;              /**< Errors, "down" states and the close button. */
    uint32_t title;            /**< Focused title bar, start of its gradient. */
    uint32_t title_end;        /**< Focused title bar, end of its gradient. */
    uint32_t title_off;        /**< Unfocused title bar, start of its gradient. */
    uint32_t title_off_end;    /**< Unfocused title bar, end of its gradient. */
    uint32_t title_text;       /**< Focused title text. */
    uint32_t title_text_off;   /**< Unfocused title text. */
    uint32_t light;            /**< Lit edge of a bevel. */
    uint32_t shadow;           /**< Shaded edge of a bevel, and flat borders. */
    uint32_t edge;             /**< Outermost dark edge of a bevel or frame. */
    uint32_t taskbar;          /**< Panel background. */
    uint32_t taskbar_text;     /**< Panel text. */
    uint32_t shape;            /**< A THEME_SHAPE_* value. */
    uint32_t opacity;          /**< Opacity of window backgrounds, 0 to 255. */
    uint32_t desktop_end;      /**< Bottom of the desktop's gradient; glass only. */
    uint32_t select;           /**< Top of a selection bar; glass only. */
    uint32_t select_end;       /**< Bottom of a selection bar; glass only. */
    uint32_t taskbar_end;      /**< Bottom of the panel's gradient; glass only. */
} Theme;

/** @brief The first page a window's session shares with wm. */
typedef struct {
    volatile uint32_t events; /**< WM_EVT_* bits, set by wm and cleared by the client. */
    InputRing input;          /**< Input for the window. */
} WmShm;

/** @brief Offset of a window's pixels in its shared memory. */
#define WM_PIXELS_OFFSET 4096u
PROTO_ASSERT(sizeof(WmShm) <= WM_PIXELS_OFFSET, "WmShm must fit before the pixels");

/** @brief SESSION_START request: open a window. */
typedef struct {
    uint32_t op;             /**< SESSION_START. */
    uint32_t layer;          /**< A WM_LAYER_* value. */
    int32_t x;               /**< Desktop and panel layers: left edge on screen. */
    int32_t y;               /**< Desktop and panel layers: top edge on screen. */
    uint32_t width;          /**< Width in pixels. */
    uint32_t height;         /**< Height in pixels. */
    uint32_t flags;          /**< WM_WINDOW_* flags. */
    char title[WM_TEXT_MAX]; /**< NUL-terminated title. */
} WmStartRequest;
PROTO_REQUEST(WmStartRequest);

/** @brief The answer to a WmStartRequest. */
typedef struct {
    Err status;  /**< ZUZU_OK, or an error code. */
    uint32_t id; /**< The window's id. */
} WmStartReply;
PROTO_REPLY(WmStartReply);

/** @brief A request that names a window. */
typedef struct {
    uint32_t op; /**< WM_FOCUS or WM_MINIMIZE. */
    uint32_t id; /**< The window, of any client. */
} WmIdRequest;
PROTO_REQUEST(WmIdRequest);

/** @brief A request with a text. */
typedef struct {
    uint32_t op;            /**< The op. */
    char text[WM_TEXT_MAX]; /**< Title, theme name or status line, NUL-terminated. */
} WmTextRequest;
PROTO_REQUEST(WmTextRequest);

/** @brief A WM_DAMAGE request. */
typedef struct {
    uint32_t op;     /**< WM_DAMAGE. */
    int32_t x;       /**< Left edge of the changed area, in the window's pixels. */
    int32_t y;       /**< Top edge of the changed area. */
    uint32_t width;  /**< Width of the changed area. */
    uint32_t height; /**< Height of the changed area. */
} WmDamageRequest;
PROTO_REQUEST(WmDamageRequest);

/** @brief A WM_INFO reply. */
typedef struct {
    Err status;      /**< ZUZU_OK, or an error code. */
    uint32_t width;  /**< Screen width in pixels. */
    uint32_t height; /**< Screen height in pixels. */
} WmInfoReply;
PROTO_REPLY(WmInfoReply);

/** @brief A WM_GET_THEME reply. */
typedef struct {
    Err status;  /**< ZUZU_OK, or an error code. */
    Theme theme; /**< The current theme. */
} WmThemeReply;
PROTO_REPLY(WmThemeReply);

/** @brief A WM_SET_CLIPBOARD request. */
typedef struct {
    uint32_t op;  /**< WM_SET_CLIPBOARD. */
    uint32_t len; /**< Bytes of text at the start of the memory object, 1 to WM_CLIPBOARD_MAX. */
} WmClipboardRequest;
PROTO_REQUEST(WmClipboardRequest);

/** @brief A WM_GET_CLIPBOARD reply. */
typedef struct {
    Err status;   /**< ZUZU_OK, or an error code. */
    uint32_t len; /**< Bytes of text at the start of the memory object. */
} WmClipboardReply;
PROTO_REPLY(WmClipboardReply);

/** @brief A WM_SET_WALLPAPER request. */
typedef struct {
    uint32_t op;     /**< WM_SET_WALLPAPER. */
    uint32_t kind;   /**< A WM_WALLPAPER_* value. */
    uint32_t width;  /**< WM_WALLPAPER_IMAGE: width in pixels, at most the screen's. */
    uint32_t height; /**< WM_WALLPAPER_IMAGE: height in pixels, at most the screen's. */
} WmWallpaperRequest;
PROTO_REQUEST(WmWallpaperRequest);

/** @brief One window in a WmList. */
typedef struct {
    uint32_t id;                   /**< The window. */
    uint8_t focused;               /**< Non-zero for the focused window. */
    uint8_t minimized;             /**< Non-zero while minimised. */
    uint8_t layer;                 /**< A WM_LAYER_* value. */
    uint8_t reserved;              /**< Zero. */
    char title[WM_LIST_TITLE_MAX]; /**< NUL-terminated title, cut short if it does not fit. */
} WmWindowInfo;

/** @brief A WM_LIST reply. */
typedef struct {
    Err status;                       /**< ZUZU_OK, or an error code. */
    uint32_t count;                   /**< Entries in @c win. */
    WmWindowInfo win[WM_MAX_WINDOWS]; /**< Windows, bottom of the stack first. */
} WmList;
PROTO_REPLY(WmList);

#endif /* PROTO_WM_H */
