#define _GNU_SOURCE
#include "host_linux.h"
#include <SDL3/SDL.h>
#include <curl/curl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <webp/demux.h>
#include "proto/fractional-scale-v1.h"
#include "proto/viewporter.h"
#include "proto/xdg-activation-v1.h"
#include "proto/text-input-unstable-v3.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <limits.h>
#include <linux/input-event-codes.h>

#include <cairo/cairo.h>
#include <pango/pangocairo.h>
#include <gio/gio.h>
#include <dlfcn.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-compose.h>
#include <wayland-client.h>
#include <wayland-cursor.h>

#include "xdg-shell-client-protocol.h"
#include "xdg-decoration-client-protocol.h"
#include "primary-selection-client-protocol.h"

// ============================================================================
// Lazy dlopen bindings for Cairo / Pango / GObject (zero startup cost on --help & warm IPC!)
// ============================================================================

typedef struct {
    int loaded;
    void *h_cairo;
    void *h_pango;
    void *h_pangocairo;
    void *h_gobj;

    cairo_surface_t* (*c_img_create)(cairo_format_t, int, int);
    cairo_surface_t* (*c_img_create_for_data)(unsigned char*, cairo_format_t, int, int, int);
    int              (*c_img_get_w)(cairo_surface_t*);
    int              (*c_img_get_h)(cairo_surface_t*);
    void             (*c_surf_destroy)(cairo_surface_t*);
    void             (*c_surf_flush)(cairo_surface_t*);
    cairo_status_t   (*c_surf_write_png)(cairo_surface_t*, const char*);
    cairo_t*         (*c_create)(cairo_surface_t*);
    void             (*c_destroy)(cairo_t*);
    void             (*c_reset_clip)(cairo_t*);
    void             (*c_save)(cairo_t*);
    void             (*c_restore)(cairo_t*);
    void             (*c_rectangle)(cairo_t*, double, double, double, double);
    void             (*c_clip)(cairo_t*);
    void             (*c_paint)(cairo_t*);
    void             (*c_set_rgba)(cairo_t*, double, double, double, double);
    void             (*c_set_surf)(cairo_t*, cairo_surface_t*, double, double);
    cairo_pattern_t* (*c_get_src)(cairo_t*);
    void             (*c_pat_filter)(cairo_pattern_t*, cairo_filter_t);
    void             (*c_set_lw)(cairo_t*, double);
    void             (*c_set_cap)(cairo_t*, cairo_line_cap_t);
    void             (*c_set_dash)(cairo_t*, const double*, int, double);
    void             (*c_new_sub_path)(cairo_t*);
    void             (*c_arc)(cairo_t*, double, double, double, double, double);
    void             (*c_close_path)(cairo_t*);
    void             (*c_fill)(cairo_t*);
    void             (*c_stroke)(cairo_t*);
    void             (*c_move_to)(cairo_t*, double, double);
    void             (*c_line_to)(cairo_t*, double, double);
    void             (*c_curve_to)(cairo_t*, double, double, double, double, double, double);
    void             (*c_translate)(cairo_t*, double, double);
    void             (*c_scale)(cairo_t*, double, double);

    PangoLayout*          (*pc_create_layout)(cairo_t*);
    void                  (*pc_update_layout)(cairo_t*, PangoLayout*);
    void                  (*pc_show_layout)(cairo_t*, PangoLayout*);
    PangoFontDescription* (*p_desc_new)(void);
    void                  (*p_desc_set_family)(PangoFontDescription*, const char*);
    void                  (*p_desc_set_abs_size)(PangoFontDescription*, double);
    void                  (*p_desc_free)(PangoFontDescription*);
    void                  (*p_set_desc)(PangoLayout*, const PangoFontDescription*);
    void                  (*p_set_width)(PangoLayout*, int);
    void                  (*p_set_wrap)(PangoLayout*, PangoWrapMode);
    void                  (*p_set_spacing)(PangoLayout*, int);
    void                  (*p_set_align)(PangoLayout*, PangoAlignment);
    void                  (*p_set_text)(PangoLayout*, const char*, int);
    void                  (*p_set_attrs)(PangoLayout*, PangoAttrList*);
    void                  (*p_get_pixel_size)(PangoLayout*, int*, int*);
    gboolean              (*p_xy_to_index)(PangoLayout*, int, int, int*, int*);
    void                  (*p_index_to_pos)(PangoLayout*, int, PangoRectangle*);
    int                   (*p_get_baseline)(PangoLayout*);
    PangoAttrList*        (*p_attr_list_new)(void);
    void                  (*p_attr_list_insert)(PangoAttrList*, PangoAttribute*);
    void                  (*p_attr_list_unref)(PangoAttrList*);
    PangoAttribute*       (*p_attr_weight)(PangoWeight);
    PangoAttribute*       (*p_attr_style)(PangoStyle);
    PangoAttribute*       (*p_attr_strike)(gboolean);
    PangoAttribute*       (*p_attr_under)(PangoUnderline);
    PangoAttribute*       (*p_attr_family)(const char*);
    PangoAttribute*       (*p_attr_size_abs)(int);
    PangoAttribute*       (*p_attr_fg)(guint16, guint16, guint16);
    PangoAttribute*       (*p_attr_bg)(guint16, guint16, guint16);
    PangoAttribute*       (*p_attr_bg_alpha)(guint16);
    void                  (*g_unref)(gpointer);
} GfxApi;

static GfxApi G = {0};

static int load_gfx_api(void) {
    if (G.loaded) return 1;
    G.h_cairo      = dlopen("libcairo.so.2", RTLD_LAZY | RTLD_LOCAL);
    G.h_pango      = dlopen("libpango-1.0.so.0", RTLD_LAZY | RTLD_LOCAL);
    G.h_pangocairo = dlopen("libpangocairo-1.0.so.0", RTLD_LAZY | RTLD_LOCAL);
    G.h_gobj       = dlopen("libgobject-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!G.h_cairo || !G.h_pango || !G.h_pangocairo || !G.h_gobj) return 0;

    #define LD(h, f, sym) G.f = dlsym(h, sym); if (!G.f) return 0
    LD(G.h_cairo, c_img_create, "cairo_image_surface_create");
    LD(G.h_cairo, c_img_create_for_data, "cairo_image_surface_create_for_data");
    LD(G.h_cairo, c_img_get_w, "cairo_image_surface_get_width");
    LD(G.h_cairo, c_img_get_h, "cairo_image_surface_get_height");
    LD(G.h_cairo, c_surf_destroy, "cairo_surface_destroy");
    LD(G.h_cairo, c_surf_flush, "cairo_surface_flush");
    LD(G.h_cairo, c_surf_write_png, "cairo_surface_write_to_png");
    LD(G.h_cairo, c_create, "cairo_create");
    LD(G.h_cairo, c_destroy, "cairo_destroy");
    LD(G.h_cairo, c_reset_clip, "cairo_reset_clip");
    LD(G.h_cairo, c_save, "cairo_save");
    LD(G.h_cairo, c_restore, "cairo_restore");
    LD(G.h_cairo, c_rectangle, "cairo_rectangle");
    LD(G.h_cairo, c_clip, "cairo_clip");
    LD(G.h_cairo, c_paint, "cairo_paint");
    LD(G.h_cairo, c_set_rgba, "cairo_set_source_rgba");
    LD(G.h_cairo, c_set_surf, "cairo_set_source_surface");
    LD(G.h_cairo, c_get_src, "cairo_get_source");
    LD(G.h_cairo, c_pat_filter, "cairo_pattern_set_filter");
    LD(G.h_cairo, c_set_lw, "cairo_set_line_width");
    LD(G.h_cairo, c_set_cap, "cairo_set_line_cap");
    LD(G.h_cairo, c_set_dash, "cairo_set_dash");
    LD(G.h_cairo, c_new_sub_path, "cairo_new_sub_path");
    LD(G.h_cairo, c_arc, "cairo_arc");
    LD(G.h_cairo, c_close_path, "cairo_close_path");
    LD(G.h_cairo, c_fill, "cairo_fill");
    LD(G.h_cairo, c_stroke, "cairo_stroke");
    LD(G.h_cairo, c_move_to, "cairo_move_to");
    LD(G.h_cairo, c_line_to, "cairo_line_to");
    LD(G.h_cairo, c_curve_to, "cairo_curve_to");
    LD(G.h_cairo, c_translate, "cairo_translate");
    LD(G.h_cairo, c_scale, "cairo_scale");

    LD(G.h_pangocairo, pc_create_layout, "pango_cairo_create_layout");
    LD(G.h_pangocairo, pc_update_layout, "pango_cairo_update_layout");
    LD(G.h_pangocairo, pc_show_layout, "pango_cairo_show_layout");
    LD(G.h_pango, p_desc_new, "pango_font_description_new");
    LD(G.h_pango, p_desc_set_family, "pango_font_description_set_family");
    LD(G.h_pango, p_desc_set_abs_size, "pango_font_description_set_absolute_size");
    LD(G.h_pango, p_desc_free, "pango_font_description_free");
    LD(G.h_pango, p_set_desc, "pango_layout_set_font_description");
    LD(G.h_pango, p_set_width, "pango_layout_set_width");
    LD(G.h_pango, p_set_wrap, "pango_layout_set_wrap");
    LD(G.h_pango, p_set_spacing, "pango_layout_set_spacing");
    LD(G.h_pango, p_set_align, "pango_layout_set_alignment");
    LD(G.h_pango, p_set_text, "pango_layout_set_text");
    LD(G.h_pango, p_set_attrs, "pango_layout_set_attributes");
    LD(G.h_pango, p_get_pixel_size, "pango_layout_get_pixel_size");
    LD(G.h_pango, p_xy_to_index, "pango_layout_xy_to_index");
    LD(G.h_pango, p_index_to_pos, "pango_layout_index_to_pos");
    LD(G.h_pango, p_get_baseline, "pango_layout_get_baseline");
    LD(G.h_pango, p_attr_list_new, "pango_attr_list_new");
    LD(G.h_pango, p_attr_list_insert, "pango_attr_list_insert");
    LD(G.h_pango, p_attr_list_unref, "pango_attr_list_unref");
    LD(G.h_pango, p_attr_weight, "pango_attr_weight_new");
    LD(G.h_pango, p_attr_style, "pango_attr_style_new");
    LD(G.h_pango, p_attr_strike, "pango_attr_strikethrough_new");
    LD(G.h_pango, p_attr_under, "pango_attr_underline_new");
    LD(G.h_pango, p_attr_family, "pango_attr_family_new");
    LD(G.h_pango, p_attr_size_abs, "pango_attr_size_new_absolute");
    LD(G.h_pango, p_attr_fg, "pango_attr_foreground_new");
    LD(G.h_pango, p_attr_bg, "pango_attr_background_new");
    LD(G.h_pango, p_attr_bg_alpha, "pango_attr_background_alpha_new");
    LD(G.h_gobj, g_unref, "g_object_unref");
    #undef LD
    G.loaded = 1;
    return 1;
}

#define cairo_image_surface_create           G.c_img_create
#define cairo_image_surface_create_for_data  G.c_img_create_for_data
#define cairo_image_surface_get_width        G.c_img_get_w
#define cairo_image_surface_get_height       G.c_img_get_h
#define cairo_surface_destroy                G.c_surf_destroy
#define cairo_surface_flush                  G.c_surf_flush
#define cairo_surface_write_to_png           G.c_surf_write_png
#define cairo_create                         G.c_create
#define cairo_destroy                        G.c_destroy
#define cairo_reset_clip                     G.c_reset_clip
#define cairo_save                           G.c_save
#define cairo_restore                        G.c_restore
#define cairo_rectangle                      G.c_rectangle
#define cairo_clip                           G.c_clip
#define cairo_paint                          G.c_paint
#define cairo_set_source_rgba                G.c_set_rgba
#define cairo_set_source_surface             G.c_set_surf
#define cairo_get_source                     G.c_get_src
#define cairo_pattern_set_filter             G.c_pat_filter
#define cairo_set_line_width                 G.c_set_lw
#define cairo_set_line_cap                   G.c_set_cap
#define cairo_set_dash                       G.c_set_dash
#define cairo_new_sub_path                   G.c_new_sub_path
#define cairo_arc                            G.c_arc
#define cairo_close_path                     G.c_close_path
#define cairo_fill                           G.c_fill
#define cairo_stroke                         G.c_stroke
#define cairo_move_to                        G.c_move_to
#define cairo_line_to                        G.c_line_to
#define cairo_curve_to                       G.c_curve_to
#define cairo_translate                      G.c_translate
#define cairo_scale                          G.c_scale

#define pango_cairo_create_layout            G.pc_create_layout
#define pango_cairo_update_layout            G.pc_update_layout
#define pango_cairo_show_layout              G.pc_show_layout
#define pango_font_description_new           G.p_desc_new
#define pango_font_description_set_family    G.p_desc_set_family
#define pango_font_description_set_absolute_size G.p_desc_set_abs_size
#define pango_font_description_free          G.p_desc_free
#define pango_layout_set_font_description    G.p_set_desc
#define pango_layout_set_width               G.p_set_width
#define pango_layout_set_wrap                G.p_set_wrap
#define pango_layout_set_spacing             G.p_set_spacing
#define pango_layout_set_alignment           G.p_set_align
#define pango_layout_set_text                G.p_set_text
#define pango_layout_set_attributes          G.p_set_attrs
#define pango_layout_get_pixel_size          G.p_get_pixel_size
#define pango_layout_xy_to_index             G.p_xy_to_index
#define pango_layout_index_to_pos            G.p_index_to_pos
#define pango_layout_get_baseline            G.p_get_baseline
#define pango_attr_list_new                  G.p_attr_list_new
#define pango_attr_list_insert               G.p_attr_list_insert
#define pango_attr_list_unref                G.p_attr_list_unref
#define pango_attr_weight_new                G.p_attr_weight
#define pango_attr_style_new                 G.p_attr_style
#define pango_attr_strikethrough_new         G.p_attr_strike
#define pango_attr_underline_new             G.p_attr_under
#define pango_attr_family_new                G.p_attr_family
#define pango_attr_size_new_absolute         G.p_attr_size_abs
#define pango_attr_foreground_new            G.p_attr_fg
#define pango_attr_background_new            G.p_attr_bg
#define pango_attr_background_alpha_new      G.p_attr_bg_alpha
#define g_object_unref                       G.g_unref

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ============================================================================
// Event Queue
// ============================================================================

#define EV_QUEUE_CAP 512

typedef struct {
    uint64_t kind;
    uint64_t mods;
    uint64_t button;
    uint64_t clicks;
    double   x, y;
    double   dx, dy;
    uint64_t precise;
    char     key[64];
    char    *text;
    size_t   text_len;
} MdEvent;

typedef struct {
    uint64_t         id;
    cairo_surface_t *surf;
    uint8_t         *pixels;
    uint64_t         w, h;
} MdImage;

#define MAX_HOST_IMAGES 512
#define MAX_HOST_FETCHES 64

typedef struct {
    char    *url;
    GdkPixbuf *decoded;
    uint8_t *data;
    size_t   len;
    int      state; // 0=empty, 1=pending, 2=ready, 3=failed
} MdFetchSlot;

typedef struct MdIpc {
    int             listen_fd;
    int             lock_fd;
    char            sock_path[PATH_MAX];
    char            lock_path[PATH_MAX];
    dev_t           sock_dev;
    ino_t           sock_ino;
    pthread_t       thread;
    volatile int    stop;
    struct MdHost  *host;
    pthread_mutex_t mu;
} MdIpc;

typedef struct MdHost {
    int              headless;
    int              use_x11;
    uint64_t         width;
    uint64_t         height;
    double           scale;
    int              configured;
    int              closed;
    int              wake_fd;

    // Event ring buffer
    pthread_mutex_t  ev_mu;
    MdEvent          ev_ring[EV_QUEUE_CAP];
    size_t           ev_head;
    size_t           ev_tail;
    MdEvent          cur_ev;

    // Cairo + Pango rendering
    cairo_surface_t      *draw_surf;
    cairo_t              *cr;
    PangoLayout          *layout;
    PangoFontDescription *cached_desc;
    char                  cached_family[128];
    double                cached_fsize;
    uint64_t              layout_hash;
    int                   layout_valid;
    char                  ui_font[128];
    char                  mono_font[128];
    double                last_text_w;
    double                last_text_h;
    double                last_caret_x;
    double                last_caret_y;
    double                last_caret_h;
    MdImage               images[MAX_HOST_IMAGES];

    // Pointer / click tracking
    double           mouse_x;
    double           mouse_y;
    uint64_t         last_click_ns;
    double           last_click_x;
    double           last_click_y;
    uint64_t         last_click_btn;
    uint64_t         click_count;
    uint64_t         mods;
    uint32_t         last_serial;
    uint64_t         cur_cursor;

    // Wayland per-frame scroll accumulator (GPUI wl_pointer v5..v8 parity)
    uint32_t         wl_axis_source;
    int              wl_axis_source_seen;
    int              wl_scroll_recv;
    int              wl_has_axis;
    double           wl_axis_dx;
    double           wl_axis_dy;
    int              wl_has_disc;
    double           wl_disc_dx;
    double           wl_disc_dy;
    int              wl_scroll_stopped;

    // Key repeat
    int              repeat_rate;
    int              repeat_delay;
    uint32_t         repeat_keycode;
    uint64_t         repeat_next_ns;
    int              repeating;

    // Clipboard
    char            *clip_buf;
    size_t           clip_len;
    char            *prim_buf;
    size_t           prim_len;

    // Wayland state
    struct wl_display                     *wl_disp;
    struct wl_registry                    *wl_reg;
    struct wl_compositor                  *wl_comp;
    struct wl_shm                         *wl_shm;
    struct wl_seat                        *wl_seat;
    struct wl_pointer                     *wl_ptr;
    struct wl_keyboard                    *wl_kbd;
    struct wl_data_device_manager         *wl_ddm;
    struct wl_data_device                 *wl_dd;
    struct wl_data_source                 *wl_clip_src;
    struct wl_data_offer                  *wl_clip_offer;
    struct wl_data_offer                  *wl_dnd_offer;
    struct zwp_primary_selection_device_manager_v1 *wl_psdm;
    struct zwp_primary_selection_device_v1 *wl_psd;
    struct zwp_primary_selection_source_v1 *wl_prim_src;
    struct zwp_primary_selection_offer_v1  *wl_prim_offer;
    struct xdg_wm_base                    *xdg_base;
    struct zxdg_decoration_manager_v1     *xdg_deco_mgr;
    struct wl_surface                     *wl_surf;
    struct xdg_surface                    *xdg_surf;
    struct xdg_toplevel                   *xdg_top;
    struct zxdg_toplevel_decoration_v1    *xdg_deco;
    struct wl_cursor_theme                *wl_cur_theme;
    struct wl_surface                     *wl_cur_surf;

    // Wayland quad-buffered SHM + vsync frame pacing (zero buffer-overwrite flicker!)
    #define SHM_SLOTS 4
    struct wl_buffer   *shm_buf[SHM_SLOTS];
    uint8_t            *shm_data[SHM_SLOTS];
    size_t              shm_size[SHM_SLOTS];
    int                 shm_busy[SHM_SLOTS];
    uint64_t            shm_w[SHM_SLOTS];
    uint64_t            shm_h[SHM_SLOTS];
    int                 cur_slot;
    struct wl_callback *frame_cb;
    int                 frame_pending;
    int                 frame_dirty;
    int                 first_committed;
    uint64_t            last_commit_ns;
    uint64_t            opaque_w;
    uint64_t            opaque_h;
    uint64_t            pending_w;
    uint64_t            pending_h;

    // XKB
    struct xkb_context       *xkb_ctx;
    struct xkb_keymap        *xkb_map;
    struct xkb_state         *xkb_st;
    struct xkb_compose_table *xkb_cmp_tbl;
    struct xkb_compose_state *xkb_cmp_st;

    SDL_Window *window;
    SDL_Keycode plain_key, shifted_key;
    SDL_Cursor *cursor;
    double unit;
    char preedit[4096];
    SDL_Rect ime_area;
    char marked[4096], commit_text[4096];
    bool ime_focused, ime_committed;
    char surrounding[4001];
    uint32_t ime_before, ime_after, ime_serial;
    uint64_t ime_cursor, ime_anchor, ime_tab, ime_offset, ime_generation;
    struct zwp_text_input_manager_v3 *input_manager;
    struct zwp_text_input_v3 *input;
    struct wp_viewporter *viewporter;
    struct wp_viewport *viewport;
    struct wp_fractional_scale_manager_v1 *scales;
    struct wp_fractional_scale_v1 *fractional;
    struct xdg_activation_v1 *activation;

    MdIpc           *ipc;

    // Async background remote image fetch cache (never blocks frame 1!)
    pthread_mutex_t  fetch_mu;
    MdFetchSlot      fetches[MAX_HOST_FETCHES];
} MdHost;

// ============================================================================
// Utilities
// ============================================================================

uint64_t md_host_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

uint64_t md_host_get_uid(void) {
    return (uint64_t)getuid();
}

static void host_wake(MdHost *h) {
    if (!h || h->wake_fd < 0) return;
    uint64_t one = 1;
    ssize_t r = write(h->wake_fd, &one, sizeof(one));
    (void)r;
}

static void ev_clear(MdEvent *e) {
    if (e->text) {
        free(e->text);
        e->text = NULL;
        e->text_len = 0;
    }
    memset(e, 0, sizeof(*e));
}

static void host_push_event(MdHost *h, MdEvent ev) {
    pthread_mutex_lock(&h->ev_mu);
    // Coalesce consecutive MOUSE_MOVE or REDRAW events in place to avoid redraw storms & input lag
    if (h->ev_head != h->ev_tail && (ev.kind == MD_EV_MOUSE_MOVE || ev.kind == MD_EV_REDRAW)) {
        size_t last = (h->ev_tail + EV_QUEUE_CAP - 1) % EV_QUEUE_CAP;
        if (h->ev_ring[last].kind == ev.kind) {
            ev_clear(&h->ev_ring[last]);
            h->ev_ring[last] = ev;
            pthread_mutex_unlock(&h->ev_mu);
            host_wake(h);
            return;
        }
    }
    size_t next = (h->ev_tail + 1) % EV_QUEUE_CAP;
    if (next == h->ev_head) {
        ev_clear(&h->ev_ring[h->ev_head]);
        h->ev_head = (h->ev_head + 1) % EV_QUEUE_CAP;
    }
    h->ev_ring[h->ev_tail] = ev;
    h->ev_tail = next;
    pthread_mutex_unlock(&h->ev_mu);
    host_wake(h);
}

static void host_push_text_event(MdHost *h, uint64_t kind, const char *s, size_t len) {
    MdEvent ev = {0};
    ev.kind = kind;
    if (s && len > 0) {
        ev.text = malloc(len + 1);
        if (ev.text) {
            memcpy(ev.text, s, len);
            ev.text[len] = '\0';
            ev.text_len = len;
        }
    }
    host_push_event(h, ev);
}

static int host_pop_event(MdHost *h, MdEvent *out) {
    pthread_mutex_lock(&h->ev_mu);
    if (h->ev_head == h->ev_tail) {
        pthread_mutex_unlock(&h->ev_mu);
        return 0;
    }
    *out = h->ev_ring[h->ev_head];
    memset(&h->ev_ring[h->ev_head], 0, sizeof(MdEvent));
    h->ev_head = (h->ev_head + 1) % EV_QUEUE_CAP;
    pthread_mutex_unlock(&h->ev_mu);
    return 1;
}

static void set_rgba(cairo_t *cr, uint32_t rgba) {
    double r = ((rgba >> 24) & 0xffu) / 255.0;
    double g = ((rgba >> 16) & 0xffu) / 255.0;
    double b = ((rgba >> 8)  & 0xffu) / 255.0;
    double a = ( rgba        & 0xffu) / 255.0;
    cairo_set_source_rgba(cr, r, g, b, a);
}

static void rounded_rect_path(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r <= 0.0) {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    if (r > w * 0.5) r = w * 0.5;
    if (r > h * 0.5) r = h * 0.5;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r,     r, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r,  0.0,        M_PI * 0.5);
    cairo_arc(cr, x + r,     y + h - r, r,  M_PI * 0.5, M_PI);
    cairo_arc(cr, x + r,     y + r,     r,  M_PI,       M_PI * 1.5);
    cairo_close_path(cr);
}

// ============================================================================
// Single-Instance Unix Socket IPC (Protocol v2, mdeditor-blood-2.sock)
// ============================================================================

#define IPC_SOCK_NAME "mdeditor-blood-2.sock"
#define IPC_LOCK_NAME "mdeditor-blood-2.lock"
#define IPC_MAX_MSG   (16u * 1024u * 1024u)

static int check_private_dir(const char *dir) {
    if (!dir || dir[0] != '/') return 0;
    uid_t uid = getuid();
    struct stat st;
    if (lstat(dir, &st) != 0) {
        if (errno == ENOENT) {
            if (mkdir(dir, 0700) != 0) return 0;
            if (lstat(dir, &st) != 0) return 0;
        } else {
            return 0;
        }
    }
    if (!S_ISDIR(st.st_mode)) return 0;
    if (st.st_uid != uid) return 0;
    if ((st.st_mode & 0077) != 0) return 0;
    // Check ancestors
    char buf[PATH_MAX];
    size_t n = strlen(dir);
    if (n >= sizeof(buf)) return 0;
    memcpy(buf, dir, n + 1);
    while (n > 1) {
        while (n > 1 && buf[n - 1] == '/') buf[--n] = '\0';
        char *sl = strrchr(buf, '/');
        if (!sl || sl == buf) break;
        *sl = '\0';
        n = (size_t)(sl - buf);
        struct stat ast;
        if (lstat(buf, &ast) != 0) return 0;
        if (!S_ISDIR(ast.st_mode)) return 0;
        if (ast.st_uid != uid && ast.st_uid != 0) return 0;
        if ((ast.st_mode & 0022) != 0 && (ast.st_mode & S_ISVTX) == 0) return 0;
    }
    return 1;
}

static int connect_unix_sock(const char *sock_path) {
    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    if (strlen(sock_path) >= sizeof(addr.sun_path)) return -1;
    strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct timeval tv = { .tv_sec = 0, .tv_usec = 400000 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int write_all_fd(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return 0;
        }
        if (!n) { errno = EIO; return 0; }
        off += (size_t)n;
    }
    return 1;
}

static int read_all_timeout(int fd, uint8_t *buf, size_t len, uint64_t deadline_ns) {
    size_t off = 0;
    while (off < len) {
        uint64_t now = md_host_now_ns();
        if (now >= deadline_ns) return 0;
        int ms = (int)((deadline_ns - now) / 1000000ull);
        if (ms < 1) ms = 1;
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        int pr = poll(&pfd, 1, ms);
        if (pr <= 0) {
            if (pr < 0 && errno == EINTR) continue;
            return 0;
        }
        ssize_t n = read(fd, buf + off, len - off);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return 0;
        }
        off += (size_t)n;
    }
    return 1;
}

uint64_t md_host_ipc_try_send(const uint8_t *dir, size_t dir_len, const uint8_t *msg, size_t msg_len) {
    if (!dir || dir_len == 0 || dir_len >= PATH_MAX - 64) return 0;
    char d[PATH_MAX];
    memcpy(d, dir, dir_len);
    d[dir_len] = '\0';
    if (!check_private_dir(d)) return 0;
    char sock_path[PATH_MAX];
    snprintf(sock_path, sizeof(sock_path), "%s/%s", d, IPC_SOCK_NAME);
    int fd = connect_unix_sock(sock_path);
    if (fd < 0) return 0;
    int ok = write_all_fd(fd, msg, msg_len);
    close(fd);
    return ok ? 1u : 0u;
}

static void *ipc_listener_thread(void *arg) {
    MdIpc *ipc = (MdIpc *)arg;
    while (!ipc->stop) {
        struct pollfd pfd = { .fd = ipc->listen_fd, .events = POLLIN };
        int pr = poll(&pfd, 1, 250);
        if (pr <= 0) continue;
        int cfd = accept4(ipc->listen_fd, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0) continue;
        uint64_t deadline = md_host_now_ns() + 2000000000ull;
        uint8_t hdr[4];
        if (read_all_timeout(cfd, hdr, 4, deadline)) {
            uint32_t body_len = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8)
                              | ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
            if (body_len <= IPC_MAX_MSG) {
                uint8_t *body = body_len > 0 ? malloc(body_len) : NULL;
                int ok = (body_len == 0) || (body && read_all_timeout(cfd, body, body_len, deadline));
                if (ok) {
                    pthread_mutex_lock(&ipc->mu);
                    MdHost *h = ipc->host;
                    pthread_mutex_unlock(&ipc->mu);
                    if (h) {
                        if (body_len == 0) {
                            host_push_text_event(h, MD_EV_IPC_PATH, "", 0);
                        } else {
                            size_t pos = 0;
                            while (pos + 4 <= body_len) {
                                uint32_t plen = (uint32_t)body[pos] | ((uint32_t)body[pos + 1] << 8)
                                              | ((uint32_t)body[pos + 2] << 16) | ((uint32_t)body[pos + 3] << 24);
                                pos += 4;
                                if (plen == 0 || pos + plen > body_len) break;
                                host_push_text_event(h, MD_EV_IPC_PATH, (const char *)(body + pos), plen);
                                pos += plen;
                            }
                        }
                    }
                }
                free(body);
            }
        }
        close(cfd);
    }
    return NULL;
}

uint64_t md_host_ipc_bind(const uint8_t *dir, size_t dir_len) {
    if (!dir || dir_len == 0 || dir_len >= PATH_MAX - 64) return 0;
    char d[PATH_MAX];
    memcpy(d, dir, dir_len);
    d[dir_len] = '\0';
    if (!check_private_dir(d)) return 0;

    char lock_path[PATH_MAX];
    char sock_path[PATH_MAX];
    snprintf(lock_path, sizeof(lock_path), "%s/%s", d, IPC_LOCK_NAME);
    snprintf(sock_path, sizeof(sock_path), "%s/%s", d, IPC_SOCK_NAME);

    int lfd = open(lock_path, O_CREAT | O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (lfd < 0) return 0;
    struct stat lst;
    if (fstat(lfd, &lst) != 0 || !S_ISREG(lst.st_mode) || lst.st_uid != getuid()) {
        close(lfd);
        return 0;
    }
    fchmod(lfd, 0600);
    if (flock(lfd, LOCK_EX) != 0) {
        close(lfd);
        return 0;
    }

    // Re-check if another instance just became server
    int probe = connect_unix_sock(sock_path);
    if (probe >= 0) {
        close(probe);
        flock(lfd, LOCK_UN);
        close(lfd);
        return 0;
    }

    unlink(sock_path);
    int sfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sfd < 0) {
        flock(lfd, LOCK_UN);
        close(lfd);
        return 0;
    }
    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    if (strlen(sock_path) >= sizeof(addr.sun_path)) {
        close(sfd);
        flock(lfd, LOCK_UN);
        close(lfd);
        return 0;
    }
    strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);
    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(sfd, 16) != 0) {
        close(sfd);
        flock(lfd, LOCK_UN);
        close(lfd);
        return 0;
    }
    chmod(sock_path, 0600);
    struct stat sst = {0};
    lstat(sock_path, &sst);
    flock(lfd, LOCK_UN);

    MdIpc *ipc = calloc(1, sizeof(MdIpc));
    if (!ipc) {
        close(sfd);
        close(lfd);
        return 0;
    }
    ipc->listen_fd = sfd;
    ipc->lock_fd = lfd;
    strncpy(ipc->sock_path, sock_path, sizeof(ipc->sock_path) - 1);
    strncpy(ipc->lock_path, lock_path, sizeof(ipc->lock_path) - 1);
    ipc->sock_dev = sst.st_dev;
    ipc->sock_ino = sst.st_ino;
    pthread_mutex_init(&ipc->mu, NULL);
    pthread_create(&ipc->thread, NULL, ipc_listener_thread, ipc);
    return (uint64_t)(uintptr_t)ipc;
}

void md_host_ipc_attach(uint64_t h_raw, uint64_t ipc_raw) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    MdIpc *ipc = (MdIpc *)(uintptr_t)ipc_raw;
    if (!h || !ipc) return;
    pthread_mutex_lock(&ipc->mu);
    ipc->host = h;
    pthread_mutex_unlock(&ipc->mu);
    h->ipc = ipc;
}

void md_host_ipc_close(uint64_t ipc_raw) {
    MdIpc *ipc = (MdIpc *)(uintptr_t)ipc_raw;
    if (!ipc) return;
    ipc->stop = 1;
    shutdown(ipc->listen_fd, SHUT_RDWR);
    pthread_join(ipc->thread, NULL);
    close(ipc->listen_fd);
    if (flock(ipc->lock_fd, LOCK_EX | LOCK_NB) == 0) {
        struct stat st;
        if (lstat(ipc->sock_path, &st) == 0 && st.st_dev == ipc->sock_dev && st.st_ino == ipc->sock_ino) {
            unlink(ipc->sock_path);
        }
        flock(ipc->lock_fd, LOCK_UN);
    }
    close(ipc->lock_fd);
    pthread_mutex_destroy(&ipc->mu);
    free(ipc);
}

// ============================================================================
// System Dark/Light Theme (non-blocking at startup; D-Bus checked lazily)
// ============================================================================

// GIO delivers callbacks on the main thread. Keep the fallback until the
// portal replies, so an unavailable desktop service never delays startup.
static int portal_dark = -1;
static bool portal_started;
static bool portal_changed;

static void read_color(GVariant *v) {
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_VARIANT)) {
        GVariant *inner = g_variant_get_variant(v);
        read_color(inner);
        g_variant_unref(inner);
    } else if (g_variant_is_of_type(v, G_VARIANT_TYPE_UINT32)) {
        unsigned value = g_variant_get_uint32(v);
        portal_dark = value == 1 ? 1 : value == 2 ? 0 : -1;
    }
}

static void color_reply(GObject *obj, GAsyncResult *result, gpointer data) {
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(obj), result, NULL);
    if (!reply) return;
    if (!portal_changed) {
        GVariant *v = g_variant_get_child_value(reply, 0);
        read_color(v);
        g_variant_unref(v);
    }
    g_variant_unref(reply);
}

static void color_changed(GDBusConnection *bus, const char *sender, const char *path,
                          const char *interface, const char *name, GVariant *args, gpointer data) {
    if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(ssv)"))) return;
    const char *group, *key;
    GVariant *v;
    g_variant_get(args, "(&s&sv)", &group, &key, &v);
    if (!strcmp(group, "org.freedesktop.appearance") && !strcmp(key, "color-scheme")) {
        portal_changed = true;
        read_color(v);
    }
    g_variant_unref(v);
}

static void color_bus(GObject *obj, GAsyncResult *result, gpointer data) {
    GDBusConnection *bus = g_bus_get_finish(result, NULL);
    if (!bus) return;
    const char *service = "org.freedesktop.portal.Desktop";
    const char *path = "/org/freedesktop/portal/desktop";
    const char *iface = "org.freedesktop.portal.Settings";
    g_dbus_connection_signal_subscribe(bus, service, iface, "SettingChanged", path,
        "org.freedesktop.appearance", G_DBUS_SIGNAL_FLAGS_NONE, color_changed, NULL, NULL);
    g_dbus_connection_call(bus, service, path, iface, "Read",
        g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, color_reply, NULL);
    // Hold the bus for the process lifetime to retain the signal subscription.
}

uint64_t md_host_system_dark(void) {
    if (!portal_started && !getenv("MDVIEW_HEADLESS")) {
        portal_started = true;
        g_bus_get(G_BUS_TYPE_SESSION, NULL, color_bus, NULL);
    }
    if (portal_started) g_main_context_iteration(NULL, FALSE);
    if (portal_dark >= 0) return portal_dark;
    const char *gtk_theme = getenv("GTK_THEME");
    if (gtk_theme && strcasestr(gtk_theme, "light")) return 0u;
    if (gtk_theme && strcasestr(gtk_theme, "dark")) return 1u;
    const char *color_scheme = getenv("MDVIEW_THEME");
    if (color_scheme && strcasestr(color_scheme, "light")) return 0u;
    if (color_scheme && strcasestr(color_scheme, "dark")) return 1u;
    return 1u;
}

void md_host_open_url(const uint8_t *url, size_t url_len) {
    if (!url || url_len == 0 || url_len >= 4096) return;
    char buf[4096];
    memcpy(buf, url, url_len);
    buf[url_len] = '\0';
    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, 0);
            dup2(devnull, 1);
            dup2(devnull, 2);
            close(devnull);
        }
        execlp("xdg-open", "xdg-open", buf, (char *)NULL);
        _exit(127);
    }
}

// ============================================================================
// Async Native File Open/Save Dialogs (lazy libdbus-1 via dlopen, zero startup cost)
// ============================================================================

typedef struct {
    MdHost *host;
    int     is_save;
    char    start_dir[PATH_MAX];
    char    default_name[256];
} DialogReq;

static void uri_to_path(const char *uri, char *out, size_t cap) {
    const char *p = uri;
    if (strncmp(p, "file://", 7) == 0) p += 7;
    size_t w = 0;
    while (*p && w + 1 < cap) {
        if (*p == '%' && p[1] && p[2]) {
            char hex[3] = { p[1], p[2], 0 };
            char *end = NULL;
            unsigned long v = strtoul(hex, &end, 16);
            if (end == hex + 2) {
                out[w++] = (char)v;
                p += 3;
                continue;
            }
        }
        out[w++] = *p++;
    }
    out[w] = '\0';
}

typedef struct {
    int loaded;
    void *h_gio;
    void *h_glib;
    GDBusConnection* (*bus_get_sync)(GBusType, GCancellable*, GError**);
    const gchar*     (*dbus_unique_name)(GDBusConnection*);
    guint            (*dbus_sub)(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, const gchar*, GDBusSignalFlags, GDBusSignalCallback, gpointer, GDestroyNotify);
    void             (*dbus_unsub)(GDBusConnection*, guint);
    GVariant*        (*dbus_call_sync)(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant*, const GVariantType*, GDBusCallFlags, gint, GCancellable*, GError**);
    GMainContext*    (*ctx_new)(void);
    void             (*ctx_push)(GMainContext*);
    void             (*ctx_pop)(GMainContext*);
    void             (*ctx_unref)(GMainContext*);
    GMainLoop*       (*loop_new)(GMainContext*, gboolean);
    void             (*loop_run)(GMainLoop*);
    void             (*loop_quit)(GMainLoop*);
    void             (*loop_unref)(GMainLoop*);
    GVariantType*    (*vt_new)(const gchar*);
    void             (*vt_free)(GVariantType*);
    GVariantBuilder* (*vb_new)(const GVariantType*);
    void             (*vb_add)(GVariantBuilder*, const gchar*, ...);
    GVariant*        (*vb_end)(GVariantBuilder*);
    void             (*vb_unref)(GVariantBuilder*);
    GVariant*        (*v_new)(const gchar*, ...);
    GVariant*        (*v_new_str)(const gchar*);
    GVariant*        (*v_new_bool)(gboolean);
    GVariant*        (*v_new_fixed_arr)(const GVariantType*, gconstpointer, gsize, gsize);
    void             (*v_get)(GVariant*, const gchar*, ...);
    GVariant*        (*v_lookup_val)(GVariant*, const gchar*, const GVariantType*);
    const gchar**    (*v_get_strv)(GVariant*, gsize*);
    void             (*v_unref)(GVariant*);
    void             (*free_fn)(gpointer);
    void             (*err_free)(GError*);
} PortalApi;

static PortalApi P = {0};
static pthread_mutex_t P_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t P_token_seq = 1;

static int load_portal_api(void) {
    pthread_mutex_lock(&P_mu);
    if (P.loaded) { pthread_mutex_unlock(&P_mu); return 1; }
    P.h_gio  = dlopen("libgio-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
    P.h_glib = dlopen("libglib-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!P.h_gio || !P.h_glib) { pthread_mutex_unlock(&P_mu); return 0; }
    #define PLD(h, f, sym) P.f = dlsym(h, sym); if (!P.f) { pthread_mutex_unlock(&P_mu); return 0; }
    PLD(P.h_gio,  bus_get_sync,     "g_bus_get_sync");
    PLD(P.h_gio,  dbus_unique_name, "g_dbus_connection_get_unique_name");
    PLD(P.h_gio,  dbus_sub,         "g_dbus_connection_signal_subscribe");
    PLD(P.h_gio,  dbus_unsub,       "g_dbus_connection_signal_unsubscribe");
    PLD(P.h_gio,  dbus_call_sync,   "g_dbus_connection_call_sync");
    PLD(P.h_glib, ctx_new,          "g_main_context_new");
    PLD(P.h_glib, ctx_push,         "g_main_context_push_thread_default");
    PLD(P.h_glib, ctx_pop,          "g_main_context_pop_thread_default");
    PLD(P.h_glib, ctx_unref,        "g_main_context_unref");
    PLD(P.h_glib, loop_new,         "g_main_loop_new");
    PLD(P.h_glib, loop_run,         "g_main_loop_run");
    PLD(P.h_glib, loop_quit,        "g_main_loop_quit");
    PLD(P.h_glib, loop_unref,       "g_main_loop_unref");
    PLD(P.h_glib, vt_new,           "g_variant_type_new");
    PLD(P.h_glib, vt_free,          "g_variant_type_free");
    PLD(P.h_glib, vb_new,           "g_variant_builder_new");
    PLD(P.h_glib, vb_add,           "g_variant_builder_add");
    PLD(P.h_glib, vb_end,           "g_variant_builder_end");
    PLD(P.h_glib, vb_unref,         "g_variant_builder_unref");
    PLD(P.h_glib, v_new,            "g_variant_new");
    PLD(P.h_glib, v_new_str,        "g_variant_new_string");
    PLD(P.h_glib, v_new_bool,       "g_variant_new_boolean");
    PLD(P.h_glib, v_new_fixed_arr,  "g_variant_new_fixed_array");
    PLD(P.h_glib, v_get,            "g_variant_get");
    PLD(P.h_glib, v_lookup_val,     "g_variant_lookup_value");
    PLD(P.h_glib, v_get_strv,       "g_variant_get_strv");
    PLD(P.h_glib, v_unref,          "g_variant_unref");
    PLD(P.h_glib, free_fn,          "g_free");
    PLD(P.h_glib, err_free,         "g_error_free");
    #undef PLD
    P.loaded = 1;
    pthread_mutex_unlock(&P_mu);
    return 1;
}

typedef struct {
    DialogReq *req;
    GMainLoop *loop;
    int        got_response;
} PortalRespCtx;

static void portal_on_response(
    GDBusConnection *conn, const gchar *sender, const gchar *obj_path,
    const gchar *iface, const gchar *sig, GVariant *params, gpointer user_data)
{
    (void)conn; (void)sender; (void)obj_path; (void)iface; (void)sig;
    PortalRespCtx *pctx = (PortalRespCtx *)user_data;
    pctx->got_response = 1;
    guint32 resp_code = 1;
    GVariant *results = NULL;
    P.v_get(params, "(u@a{sv})", &resp_code, &results);
    if (resp_code == 0 && results) {
        GVariantType *as_ty = P.vt_new("as");
        GVariant *uris_v = P.v_lookup_val(results, "uris", as_ty);
        P.vt_free(as_ty);
        if (uris_v) {
            gsize n = 0;
            const gchar **uris = P.v_get_strv(uris_v, &n);
            for (gsize i = 0; i < n; i++) {
                if (uris[i] && uris[i][0]) {
                    char path[PATH_MAX];
                    uri_to_path(uris[i], path, sizeof(path));
                    if (path[0]) {
                        host_push_text_event(pctx->req->host,
                            pctx->req->is_save ? MD_EV_DIALOG_SAVE : MD_EV_DIALOG_OPEN,
                            path, strlen(path));
                    }
                }
            }
            P.free_fn(uris);
            P.v_unref(uris_v);
        }
    }
    if (results) P.v_unref(results);
    P.loop_quit(pctx->loop);
}

static int run_xdg_portal_dialog(DialogReq *req) {
    if (!load_portal_api()) return 0;
    GMainContext *ctx = P.ctx_new();
    P.ctx_push(ctx);

    GError *err = NULL;
    GDBusConnection *bus = P.bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (!bus) {
        if (err) P.err_free(err);
        P.ctx_pop(ctx);
        P.ctx_unref(ctx);
        return 0;
    }

    const gchar *uname = P.dbus_unique_name(bus);
    char sender_clean[128] = {0};
    if (uname) {
        const char *p = uname[0] == ':' ? uname + 1 : uname;
        size_t w = 0;
        while (*p && w + 1 < sizeof(sender_clean)) {
            sender_clean[w++] = (*p == '.') ? '_' : *p;
            p++;
        }
    }
    pthread_mutex_lock(&P_mu);
    uint64_t seq = P_token_seq++;
    pthread_mutex_unlock(&P_mu);
    char token[64];
    snprintf(token, sizeof(token), "mdeditor_%d_%llu", (int)getpid(), (unsigned long long)seq);
    char req_path[256];
    snprintf(req_path, sizeof(req_path), "/org/freedesktop/portal/desktop/request/%s/%s", sender_clean, token);

    GMainLoop *loop = P.loop_new(ctx, FALSE);
    PortalRespCtx pctx = { .req = req, .loop = loop, .got_response = 0 };
    guint sub_id = P.dbus_sub(
        bus,
        "org.freedesktop.portal.Desktop",
        "org.freedesktop.portal.Request",
        "Response",
        req_path,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        portal_on_response,
        &pctx,
        NULL
    );

    GVariantType *asv_ty = P.vt_new("a{sv}");
    GVariantBuilder *opts = P.vb_new(asv_ty);
    P.vt_free(asv_ty);
    P.vb_add(opts, "{sv}", "handle_token", P.v_new_str(token));
    if (req->is_save) {
        const char *name = req->default_name[0] ? req->default_name : "untitled.md";
        P.vb_add(opts, "{sv}", "current_name", P.v_new_str(name));
    } else {
        P.vb_add(opts, "{sv}", "multiple", P.v_new_bool(TRUE));
    }
    if (req->start_dir[0]) {
        char abs_dir[PATH_MAX];
        const char *d = realpath(req->start_dir, abs_dir) ? abs_dir : req->start_dir;
        GVariantType *y_ty = P.vt_new("y");
        GVariant *folder_v = P.v_new_fixed_arr(y_ty, d, strlen(d) + 1, 1);
        P.vt_free(y_ty);
        P.vb_add(opts, "{sv}", "current_folder", folder_v);
    }

    GVariant *args = P.v_new("(ss@a{sv})",
        "",
        req->is_save ? "Save Markdown File" : "Open Markdown File",
        P.vb_end(opts));
    P.vb_unref(opts);

    GVariant *ret = P.dbus_call_sync(
        bus,
        "org.freedesktop.portal.Desktop",
        "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.FileChooser",
        req->is_save ? "SaveFile" : "OpenFile",
        args,
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        5000,
        NULL,
        &err
    );
    int ok = 0;
    if (ret) {
        ok = 1;
        // Re-subscribe if portal returned a different handle path
        const gchar *actual_path = NULL;
        P.v_get(ret, "(&o)", &actual_path);
        if (actual_path && strcmp(actual_path, req_path) != 0) {
            P.dbus_unsub(bus, sub_id);
            sub_id = P.dbus_sub(
                bus, "org.freedesktop.portal.Desktop", "org.freedesktop.portal.Request",
                "Response", actual_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                portal_on_response, &pctx, NULL);
        }
        P.v_unref(ret);
        P.loop_run(loop);
    } else if (err) {
        P.err_free(err);
    }

    P.dbus_unsub(bus, sub_id);
    P.loop_unref(loop);
    if (G.g_unref) G.g_unref(bus);
    P.ctx_pop(ctx);
    P.ctx_unref(ctx);
    return ok;
}

static void *dialog_thread(void *arg) {
    DialogReq *req = (DialogReq *)arg;
    // 1. Native XDG Desktop Portal (same as mdeditor-rs / ashpd; works on GNOME, KDE, Hyprland, Sway, Niri!)
    if (run_xdg_portal_dialog(req)) {
        free(req);
        return NULL;
    }
    // 2. Fallback to zenity / kdialog when xdg-desktop-portal is unavailable
    char cmd[PATH_MAX + 512];
    if (req->is_save) {
        snprintf(cmd, sizeof(cmd),
            "if command -v zenity >/dev/null 2>&1; then zenity --file-selection --save --filename='%s/%s' 2>/dev/null; "
            "elif command -v kdialog >/dev/null 2>&1; then kdialog --getsavefilename '%s/%s' 2>/dev/null; fi",
            req->start_dir[0] ? req->start_dir : ".", req->default_name[0] ? req->default_name : "untitled.md",
            req->start_dir[0] ? req->start_dir : ".", req->default_name[0] ? req->default_name : "untitled.md");
    } else {
        snprintf(cmd, sizeof(cmd),
            "if command -v zenity >/dev/null 2>&1; then zenity --file-selection --multiple --separator='\n' --filename='%s/' 2>/dev/null; "
            "elif command -v kdialog >/dev/null 2>&1; then kdialog --getopenfilename --multiple --separate-output '%s/' 2>/dev/null; fi",
            req->start_dir[0] ? req->start_dir : ".",
            req->start_dir[0] ? req->start_dir : ".");
    }
    FILE *fp = popen(cmd, "r");
    if (fp) {
        char line[PATH_MAX];
        while (fgets(line, sizeof(line), fp)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
            if (len > 0) {
                host_push_text_event(req->host, req->is_save ? MD_EV_DIALOG_SAVE : MD_EV_DIALOG_OPEN, line, len);
            }
        }
        pclose(fp);
    }
    free(req);
    return NULL;
}

void md_host_dialog_open(uint64_t h_raw, const uint8_t *start_dir, size_t dir_len) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || h->headless) return;
    DialogReq *req = calloc(1, sizeof(DialogReq));
    if (!req) return;
    req->host = h;
    req->is_save = 0;
    if (start_dir && dir_len > 0 && dir_len < sizeof(req->start_dir)) {
        memcpy(req->start_dir, start_dir, dir_len);
    }
    pthread_t th;
    if (pthread_create(&th, NULL, dialog_thread, req) == 0) pthread_detach(th);
    else free(req);
}

void md_host_dialog_save(uint64_t h_raw, const uint8_t *start_dir, size_t dir_len, const uint8_t *default_name, size_t name_len) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || h->headless) return;
    DialogReq *req = calloc(1, sizeof(DialogReq));
    if (!req) return;
    req->host = h;
    req->is_save = 1;
    if (start_dir && dir_len > 0 && dir_len < sizeof(req->start_dir)) {
        memcpy(req->start_dir, start_dir, dir_len);
    }
    if (default_name && name_len > 0 && name_len < sizeof(req->default_name)) {
        memcpy(req->default_name, default_name, name_len);
    }
    pthread_t th;
    if (pthread_create(&th, NULL, dialog_thread, req) == 0) pthread_detach(th);
    else free(req);
}

// ============================================================================
// Async Background Remote Image Fetch (non-blocking first frame!)
// ============================================================================

typedef struct {
    MdHost *host;
    int     slot;
    char   *url;
} FetchReq;

static pthread_mutex_t g_fetch_life_mu = PTHREAD_MUTEX_INITIALIZER;
static MdHost *g_live_host = NULL;

typedef struct { uint8_t *bytes; size_t len, cap; } Download;
#define IMAGE_LIMIT (64u * 1024u * 1024u)

static size_t receive_image(char *data, size_t size, size_t count, void *opaque) {
    Download *d = opaque;
    if (!size || count > (IMAGE_LIMIT - d->len) / size) return 0;
    size_t n = size * count;
    if (d->len + n > d->cap) {
        size_t cap = d->cap ? d->cap : 16384;
        while (cap < d->len + n) cap *= 2;
        uint8_t *bytes = realloc(d->bytes, cap);
        if (!bytes) return 0;
        d->bytes = bytes;
        d->cap = cap;
    }
    memcpy(d->bytes + d->len, data, n);
    d->len += n;
    return n;
}

// Preserve animated and vector assets for their format-specific decoders.
static GdkPixbuf *decode_download(const uint8_t *data, size_t len) {
    if (len < 8) return NULL;
    const char *type = !memcmp(data, "\x89PNG\r\n\032\n", 8) ? "png" :
                       data[0] == 255 && data[1] == 216 ? "jpeg" : NULL;
    if (!type) return NULL;
    GdkPixbufLoader *loader = gdk_pixbuf_loader_new_with_type(type, NULL);
    if (!loader) return NULL;
    gboolean valid = gdk_pixbuf_loader_write(loader, data, len, NULL);
    gboolean closed = gdk_pixbuf_loader_close(loader, NULL);
    GdkPixbuf *pix = valid && closed ? gdk_pixbuf_loader_get_pixbuf(loader) : NULL;
    GdkPixbuf *rgba = NULL;
    if (pix && (uint64_t)gdk_pixbuf_get_width(pix)*gdk_pixbuf_get_height(pix) <= IMAGE_LIMIT / 4)
        rgba = gdk_pixbuf_add_alpha(pix, FALSE, 0, 0, 0);
    g_object_unref(loader);
    return rgba;
}

static void *fetch_url_thread(void *arg) {
    FetchReq *req = arg;
    Download d = {0};
    CURL *client = curl_easy_init();
    int ok = 0;
    if (client) {
        curl_easy_setopt(client, CURLOPT_URL, req->url);
        curl_easy_setopt(client, CURLOPT_PROTOCOLS_STR, "http,https");
        curl_easy_setopt(client, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
        curl_easy_setopt(client, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(client, CURLOPT_MAXREDIRS, 10L);
        curl_easy_setopt(client, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(client, CURLOPT_TIMEOUT, 60L);
        curl_easy_setopt(client, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(client, CURLOPT_WRITEFUNCTION, receive_image);
        curl_easy_setopt(client, CURLOPT_WRITEDATA, &d);
        ok = curl_easy_perform(client) == CURLE_OK && d.len;
        curl_easy_cleanup(client);
    }
    uint8_t *buf = d.bytes;
    size_t len = d.len;
    GdkPixbuf *decoded = ok ? decode_download(buf, len) : NULL;

    pthread_mutex_lock(&g_fetch_life_mu);
    MdHost *h = (req->host == g_live_host) ? req->host : NULL;
    if (h) {
        pthread_mutex_lock(&h->fetch_mu);
        if (req->slot >= 0 && req->slot < MAX_HOST_FETCHES && h->fetches[req->slot].state == 1) {
            if (ok) {
                h->fetches[req->slot].decoded = decoded;
                decoded = NULL;
                h->fetches[req->slot].data = buf;
                h->fetches[req->slot].len = len;
                h->fetches[req->slot].state = 2;
                buf = NULL;
            } else {
                h->fetches[req->slot].state = 3;
            }
        }
        pthread_mutex_unlock(&h->fetch_mu);
        MdEvent ev = { .kind = MD_EV_REDRAW };
        host_push_event(h, ev);
    }
    pthread_mutex_unlock(&g_fetch_life_mu);
    if (decoded) g_object_unref(decoded);
    free(buf);
    free(req->url);
    free(req);
    return NULL;
}

uint64_t md_host_fetch_url_async(uint64_t h_raw, const uint8_t *url, size_t url_len) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !url || url_len == 0 || url_len > 4096) return 0u;
    if (h->headless) return 0u; // Never fetch remote content in headless/trace mode!
    char *u = malloc(url_len + 1);
    if (!u) return 0u;
    memcpy(u, url, url_len);
    u[url_len] = '\0';

    pthread_mutex_lock(&h->fetch_mu);
    int slot = -1;
    for (int i = 0; i < MAX_HOST_FETCHES; i++) {
        if (h->fetches[i].url && strcmp(h->fetches[i].url, u) == 0) {
            pthread_mutex_unlock(&h->fetch_mu);
            free(u);
            return 1u;
        }
        if (slot < 0 && h->fetches[i].state == 0) slot = i;
    }
    if (slot < 0) {
        pthread_mutex_unlock(&h->fetch_mu);
        free(u);
        return 0u;
    }
    h->fetches[slot].url = strdup(u);
    if (!h->fetches[slot].url) {
        pthread_mutex_unlock(&h->fetch_mu);
        free(u);
        return 0;
    }
    h->fetches[slot].data = NULL;
    h->fetches[slot].len = 0;
    h->fetches[slot].state = 1;
    pthread_mutex_unlock(&h->fetch_mu);

    FetchReq *req = malloc(sizeof(FetchReq));
    if (!req) goto launch_failed;
    req->host = h;
    req->slot = slot;
    req->url = u;
    pthread_t th;
    if (pthread_create(&th, NULL, fetch_url_thread, req) == 0) {
        pthread_detach(th);
        return 1u;
    }
launch_failed:
    pthread_mutex_lock(&h->fetch_mu);
    free(h->fetches[slot].url);
    h->fetches[slot] = (MdFetchSlot){0};
    pthread_mutex_unlock(&h->fetch_mu);
    free(u);
    free(req);
    return 0u;
}

// For an already decoded download, take ownership on the UI thread.
// Width and height are returned in the high and low halves respectively.
uint64_t md_host_take_download(uint64_t raw, const uint8_t *url, size_t len, uint64_t id) {
    MdHost *h = (MdHost *)(uintptr_t)raw;
    if (!h || !url || !len) return 0;
    GdkPixbuf *pix = NULL;
    pthread_mutex_lock(&h->fetch_mu);
    for (int i = 0; i < MAX_HOST_FETCHES; i++) {
        MdFetchSlot *slot = &h->fetches[i];
        if (!slot->decoded || strlen(slot->url) != len || memcmp(slot->url, url, len)) continue;
        pix = slot->decoded;
        free(slot->url);
        free(slot->data);
        *slot = (MdFetchSlot){0};
        break;
    }
    pthread_mutex_unlock(&h->fetch_mu);
    if (!pix) return 0;
    uint64_t w = gdk_pixbuf_get_width(pix), hp = gdk_pixbuf_get_height(pix);
    uint64_t ok = md_host_image_upload(raw, id, gdk_pixbuf_get_pixels(pix), w*hp*4, w, hp);
    g_object_unref(pix);
    return ok ? (w << 32) | hp : 1;
}

// Returns: 0 = pending/unknown, 1 = failed, >= 2 => (bytes_copied + 2)
uint64_t md_host_fetch_poll(uint64_t h_raw, const uint8_t *url, size_t url_len, uint8_t *dst, size_t dst_cap) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !url || url_len == 0 || url_len > 4096) return 1u;
    char u[4097];
    memcpy(u, url, url_len);
    u[url_len] = '\0';

    pthread_mutex_lock(&h->fetch_mu);
    for (int i = 0; i < MAX_HOST_FETCHES; i++) {
        if (h->fetches[i].url && strcmp(h->fetches[i].url, u) == 0) {
            int st = h->fetches[i].state;
            if (st == 1) { pthread_mutex_unlock(&h->fetch_mu); return 0u; }
            if (st == 3) {
                free(h->fetches[i].url);
                h->fetches[i] = (MdFetchSlot){0};
                pthread_mutex_unlock(&h->fetch_mu);
                return 1u;
            }
            if (st == 2) {
                size_t n = h->fetches[i].len;
                if (!dst_cap) {
                    pthread_mutex_unlock(&h->fetch_mu);
                    return n + 2u;
                }
                if (n <= dst_cap && dst) {
                    memcpy(dst, h->fetches[i].data, n);
                    free(h->fetches[i].data);
                    h->fetches[i].data = NULL;
                    h->fetches[i].len = 0;
                    free(h->fetches[i].url);
                    h->fetches[i] = (MdFetchSlot){0};
                    pthread_mutex_unlock(&h->fetch_mu);
                    return (uint64_t)n + 2u;
                }
                pthread_mutex_unlock(&h->fetch_mu);
                return 1u;
            }
        }
    }
    pthread_mutex_unlock(&h->fetch_mu);
    return 0u;
}

// ============================================================================
// Wayland SHM Buffer Management
// ============================================================================

static void wl_buf_release(void *data, struct wl_buffer *buf) {
    MdHost *h = (MdHost *)data;
    for (int i = 0; i < SHM_SLOTS; i++) {
        if (h->shm_buf[i] == buf) h->shm_busy[i] = 0;
    }
}

static const struct wl_buffer_listener wl_buf_listener = {
    .release = wl_buf_release,
};

static void wl_frame_done(void *data, struct wl_callback *cb, uint32_t time) {
    (void)time;
    MdHost *h = (MdHost *)data;
    if (h->frame_cb == cb) h->frame_cb = NULL;
    wl_callback_destroy(cb);
    h->frame_pending = 0;
    if (h->frame_dirty) {
        h->frame_dirty = 0;
        MdEvent ev = { .kind = MD_EV_REDRAW };
        host_push_event(h, ev);
    }
}

static const struct wl_callback_listener wl_frame_listener = {
    .done = wl_frame_done,
};

static int ensure_shm_slot(MdHost *h, int slot, uint64_t pw, uint64_t ph) {
    if (h->shm_buf[slot] && h->shm_w[slot] == pw && h->shm_h[slot] == ph) {
        return 1;
    }
    if (h->shm_buf[slot]) {
        wl_buffer_destroy(h->shm_buf[slot]);
        h->shm_buf[slot] = NULL;
    }
    if (h->shm_data[slot]) {
        munmap(h->shm_data[slot], h->shm_size[slot]);
        h->shm_data[slot] = NULL;
        h->shm_size[slot] = 0;
    }
    uint64_t stride = pw * 4u;
    size_t sz = (size_t)(stride * ph);
    if (sz == 0) return 0;
    int fd = memfd_create("mdeditor-shm", MFD_CLOEXEC);
    if (fd < 0) return 0;
    if (ftruncate(fd, (off_t)sz) != 0) {
        close(fd);
        return 0;
    }
    uint8_t *ptr = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        close(fd);
        return 0;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(h->wl_shm, fd, (int32_t)sz);
    struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, (int32_t)pw, (int32_t)ph, (int32_t)stride, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_buffer_add_listener(buf, &wl_buf_listener, h);
    h->shm_buf[slot] = buf;
    h->shm_data[slot] = ptr;
    h->shm_size[slot] = sz;
    h->shm_w[slot] = pw;
    h->shm_h[slot] = ph;
    h->shm_busy[slot] = 0;
    return 1;
}

// ============================================================================
// Wayland Input, Clipboard, Primary Selection, DnD
// ============================================================================

static void update_xkb_mods(MdHost *h) {
    if (!h->xkb_st) return;
    uint64_t m = 0;
    if (xkb_state_mod_name_is_active(h->xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0) m |= MD_MOD_SHIFT;
    if (xkb_state_mod_name_is_active(h->xkb_st, XKB_MOD_NAME_CTRL,  XKB_STATE_MODS_EFFECTIVE) > 0) m |= MD_MOD_CTRL;
    if (xkb_state_mod_name_is_active(h->xkb_st, XKB_MOD_NAME_ALT,   XKB_STATE_MODS_EFFECTIVE) > 0) m |= MD_MOD_ALT;
    if (xkb_state_mod_name_is_active(h->xkb_st, XKB_MOD_NAME_LOGO,  XKB_STATE_MODS_EFFECTIVE) > 0) m |= MD_MOD_SUPER;
    h->mods = m;
}

static int is_modifier_keysym(xkb_keysym_t sym) {
    switch (sym) {
        case XKB_KEY_Shift_L: case XKB_KEY_Shift_R:
        case XKB_KEY_Control_L: case XKB_KEY_Control_R:
        case XKB_KEY_Alt_L: case XKB_KEY_Alt_R:
        case XKB_KEY_Meta_L: case XKB_KEY_Meta_R:
        case XKB_KEY_Super_L: case XKB_KEY_Super_R:
        case XKB_KEY_Hyper_L: case XKB_KEY_Hyper_R:
        case XKB_KEY_Caps_Lock: case XKB_KEY_Shift_Lock:
        case XKB_KEY_Num_Lock: case XKB_KEY_Scroll_Lock:
        case XKB_KEY_ISO_Level3_Shift: case XKB_KEY_ISO_Level5_Shift:
        case XKB_KEY_Mode_switch:
            return 1;
        default:
            return 0;
    }
}

static const char *underlying_dead_key(xkb_keysym_t sym) {
    switch (sym) {
        case XKB_KEY_dead_grave:      return "`";
        case XKB_KEY_dead_acute:      return "´";
        case XKB_KEY_dead_circumflex: return "^";
        case XKB_KEY_dead_tilde:      return "~";
        case XKB_KEY_dead_diaeresis:  return "¨";
        default: return NULL;
    }
}

static char guess_ascii_from_evdev(uint32_t evdev_code) {
    switch (evdev_code) {
        case KEY_Q: return 'q'; case KEY_W: return 'w'; case KEY_E: return 'e'; case KEY_R: return 'r';
        case KEY_T: return 't'; case KEY_Y: return 'y'; case KEY_U: return 'u'; case KEY_I: return 'i';
        case KEY_O: return 'o'; case KEY_P: return 'p'; case KEY_A: return 'a'; case KEY_S: return 's';
        case KEY_D: return 'd'; case KEY_F: return 'f'; case KEY_G: return 'g'; case KEY_H: return 'h';
        case KEY_J: return 'j'; case KEY_K: return 'k'; case KEY_L: return 'l'; case KEY_Z: return 'z';
        case KEY_X: return 'x'; case KEY_C: return 'c'; case KEY_V: return 'v'; case KEY_B: return 'b';
        case KEY_N: return 'n'; case KEY_M: return 'm';
        case KEY_0: return '0'; case KEY_1: return '1'; case KEY_2: return '2'; case KEY_3: return '3';
        case KEY_4: return '4'; case KEY_5: return '5'; case KEY_6: return '6'; case KEY_7: return '7';
        case KEY_8: return '8'; case KEY_9: return '9';
        case KEY_MINUS: return '-'; case KEY_EQUAL: return '='; case KEY_COMMA: return ',';
        case KEY_DOT: return '.'; case KEY_SLASH: return '/'; case KEY_LEFTBRACE: return '[';
        case KEY_RIGHTBRACE: return ']'; case KEY_SEMICOLON: return ';'; case KEY_APOSTROPHE: return '\'';
        case KEY_GRAVE: return '`'; case KEY_BACKSLASH: return '\\';
        default: return 0;
    }
}

static void keysym_to_name(xkb_keysym_t sym, uint32_t xkb_code, uint32_t utf32, char *out, size_t cap) {
    switch (sym) {
        case XKB_KEY_Escape:       snprintf(out, cap, "Escape"); return;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter:     snprintf(out, cap, "Return"); return;
        case XKB_KEY_BackSpace:    snprintf(out, cap, "Backspace"); return;
        case XKB_KEY_Delete:
        case XKB_KEY_KP_Delete:    snprintf(out, cap, "Delete"); return;
        case XKB_KEY_Insert:
        case XKB_KEY_KP_Insert:    snprintf(out, cap, "Insert"); return;
        case XKB_KEY_Tab:
        case XKB_KEY_KP_Tab:
        case XKB_KEY_ISO_Left_Tab: snprintf(out, cap, "Tab"); return;
        case XKB_KEY_Left:
        case XKB_KEY_KP_Left:      snprintf(out, cap, "Left"); return;
        case XKB_KEY_Right:
        case XKB_KEY_KP_Right:     snprintf(out, cap, "Right"); return;
        case XKB_KEY_Up:
        case XKB_KEY_KP_Up:        snprintf(out, cap, "Up"); return;
        case XKB_KEY_Down:
        case XKB_KEY_KP_Down:      snprintf(out, cap, "Down"); return;
        case XKB_KEY_Home:
        case XKB_KEY_KP_Home:      snprintf(out, cap, "Home"); return;
        case XKB_KEY_End:
        case XKB_KEY_KP_End:       snprintf(out, cap, "End"); return;
        case XKB_KEY_Page_Up:
        case XKB_KEY_KP_Page_Up:   snprintf(out, cap, "PageUp"); return;
        case XKB_KEY_Page_Down:
        case XKB_KEY_KP_Page_Down: snprintf(out, cap, "PageDown"); return;
        case XKB_KEY_space:
        case XKB_KEY_KP_Space:     snprintf(out, cap, "Space"); return;
        case XKB_KEY_plus:
        case XKB_KEY_KP_Add:       snprintf(out, cap, "+"); return;
        case XKB_KEY_equal:
        case XKB_KEY_KP_Equal:     snprintf(out, cap, "="); return;
        case XKB_KEY_minus:
        case XKB_KEY_KP_Subtract:  snprintf(out, cap, "-"); return;
        case XKB_KEY_asterisk:
        case XKB_KEY_KP_Multiply:  snprintf(out, cap, "*"); return;
        case XKB_KEY_slash:
        case XKB_KEY_KP_Divide:    snprintf(out, cap, "/"); return;
        case XKB_KEY_period:
        case XKB_KEY_KP_Decimal:   snprintf(out, cap, "."); return;
        case XKB_KEY_comma:        snprintf(out, cap, ","); return;
        default: break;
    }
    if (sym >= XKB_KEY_F1 && sym <= XKB_KEY_F24) {
        snprintf(out, cap, "F%u", (unsigned)(sym - XKB_KEY_F1 + 1));
        return;
    }
    if (sym >= XKB_KEY_KP_0 && sym <= XKB_KEY_KP_9) {
        out[0] = (char)('0' + (sym - XKB_KEY_KP_0));
        out[1] = '\0';
        return;
    }
    if (sym >= 'a' && sym <= 'z') { out[0] = (char)sym; out[1] = '\0'; return; }
    if (sym >= 'A' && sym <= 'Z') { out[0] = (char)(sym + 32); out[1] = '\0'; return; }
    if (sym >= '0' && sym <= '9') { out[0] = (char)sym; out[1] = '\0'; return; }
    if (sym >= 33 && sym < 127)   { out[0] = (char)sym; out[1] = '\0'; return; }
    // Control character recovery (GPUI platform.rs parity, excluding ctrl-0..9)
    if (utf32 >= 1 && utf32 <= 0x1f) {
        char c = (char)(utf32 + 0x40);
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        out[0] = c;
        out[1] = '\0';
        return;
    }
    // Non-Latin / dead-key fallback via evdev physical key (so Ctrl+S/O/E/C/V/Z work on any layout!)
    if (xkb_code >= 8) {
        char g = guess_ascii_from_evdev(xkb_code - 8u);
        if (g) { out[0] = g; out[1] = '\0'; return; }
    }
    xkb_keysym_get_name(sym, out, cap);
}

static void emit_xkb_key(MdHost *h, uint32_t xkb_code) {
    if (!h->xkb_st) return;
    xkb_keysym_t sym = xkb_state_key_get_one_sym(h->xkb_st, xkb_code);
    if (is_modifier_keysym(sym)) return;

    uint32_t utf32 = xkb_state_key_get_utf32(h->xkb_st, xkb_code);
    MdEvent ev = {0};
    ev.kind = MD_EV_KEY_DOWN;
    ev.mods = h->mods;
    keysym_to_name(sym, xkb_code, utf32, ev.key, sizeof(ev.key));

    // GPUI Keystroke::from_xkb parity (platform.rs:914-922):
    // Only keep SHIFT modifier for letters ('a'..'z') and named multi-char keys
    // (Tab, Return, Left, Right, Up, Down, Home, End, PageUp, PageDown, etc.).
    // Strip SHIFT for single-char digits & punctuation so Ctrl+Shift+= (US '+')
    // matches "ctrl-+" and Ctrl+Shift+0 (la-latin1 '=') matches "ctrl-="!
    if ((ev.mods & MD_MOD_SHIFT) && ev.key[0] != '\0' && ev.key[1] == '\0') {
        if (!(ev.key[0] >= 'a' && ev.key[0] <= 'z')) {
            ev.mods &= ~MD_MOD_SHIFT;
        }
    }

    // UTF-8 text (skip control chars when Ctrl/Alt/Super held; support XKB compose for dead keys!)
    if ((h->mods & (MD_MOD_CTRL | MD_MOD_ALT | MD_MOD_SUPER)) == 0) {
        char utf8[64] = {0};
        int n = 0;
        if (h->xkb_cmp_st) {
            xkb_compose_state_feed(h->xkb_cmp_st, sym);
            enum xkb_compose_status cst = xkb_compose_state_get_status(h->xkb_cmp_st);
            if (cst == XKB_COMPOSE_COMPOSING) {
                // Dead key pressed: wait for next key (do not emit yet)
                return;
            } else if (cst == XKB_COMPOSE_COMPOSED) {
                n = xkb_compose_state_get_utf8(h->xkb_cmp_st, utf8, sizeof(utf8));
                xkb_compose_state_reset(h->xkb_cmp_st);
            } else if (cst == XKB_COMPOSE_CANCELLED) {
                xkb_compose_state_reset(h->xkb_cmp_st);
                const char *dk = underlying_dead_key(sym);
                if (dk) {
                    strncpy(utf8, dk, sizeof(utf8) - 1);
                    n = (int)strlen(utf8);
                } else {
                    n = xkb_state_key_get_utf8(h->xkb_st, xkb_code, utf8, sizeof(utf8));
                }
            } else {
                n = xkb_state_key_get_utf8(h->xkb_st, xkb_code, utf8, sizeof(utf8));
            }
        } else {
            n = xkb_state_key_get_utf8(h->xkb_st, xkb_code, utf8, sizeof(utf8));
        }
        if (n > 0 && ((unsigned char)utf8[0] >= 0x20u && (unsigned char)utf8[0] != 0x7fu)) {
            ev.text = malloc((size_t)n + 1);
            if (ev.text) {
                memcpy(ev.text, utf8, (size_t)n);
                ev.text[n] = '\0';
                ev.text_len = (size_t)n;
            }
        }
    }
    host_push_event(h, ev);
}

// Keyboard listener
static void kbd_keymap(void *data, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t sz) {
    (void)k;
    MdHost *h = (MdHost *)data;
    if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        char *str = mmap(NULL, sz, PROT_READ, MAP_PRIVATE, fd, 0);
        if (str != MAP_FAILED) {
            struct xkb_keymap *km = xkb_keymap_new_from_string(h->xkb_ctx, str, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
            munmap(str, sz);
            if (km) {
                if (h->xkb_st) xkb_state_unref(h->xkb_st);
                if (h->xkb_map) xkb_keymap_unref(h->xkb_map);
                h->xkb_map = km;
                h->xkb_st = xkb_state_new(km);
            }
        }
    }
    close(fd);
}
static void kbd_enter(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s, struct wl_array *keys) {
    (void)k; (void)s; (void)keys;
    MdHost *h = (MdHost *)data;
    h->last_serial = serial;
    MdEvent ev = { .kind = MD_EV_FOCUS, .button = 1u };
    host_push_event(h, ev);
}
static void kbd_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s) {
    (void)k; (void)serial; (void)s;
    MdHost *h = (MdHost *)data;
    h->repeating = 0;
    MdEvent ev = { .kind = MD_EV_FOCUS, .button = 0u };
    host_push_event(h, ev);
}
static void kbd_key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    (void)k; (void)time;
    MdHost *h = (MdHost *)data;
    h->last_serial = serial;
    uint32_t xkb_code = key + 8u;
    if (state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        emit_xkb_key(h, xkb_code);
        if (h->xkb_map && xkb_keymap_key_repeats(h->xkb_map, xkb_code) && h->repeat_rate > 0) {
            h->repeat_keycode = xkb_code;
            h->repeat_next_ns = md_host_now_ns() + (uint64_t)h->repeat_delay * 1000000ull;
            h->repeating = 1;
        }
    } else {
        if (h->repeating && h->repeat_keycode == xkb_code) h->repeating = 0;
    }
}
static void kbd_modifiers(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t dep, uint32_t lat, uint32_t loc, uint32_t grp) {
    (void)k; (void)serial;
    MdHost *h = (MdHost *)data;
    if (h->xkb_st) {
        xkb_state_update_mask(h->xkb_st, dep, lat, loc, 0, 0, grp);
        update_xkb_mods(h);
    }
}
static void kbd_repeat_info(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay) {
    (void)k;
    MdHost *h = (MdHost *)data;
    h->repeat_rate = rate > 0 ? rate : 25;
    h->repeat_delay = delay > 0 ? delay : 400;
}
static const struct wl_keyboard_listener kbd_listener = {
    .keymap = kbd_keymap,
    .enter = kbd_enter,
    .leave = kbd_leave,
    .key = kbd_key,
    .modifiers = kbd_modifiers,
    .repeat_info = kbd_repeat_info,
};

// Pointer listener (lazy cursor theme load — never slows down cold start!)
static void apply_wayland_cursor(MdHost *h, uint32_t serial) {
    if (!h->wl_ptr || !h->wl_shm || !h->wl_comp) return;
    if (!h->wl_cur_theme) {
        h->wl_cur_theme = wl_cursor_theme_load(NULL, 24, h->wl_shm);
        h->wl_cur_surf = wl_compositor_create_surface(h->wl_comp);
    }
    if (!h->wl_cur_theme || !h->wl_cur_surf) return;
    const char *name = "left_ptr";
    switch (h->cur_cursor) {
        case MD_CUR_TEXT:     name = "xterm"; break;
        case MD_CUR_POINTER:  name = "hand2"; break;
        case MD_CUR_GRAB:     name = "grab"; break;
        case MD_CUR_GRABBING: name = "grabbing"; break;
        default:              name = "left_ptr"; break;
    }
    struct wl_cursor *cur = wl_cursor_theme_get_cursor(h->wl_cur_theme, name);
    if (!cur && h->cur_cursor == MD_CUR_TEXT) cur = wl_cursor_theme_get_cursor(h->wl_cur_theme, "text");
    if (!cur && h->cur_cursor == MD_CUR_POINTER) cur = wl_cursor_theme_get_cursor(h->wl_cur_theme, "pointer");
    if (!cur) cur = wl_cursor_theme_get_cursor(h->wl_cur_theme, "default");
    if (!cur || cur->image_count == 0) return;
    struct wl_cursor_image *img = cur->images[0];
    struct wl_buffer *buf = wl_cursor_image_get_buffer(img);
    wl_pointer_set_cursor(h->wl_ptr, serial, h->wl_cur_surf, (int32_t)img->hotspot_x, (int32_t)img->hotspot_y);
    wl_surface_attach(h->wl_cur_surf, buf, 0, 0);
    wl_surface_damage(h->wl_cur_surf, 0, 0, (int32_t)img->width, (int32_t)img->height);
    wl_surface_commit(h->wl_cur_surf);
}

static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t sx, wl_fixed_t sy) {
    (void)p; (void)s;
    MdHost *h = (MdHost *)data;
    h->last_serial = serial;
    h->mouse_x = wl_fixed_to_double(sx);
    h->mouse_y = wl_fixed_to_double(sy);
    apply_wayland_cursor(h, serial);
}
static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
    (void)p; (void)serial; (void)s;
    MdHost *h = (MdHost *)data;
    MdEvent ev = { .kind = MD_EV_MOUSE_LEAVE };
    host_push_event(h, ev);
}
static void ptr_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
    (void)p; (void)time;
    MdHost *h = (MdHost *)data;
    h->mouse_x = wl_fixed_to_double(sx);
    h->mouse_y = wl_fixed_to_double(sy);
    MdEvent ev = { .kind = MD_EV_MOUSE_MOVE, .mods = h->mods, .x = h->mouse_x, .y = h->mouse_y };
    host_push_event(h, ev);
}
static void ptr_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
    (void)p; (void)time;
    MdHost *h = (MdHost *)data;
    h->last_serial = serial;
    uint64_t btn = 0;
    if (button == BTN_LEFT) btn = MD_BTN_LEFT;
    else if (button == BTN_MIDDLE) btn = MD_BTN_MIDDLE;
    else if (button == BTN_RIGHT) btn = MD_BTN_RIGHT;
    else return;

    uint64_t clicks = 1u;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        uint64_t now = md_host_now_ns();
        double dx = h->mouse_x - h->last_click_x;
        double dy = h->mouse_y - h->last_click_y;
        if (btn == h->last_click_btn && (now - h->last_click_ns) < 400000000ull && (dx * dx + dy * dy) < 36.0) {
            h->click_count = (h->click_count % 3u) + 1u;
        } else {
            h->click_count = 1u;
        }
        h->last_click_ns = now;
        h->last_click_x = h->mouse_x;
        h->last_click_y = h->mouse_y;
        h->last_click_btn = btn;
        clicks = h->click_count;
    }
    MdEvent ev = {
        .kind = state == WL_POINTER_BUTTON_STATE_PRESSED ? MD_EV_MOUSE_DOWN : MD_EV_MOUSE_UP,
        .mods = h->mods,
        .button = btn,
        .clicks = clicks,
        .x = h->mouse_x,
        .y = h->mouse_y,
    };
    host_push_event(h, ev);
}
static void ptr_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t val) {
    (void)p; (void)time;
    MdHost *h = (MdHost *)data;
    double v = wl_fixed_to_double(val);
    h->wl_scroll_recv = 1;
    h->wl_has_axis = 1;
    uint32_t eff_axis = (h->mods & MD_MOD_SHIFT) ? WL_POINTER_AXIS_HORIZONTAL_SCROLL : axis;
    if (eff_axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) h->wl_axis_dx += v;
    else h->wl_axis_dy += v;
}
static void ptr_axis_source(void *data, struct wl_pointer *p, uint32_t src) {
    (void)p;
    MdHost *h = (MdHost *)data;
    h->wl_axis_source = src;
    h->wl_axis_source_seen = 1;
}
static void ptr_axis_stop(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis) {
    (void)p; (void)time;
    MdHost *h = (MdHost *)data;
    // GPUI/mdview parity: only trigger fling when vertical axis stops (ignore horizontal stop on diagonal swipe)
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && !(h->mods & MD_MOD_SHIFT)) {
        h->wl_scroll_recv = 1;
        h->wl_scroll_stopped = 1;
    }
}
static void ptr_axis_discrete(void *data, struct wl_pointer *p, uint32_t axis, int32_t discrete) {
    (void)p;
    MdHost *h = (MdHost *)data;
    h->wl_scroll_recv = 1;
    h->wl_has_disc = 1;
    // GPUI SCROLL_LINES = 3.0 lines per wheel detent
    double lines = (double)discrete * 3.0;
    uint32_t eff_axis = (h->mods & MD_MOD_SHIFT) ? WL_POINTER_AXIS_HORIZONTAL_SCROLL : axis;
    if (eff_axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) h->wl_disc_dx += lines;
    else h->wl_disc_dy += lines;
}
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
static void ptr_axis_value120(void *data, struct wl_pointer *p, uint32_t axis, int32_t value120) {
    (void)p;
    MdHost *h = (MdHost *)data;
    h->wl_scroll_recv = 1;
    h->wl_has_disc = 1;
    double lines = ((double)value120 / 120.0) * 3.0;
    uint32_t eff_axis = (h->mods & MD_MOD_SHIFT) ? WL_POINTER_AXIS_HORIZONTAL_SCROLL : axis;
    if (eff_axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) h->wl_disc_dx += lines;
    else h->wl_disc_dy += lines;
}
#endif
static void ptr_frame(void *data, struct wl_pointer *p) {
    (void)p;
    MdHost *h = (MdHost *)data;
    if (!h->wl_scroll_recv) return;

    uint32_t src = h->wl_axis_source;
    // If compositor sent discrete wheel notches without an explicit axis_source in this frame, treat as wheel.
    if (h->wl_has_disc && !h->wl_axis_source_seen) {
        src = WL_POINTER_AXIS_SOURCE_WHEEL;
    }
    int is_precise = (src == WL_POINTER_AXIS_SOURCE_FINGER || src == WL_POINTER_AXIS_SOURCE_CONTINUOUS);

    if (is_precise) {
        if (h->wl_has_axis && (h->wl_axis_dx != 0.0 || h->wl_axis_dy != 0.0)) {
            // Exact GPUI Wayland touchpad scale factor: 3.0x raw surface units
            MdEvent ev = {
                .kind = MD_EV_WHEEL,
                .mods = h->mods,
                .x = h->mouse_x,
                .y = h->mouse_y,
                .dx = h->wl_axis_dx * 3.0,
                .dy = h->wl_axis_dy * 3.0,
                .precise = 1u,
            };
            host_push_event(h, ev);
        }
        if (h->wl_scroll_stopped && src == WL_POINTER_AXIS_SOURCE_FINGER) {
            MdEvent ev = { .kind = MD_EV_AXIS_STOP, .mods = h->mods, .x = h->mouse_x, .y = h->mouse_y };
            host_push_event(h, ev);
        }
    } else {
        if (h->wl_has_disc && (h->wl_disc_dx != 0.0 || h->wl_disc_dy != 0.0)) {
            MdEvent ev = {
                .kind = MD_EV_WHEEL,
                .mods = h->mods,
                .x = h->mouse_x,
                .y = h->mouse_y,
                .dx = h->wl_disc_dx,
                .dy = h->wl_disc_dy,
                .precise = 0u,
            };
            host_push_event(h, ev);
        } else if (h->wl_has_axis && (h->wl_axis_dx != 0.0 || h->wl_axis_dy != 0.0)) {
            // Fallback for compositors that only send axis without axis_discrete/value120 (~15 units = 1 notch = 3 lines)
            MdEvent ev = {
                .kind = MD_EV_WHEEL,
                .mods = h->mods,
                .x = h->mouse_x,
                .y = h->mouse_y,
                .dx = (h->wl_axis_dx / 15.0) * 3.0,
                .dy = (h->wl_axis_dy / 15.0) * 3.0,
                .precise = 0u,
            };
            host_push_event(h, ev);
        }
    }

    h->wl_scroll_recv = 0;
    h->wl_axis_source_seen = 0;
    h->wl_has_axis = 0;
    h->wl_axis_dx = 0.0;
    h->wl_axis_dy = 0.0;
    h->wl_has_disc = 0;
    h->wl_disc_dx = 0.0;
    h->wl_disc_dy = 0.0;
    h->wl_scroll_stopped = 0;
}
static const struct wl_pointer_listener ptr_listener = {
    .enter = ptr_enter,
    .leave = ptr_leave,
    .motion = ptr_motion,
    .button = ptr_button,
    .axis = ptr_axis,
    .frame = ptr_frame,
    .axis_source = ptr_axis_source,
    .axis_stop = ptr_axis_stop,
    .axis_discrete = ptr_axis_discrete,
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
    .axis_value120 = ptr_axis_value120,
#endif
};

// Wayland Data Device (Clipboard & Drag-and-Drop)
static void data_source_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void data_source_send(void *data, struct wl_data_source *s, const char *mime, int32_t fd) {
    (void)s; (void)mime;
    MdHost *h = (MdHost *)data;
    if (h->clip_buf && h->clip_len > 0) write_all_fd(fd, (const uint8_t *)h->clip_buf, h->clip_len);
    close(fd);
}
static void data_source_cancelled(void *data, struct wl_data_source *s) {
    MdHost *h = (MdHost *)data;
    if (h->wl_clip_src == s) h->wl_clip_src = NULL;
    wl_data_source_destroy(s);
}
static const struct wl_data_source_listener clip_src_listener = {
    .target = data_source_target,
    .send = data_source_send,
    .cancelled = data_source_cancelled,
};

static void prim_source_send(void *data, struct zwp_primary_selection_source_v1 *s, const char *mime, int32_t fd) {
    (void)s; (void)mime;
    MdHost *h = (MdHost *)data;
    if (h->prim_buf && h->prim_len > 0) write_all_fd(fd, (const uint8_t *)h->prim_buf, h->prim_len);
    close(fd);
}
static void prim_source_cancelled(void *data, struct zwp_primary_selection_source_v1 *s) {
    MdHost *h = (MdHost *)data;
    if (h->wl_prim_src == s) h->wl_prim_src = NULL;
    zwp_primary_selection_source_v1_destroy(s);
}
static const struct zwp_primary_selection_source_v1_listener prim_src_listener = {
    .send = prim_source_send,
    .cancelled = prim_source_cancelled,
};

static void offer_offer(void *d, struct wl_data_offer *o, const char *mime) { (void)d; (void)o; (void)mime; }
static void offer_src_actions(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static void offer_action(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener offer_listener = {
    .offer = offer_offer,
    .source_actions = offer_src_actions,
    .action = offer_action,
};

static void dd_data_offer(void *data, struct wl_data_device *dd, struct wl_data_offer *offer) {
    (void)dd;
    wl_data_offer_add_listener(offer, &offer_listener, data);
}
static void dd_enter(void *data, struct wl_data_device *dd, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *offer) {
    (void)dd; (void)s; (void)x; (void)y;
    MdHost *h = (MdHost *)data;
    if (h->wl_dnd_offer && h->wl_dnd_offer != offer) wl_data_offer_destroy(h->wl_dnd_offer);
    h->wl_dnd_offer = offer;
    if (offer) {
        wl_data_offer_accept(offer, serial, "text/uri-list");
        wl_data_offer_set_actions(offer, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    }
}
static void dd_leave(void *data, struct wl_data_device *dd) {
    (void)dd;
    MdHost *h = (MdHost *)data;
    if (h->wl_dnd_offer) {
        wl_data_offer_destroy(h->wl_dnd_offer);
        h->wl_dnd_offer = NULL;
    }
}
static void dd_motion(void *data, struct wl_data_device *dd, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
    (void)data; (void)dd; (void)time; (void)x; (void)y;
}
static void dd_drop(void *data, struct wl_data_device *dd) {
    (void)dd;
    MdHost *h = (MdHost *)data;
    if (!h->wl_dnd_offer) return;
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) == 0) {
        wl_data_offer_receive(h->wl_dnd_offer, "text/uri-list", fds[1]);
        close(fds[1]);
        wl_display_flush(h->wl_disp);
        char buf[16384];
        size_t total = 0;
        struct pollfd pfd = { .fd = fds[0], .events = POLLIN };
        while (total + 1 < sizeof(buf) && poll(&pfd, 1, 200) > 0) {
            ssize_t n = read(fds[0], buf + total, sizeof(buf) - 1 - total);
            if (n <= 0) break;
            total += (size_t)n;
        }
        close(fds[0]);
        buf[total] = '\0';
        char *line = buf;
        while (line && *line) {
            char *nl = strchr(line, '\n');
            if (nl) *nl = '\0';
            size_t ll = strlen(line);
            while (ll > 0 && (line[ll - 1] == '\r' || line[ll - 1] == ' ')) line[--ll] = '\0';
            if (ll > 0 && line[0] != '#') {
                char path[PATH_MAX];
                uri_to_path(line, path, sizeof(path));
                if (path[0]) host_push_text_event(h, MD_EV_DROP_PATH, path, strlen(path));
            }
            line = nl ? nl + 1 : NULL;
        }
        wl_data_offer_finish(h->wl_dnd_offer);
    }
    wl_data_offer_destroy(h->wl_dnd_offer);
    h->wl_dnd_offer = NULL;
}
static void dd_selection(void *data, struct wl_data_device *dd, struct wl_data_offer *offer) {
    (void)dd;
    MdHost *h = (MdHost *)data;
    if (h->wl_clip_offer && h->wl_clip_offer != offer) wl_data_offer_destroy(h->wl_clip_offer);
    h->wl_clip_offer = offer;
}
static const struct wl_data_device_listener dd_listener = {
    .data_offer = dd_data_offer,
    .enter = dd_enter,
    .leave = dd_leave,
    .motion = dd_motion,
    .drop = dd_drop,
    .selection = dd_selection,
};

static void prim_offer_offer(void *d, struct zwp_primary_selection_offer_v1 *o, const char *m) { (void)d; (void)o; (void)m; }
static const struct zwp_primary_selection_offer_v1_listener prim_offer_listener = { .offer = prim_offer_offer };
static void psd_data_offer(void *d, struct zwp_primary_selection_device_v1 *dev, struct zwp_primary_selection_offer_v1 *o) {
    (void)dev;
    zwp_primary_selection_offer_v1_add_listener(o, &prim_offer_listener, d);
}
static void psd_selection(void *data, struct zwp_primary_selection_device_v1 *dev, struct zwp_primary_selection_offer_v1 *o) {
    (void)dev;
    MdHost *h = (MdHost *)data;
    if (h->wl_prim_offer && h->wl_prim_offer != o) zwp_primary_selection_offer_v1_destroy(h->wl_prim_offer);
    h->wl_prim_offer = o;
}
static const struct zwp_primary_selection_device_v1_listener psd_listener = {
    .data_offer = psd_data_offer,
    .selection = psd_selection,
};

static void seat_caps(void *data, struct wl_seat *seat, uint32_t caps) {
    MdHost *h = (MdHost *)data;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !h->wl_ptr) {
        h->wl_ptr = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(h->wl_ptr, &ptr_listener, h);
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !h->wl_kbd) {
        h->wl_kbd = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(h->wl_kbd, &kbd_listener, h);
    }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { .capabilities = seat_caps, .name = seat_name };

static void xdg_base_ping(void *d, struct xdg_wm_base *b, uint32_t serial) { (void)d; xdg_wm_base_pong(b, serial); }
static const struct xdg_wm_base_listener xdg_base_listener = { .ping = xdg_base_ping };

static void xdg_surf_cfg(void *data, struct xdg_surface *s, uint32_t serial) {
    MdHost *h = (MdHost *)data;
    xdg_surface_ack_configure(s, serial);
    h->configured = 1;
    if (h->pending_w > 0 && h->pending_h > 0 && (h->pending_w != h->width || h->pending_h != h->height)) {
        h->width = h->pending_w;
        h->height = h->pending_h;
        MdEvent rev = { .kind = MD_EV_RESIZE, .x = (double)h->width, .y = (double)h->height };
        host_push_event(h, rev);
    }
    h->pending_w = 0;
    h->pending_h = 0;
    MdEvent ev = { .kind = MD_EV_REDRAW };
    host_push_event(h, ev);
}
static const struct xdg_surface_listener xdg_surf_listener = { .configure = xdg_surf_cfg };

static void xdg_top_cfg(void *data, struct xdg_toplevel *t, int32_t w, int32_t h_px, struct wl_array *st) {
    (void)t; (void)st;
    MdHost *h = (MdHost *)data;
    if (w > 0 && h_px > 0) {
        h->pending_w = (uint64_t)w;
        h->pending_h = (uint64_t)h_px;
    }
}
static void xdg_top_close(void *data, struct xdg_toplevel *t) {
    (void)t;
    MdHost *h = (MdHost *)data;
    h->closed = 1;
    MdEvent ev = { .kind = MD_EV_CLOSE };
    host_push_event(h, ev);
}
static const struct xdg_toplevel_listener xdg_top_listener = {
    .configure = xdg_top_cfg,
    .close = xdg_top_close,
};

#include "wayland_desktop.inc"

static void reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    MdHost *h = (MdHost *)data;
    if (!strcmp(iface, wp_viewporter_interface.name)) {
        h->viewporter = wl_registry_bind(reg, name, &wp_viewporter_interface, 1);
    } else if (!strcmp(iface, wp_fractional_scale_manager_v1_interface.name)) {
        h->scales = wl_registry_bind(reg, name, &wp_fractional_scale_manager_v1_interface, 1);
    } else if (!strcmp(iface, xdg_activation_v1_interface.name)) {
        h->activation = wl_registry_bind(reg, name, &xdg_activation_v1_interface, 1);
    } else if (!strcmp(iface, zwp_text_input_manager_v3_interface.name)) {
        h->input_manager = wl_registry_bind(reg, name, &zwp_text_input_manager_v3_interface, 1);
    } else if (strcmp(iface, wl_compositor_interface.name) == 0) {
        h->wl_comp = wl_registry_bind(reg, name, &wl_compositor_interface, ver < 4 ? ver : 4);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        h->wl_shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        h->xdg_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(h->xdg_base, &xdg_base_listener, h);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        h->xdg_deco_mgr = wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1);
    } else if (strcmp(iface, wl_seat_interface.name) == 0) {
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
        uint32_t seat_ver = ver < 8 ? ver : 8;
#else
        uint32_t seat_ver = ver < 5 ? ver : 5;
#endif
        h->wl_seat = wl_registry_bind(reg, name, &wl_seat_interface, seat_ver);
        wl_seat_add_listener(h->wl_seat, &seat_listener, h);
    } else if (strcmp(iface, wl_data_device_manager_interface.name) == 0) {
        h->wl_ddm = wl_registry_bind(reg, name, &wl_data_device_manager_interface, ver < 3 ? ver : 3);
    } else if (strcmp(iface, zwp_primary_selection_device_manager_v1_interface.name) == 0) {
        h->wl_psdm = wl_registry_bind(reg, name, &zwp_primary_selection_device_manager_v1_interface, 1);
    }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { .global = reg_global, .global_remove = reg_remove };

// ============================================================================
// Window Open / Close / Poll
// ============================================================================

static int init_wayland(MdHost *h, const char *title) {
    h->wl_disp = wl_display_connect(NULL);
    if (!h->wl_disp) return 0;
    h->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (h->xkb_ctx) {
        const char *loc = getenv("LC_ALL");
        if (!loc || !loc[0]) loc = getenv("LC_CTYPE");
        if (!loc || !loc[0]) loc = getenv("LANG");
        if (!loc || !loc[0]) loc = "C";
        h->xkb_cmp_tbl = xkb_compose_table_new_from_locale(h->xkb_ctx, loc, XKB_COMPOSE_COMPILE_NO_FLAGS);
        if (h->xkb_cmp_tbl) {
            h->xkb_cmp_st = xkb_compose_state_new(h->xkb_cmp_tbl, XKB_COMPOSE_STATE_NO_FLAGS);
        }
    }
    h->wl_reg = wl_display_get_registry(h->wl_disp);
    wl_registry_add_listener(h->wl_reg, &reg_listener, h);
    wl_display_roundtrip(h->wl_disp);
    if (!h->wl_comp || !h->wl_shm || !h->xdg_base) {
        wl_display_disconnect(h->wl_disp);
        h->wl_disp = NULL;
        return 0;
    }

    h->wl_surf = wl_compositor_create_surface(h->wl_comp);
    if (h->scales && h->viewporter) {
        h->viewport = wp_viewporter_get_viewport(h->viewporter, h->wl_surf);
        h->fractional = wp_fractional_scale_manager_v1_get_fractional_scale(h->scales, h->wl_surf);
        wp_fractional_scale_v1_add_listener(h->fractional, &scale_listener, h);
    }
    if (h->input_manager && h->wl_seat) {
        h->input = zwp_text_input_manager_v3_get_text_input(h->input_manager, h->wl_seat);
        zwp_text_input_v3_add_listener(h->input, &input_listener, h);
    }
    h->xdg_surf = xdg_wm_base_get_xdg_surface(h->xdg_base, h->wl_surf);
    xdg_surface_add_listener(h->xdg_surf, &xdg_surf_listener, h);
    h->xdg_top = xdg_surface_get_toplevel(h->xdg_surf);
    xdg_toplevel_add_listener(h->xdg_top, &xdg_top_listener, h);
    xdg_toplevel_set_title(h->xdg_top, title);
    xdg_toplevel_set_app_id(h->xdg_top, "mdeditor");
    xdg_toplevel_set_min_size(h->xdg_top, 320, 240);

    if (h->xdg_deco_mgr) {
        h->xdg_deco = zxdg_decoration_manager_v1_get_toplevel_decoration(h->xdg_deco_mgr, h->xdg_top);
        zxdg_toplevel_decoration_v1_set_mode(h->xdg_deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }

    if (h->wl_ddm && h->wl_seat) {
        h->wl_dd = wl_data_device_manager_get_data_device(h->wl_ddm, h->wl_seat);
        wl_data_device_add_listener(h->wl_dd, &dd_listener, h);
    }
    if (h->wl_psdm && h->wl_seat) {
        h->wl_psd = zwp_primary_selection_device_manager_v1_get_device(h->wl_psdm, h->wl_seat);
        zwp_primary_selection_device_v1_add_listener(h->wl_psd, &psd_listener, h);
    }

    wl_surface_commit(h->wl_surf);
    // Single roundtrip gets initial xdg_surface.configure (~1 ms)
    wl_display_roundtrip(h->wl_disp);
    return 1;
}

#include "sdl_window.inc"

uint64_t md_host_open(uint64_t w, uint64_t h_px, const uint8_t *title, size_t title_len, uint64_t headless) {
    if (!load_gfx_api()) return 0;
    MdHost *h = calloc(1, sizeof(MdHost));
    if (!h) return 0;
    h->width = w > 0 ? w : 920u;
    h->height = h_px > 0 ? h_px : 1040u;
    h->scale = 1.0;
    h->headless = headless ? 1 : 0;
    h->repeat_rate = 25;
    h->repeat_delay = 400;
    h->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    pthread_mutex_init(&h->ev_mu, NULL);
    pthread_mutex_init(&h->fetch_mu, NULL);
    strncpy(h->ui_font, "Sans", sizeof(h->ui_font) - 1);
    strncpy(h->mono_font, "Monospace", sizeof(h->mono_font) - 1);

    char tbuf[256] = "mdeditor";
    if (title && title_len > 0) {
        size_t n = title_len < sizeof(tbuf) - 1 ? title_len : sizeof(tbuf) - 1;
        memcpy(tbuf, title, n);
        tbuf[n] = '\0';
    }

    if (!h->headless) {
        const int prefer_sdl = getenv("MDVIEW_SDL") || (!getenv("WAYLAND_DISPLAY") && getenv("DISPLAY"));
        if (!(prefer_sdl ? init_sdl(h, tbuf) || init_wayland(h, tbuf)
                          : init_wayland(h, tbuf) || init_sdl(h, tbuf))) {
            fprintf(stderr, "mdeditor: no display available: %s\n", SDL_GetError());
            md_host_close((uintptr_t)h);
            return 0;
        }
    }

    // Tiny 1x1 scratch surface so text measurement works before begin_frame (avoids 3.8MB throwaway alloc)
    h->draw_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    h->cr = cairo_create(h->draw_surf);
    h->layout = pango_cairo_create_layout(h->cr);
    pthread_mutex_lock(&g_fetch_life_mu);
    g_live_host = h;
    pthread_mutex_unlock(&g_fetch_life_mu);
    return (uint64_t)(uintptr_t)h;
}

void md_host_close(uint64_t h_raw) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h) return;
    pthread_mutex_lock(&g_fetch_life_mu);
    if (g_live_host == h) g_live_host = NULL;
    pthread_mutex_unlock(&g_fetch_life_mu);
    if (h->ipc) {
        pthread_mutex_lock(&h->ipc->mu);
        h->ipc->host = NULL;
        pthread_mutex_unlock(&h->ipc->mu);
    }
    for (int i = 0; i < MAX_HOST_IMAGES; i++) {
        if (h->images[i].surf) cairo_surface_destroy(h->images[i].surf);
        free(h->images[i].pixels);
    }
    pthread_mutex_lock(&h->fetch_mu);
    for (int i = 0; i < MAX_HOST_FETCHES; i++) {
        if (h->fetches[i].decoded) g_object_unref(h->fetches[i].decoded);
        free(h->fetches[i].url);
        free(h->fetches[i].data);
        h->fetches[i].url = NULL;
        h->fetches[i].data = NULL;
        h->fetches[i].state = 0;
    }
    pthread_mutex_unlock(&h->fetch_mu);
    pthread_mutex_destroy(&h->fetch_mu);
    if (h->cached_desc) pango_font_description_free(h->cached_desc);
    if (h->layout) g_object_unref(h->layout);
    if (h->cr) cairo_destroy(h->cr);
    if (h->draw_surf) cairo_surface_destroy(h->draw_surf);
    if (h->frame_cb) wl_callback_destroy(h->frame_cb);
    for (int i = 0; i < SHM_SLOTS; i++) {
        if (h->shm_buf[i]) wl_buffer_destroy(h->shm_buf[i]);
        if (h->shm_data[i]) munmap(h->shm_data[i], h->shm_size[i]);
    }
    if (h->wl_cur_surf) wl_surface_destroy(h->wl_cur_surf);
    if (h->wl_cur_theme) wl_cursor_theme_destroy(h->wl_cur_theme);
    if (h->xdg_deco) zxdg_toplevel_decoration_v1_destroy(h->xdg_deco);
    if (h->xdg_top) xdg_toplevel_destroy(h->xdg_top);
    if (h->xdg_surf) xdg_surface_destroy(h->xdg_surf);
    if (h->input) zwp_text_input_v3_destroy(h->input);
    if (h->input_manager) zwp_text_input_manager_v3_destroy(h->input_manager);
    if (h->fractional) wp_fractional_scale_v1_destroy(h->fractional);
    if (h->viewport) wp_viewport_destroy(h->viewport);
    if (h->scales) wp_fractional_scale_manager_v1_destroy(h->scales);
    if (h->viewporter) wp_viewporter_destroy(h->viewporter);
    if (h->activation) xdg_activation_v1_destroy(h->activation);
    if (h->wl_surf) wl_surface_destroy(h->wl_surf);
    if (h->wl_clip_src) wl_data_source_destroy(h->wl_clip_src);
    if (h->wl_clip_offer) wl_data_offer_destroy(h->wl_clip_offer);
    if (h->wl_dnd_offer) wl_data_offer_destroy(h->wl_dnd_offer);
    if (h->wl_prim_src) zwp_primary_selection_source_v1_destroy(h->wl_prim_src);
    if (h->wl_prim_offer) zwp_primary_selection_offer_v1_destroy(h->wl_prim_offer);
    if (h->wl_dd) wl_data_device_destroy(h->wl_dd);
    if (h->wl_psd) zwp_primary_selection_device_v1_destroy(h->wl_psd);
    if (h->wl_ptr) wl_pointer_destroy(h->wl_ptr);
    if (h->wl_kbd) wl_keyboard_destroy(h->wl_kbd);
    if (h->wl_seat) wl_seat_destroy(h->wl_seat);
    if (h->xdg_deco_mgr) zxdg_decoration_manager_v1_destroy(h->xdg_deco_mgr);
    if (h->xdg_base) xdg_wm_base_destroy(h->xdg_base);
    if (h->wl_ddm) wl_data_device_manager_destroy(h->wl_ddm);
    if (h->wl_psdm) zwp_primary_selection_device_manager_v1_destroy(h->wl_psdm);
    if (h->wl_shm) wl_shm_destroy(h->wl_shm);
    if (h->wl_comp) wl_compositor_destroy(h->wl_comp);
    if (h->wl_reg) wl_registry_destroy(h->wl_reg);
    if (h->wl_disp) wl_display_disconnect(h->wl_disp);
    if (h->xkb_cmp_st) xkb_compose_state_unref(h->xkb_cmp_st);
    if (h->xkb_cmp_tbl) xkb_compose_table_unref(h->xkb_cmp_tbl);
    if (h->xkb_st) xkb_state_unref(h->xkb_st);
    if (h->xkb_map) xkb_keymap_unref(h->xkb_map);
    if (h->xkb_ctx) xkb_context_unref(h->xkb_ctx);
    if (h->window) {
        SDL_DestroyCursor(h->cursor);
        SDL_DestroyWindow(h->window);
        SDL_Quit();
    }
    free(h->clip_buf);
    free(h->prim_buf);
    ev_clear(&h->cur_ev);
    while (h->ev_head != h->ev_tail) {
        ev_clear(&h->ev_ring[h->ev_head]);
        h->ev_head = (h->ev_head + 1) % EV_QUEUE_CAP;
    }
    if (h->wake_fd >= 0) close(h->wake_fd);
    pthread_mutex_destroy(&h->ev_mu);
    free(h);
}

void md_host_set_title(uint64_t h_raw, const uint8_t *title, size_t title_len) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !title) return;
    char buf[512];
    size_t n = title_len < sizeof(buf) - 1 ? title_len : sizeof(buf) - 1;
    memcpy(buf, title, n);
    buf[n] = '\0';
    if (h->window) SDL_SetWindowTitle(h->window, buf);
    if (h->xdg_top) {
        xdg_toplevel_set_title(h->xdg_top, buf);
        wl_display_flush(h->wl_disp);
    }
}

void md_host_set_cursor(uint64_t h_raw, uint64_t kind) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || h->cur_cursor == kind) return;
    h->cur_cursor = kind;
    if (h->window) {
        const SDL_SystemCursor shapes[] = { SDL_SYSTEM_CURSOR_DEFAULT, SDL_SYSTEM_CURSOR_TEXT,
            SDL_SYSTEM_CURSOR_POINTER, SDL_SYSTEM_CURSOR_MOVE, SDL_SYSTEM_CURSOR_MOVE };
        SDL_Cursor *next = SDL_CreateSystemCursor(shapes[kind < 5 ? kind : 0]);
        if (next) { SDL_SetCursor(next); SDL_DestroyCursor(h->cursor); h->cursor = next; }
    }
    if (h->wl_ptr) {
        apply_wayland_cursor(h, h->last_serial);
        wl_display_flush(h->wl_disp);
    }
}

uint64_t md_host_width(uint64_t h_raw)  { MdHost *h = (MdHost *)(uintptr_t)h_raw; return h ? h->width : 0u; }
uint64_t md_host_height(uint64_t h_raw) { MdHost *h = (MdHost *)(uintptr_t)h_raw; return h ? h->height : 0u; }
double   md_host_scale(uint64_t h_raw)  { MdHost *h = (MdHost *)(uintptr_t)h_raw; return h ? h->scale : 1.0; }

static void pump_x11(MdHost *h) { (void)h; }

uint64_t md_host_poll_event(uint64_t h_raw, uint64_t wait_ms) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h) return MD_EV_NONE;

    // Drain wake_fd
    uint64_t tmp;
    ssize_t r = read(h->wake_fd, &tmp, sizeof(tmp));
    (void)r;

    // Check key repeat timer
    if (h->repeating) {
        uint64_t now = md_host_now_ns();
        if (now >= h->repeat_next_ns) {
            emit_xkb_key(h, h->repeat_keycode);
            h->repeat_next_ns = now + (1000000000ull / (uint64_t)(h->repeat_rate > 0 ? h->repeat_rate : 25));
        }
    }

    ev_clear(&h->cur_ev);
    if (host_pop_event(h, &h->cur_ev)) {
        if (h->cur_ev.kind == MD_EV_IPC_PATH) raise_window(h);
        return h->cur_ev.kind;
    }

    if (h->window) {
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, (int)wait_ms)) {
            sdl_event(h, &event);
            for (int i = 0; i < 64 && SDL_PollEvent(&event); ++i) sdl_event(h, &event);
        }
    } else if (h->wl_disp) {
        wl_display_dispatch_pending(h->wl_disp);
        if (host_pop_event(h, &h->cur_ev)) return h->cur_ev.kind;

        if (wl_display_prepare_read(h->wl_disp) == 0) {
            wl_display_flush(h->wl_disp);
            int timeout = (int)wait_ms;
            if (h->repeating) {
                uint64_t now = md_host_now_ns();
                int rem = h->repeat_next_ns > now ? (int)((h->repeat_next_ns - now) / 1000000ull) + 1 : 0;
                if (rem < timeout) timeout = rem;
            }
            struct pollfd pfds[2] = {
                { .fd = wl_display_get_fd(h->wl_disp), .events = POLLIN },
                { .fd = h->wake_fd, .events = POLLIN },
            };
            int pr = poll(pfds, 2, timeout);
            if (pr > 0 && (pfds[0].revents & POLLIN)) {
                wl_display_read_events(h->wl_disp);
                wl_display_dispatch_pending(h->wl_disp);
            } else {
                wl_display_cancel_read(h->wl_disp);
            }
            if (pr > 0 && (pfds[0].revents & (POLLERR | POLLHUP))) {
                MdEvent ev = { .kind = MD_EV_CLOSE };
                host_push_event(h, ev);
            }
        } else {
            wl_display_dispatch_pending(h->wl_disp);
        }
    } else if (wait_ms > 0) {
        struct pollfd pfd = { .fd = h->wake_fd, .events = POLLIN };
        poll(&pfd, 1, (int)wait_ms);
    }

    if (host_pop_event(h, &h->cur_ev)) {
        if (h->cur_ev.kind == MD_EV_IPC_PATH) raise_window(h);
        return h->cur_ev.kind;
    }
    return MD_EV_NONE;
}

uint64_t md_host_ev_mods(uint64_t h)    { return ((MdHost *)(uintptr_t)h)->cur_ev.mods; }
uint64_t md_host_ev_button(uint64_t h)  { return ((MdHost *)(uintptr_t)h)->cur_ev.button; }
uint64_t md_host_ev_clicks(uint64_t h)  { return ((MdHost *)(uintptr_t)h)->cur_ev.clicks; }
double   md_host_ev_x(uint64_t h)       { return ((MdHost *)(uintptr_t)h)->cur_ev.x; }
double   md_host_ev_y(uint64_t h)       { return ((MdHost *)(uintptr_t)h)->cur_ev.y; }
double   md_host_ev_dx(uint64_t h)      { return ((MdHost *)(uintptr_t)h)->cur_ev.dx; }
double   md_host_ev_dy(uint64_t h)      { return ((MdHost *)(uintptr_t)h)->cur_ev.dy; }
uint64_t md_host_ev_precise(uint64_t h) { return ((MdHost *)(uintptr_t)h)->cur_ev.precise; }

uint64_t md_host_ev_key(uint64_t h_raw, uint8_t *dst, size_t dst_cap) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    size_t n = strlen(h->cur_ev.key);
    if (n > dst_cap) n = dst_cap;
    if (n > 0) memcpy(dst, h->cur_ev.key, n);
    return (uint64_t)n;
}

uint64_t md_host_ev_text(uint64_t h_raw, uint8_t *dst, size_t dst_cap) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h->cur_ev.text || h->cur_ev.text_len == 0) return 0u;
    size_t n = h->cur_ev.text_len < dst_cap ? h->cur_ev.text_len : dst_cap;
    memcpy(dst, h->cur_ev.text, n);
    return (uint64_t)n;
}

// ============================================================================
// Frame Begin / End & Cairo 2D Primitives
// ============================================================================

uint64_t md_host_begin_frame(uint64_t h_raw, uint32_t bg_rgba) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h) return 0u;
    uint64_t w = h->width > 0 ? h->width : 1u;
    uint64_t hp = h->height > 0 ? h->height : 1u;

    if (h->window || h->viewport) {
        w = lround(w * h->scale);
        hp = lround(hp * h->scale);
    }
    if (h->wl_disp && h->wl_shm) {
        // VSync pacing: after the initial frame is committed, wait for wl_surface.frame done
        // so we never commit faster than the compositor's refresh rate or overwrite live buffers!
        if (h->first_committed && h->frame_pending && (md_host_now_ns() - h->last_commit_ns) < 250000000ull) {
            h->frame_dirty = 1;
            return 0u;
        }
        int slot = -1;
        for (int i = 0; i < SHM_SLOTS; i++) {
            if (!h->shm_busy[i]) { slot = i; break; }
        }
        if (slot < 0) {
            wl_display_dispatch_pending(h->wl_disp);
            for (int i = 0; i < SHM_SLOTS; i++) {
                if (!h->shm_busy[i]) { slot = i; break; }
            }
        }
        if (slot < 0) {
            // Never overwrite a compositor-owned wl_buffer; wait for next frame/release!
            h->frame_dirty = 1;
            return 0u;
        }
        // Destroy Cairo surface BEFORE ensure_shm_slot can munmap old resized memory
        if (h->cr) { cairo_destroy(h->cr); h->cr = NULL; }
        if (h->draw_surf) { cairo_surface_destroy(h->draw_surf); h->draw_surf = NULL; }
        if (!ensure_shm_slot(h, slot, w, hp)) return 0u;
        h->cur_slot = slot;
        h->draw_surf = cairo_image_surface_create_for_data(
            h->shm_data[slot], CAIRO_FORMAT_RGB24, (int)w, (int)hp, (int)(w * 4u));
        if (h->viewport) cairo_surface_set_device_scale(h->draw_surf, h->scale, h->scale);
        h->cr = cairo_create(h->draw_surf);
        if (h->layout) pango_cairo_update_layout(h->cr, h->layout);
        else h->layout = pango_cairo_create_layout(h->cr);
    } else {
        int cw = h->draw_surf ? cairo_image_surface_get_width(h->draw_surf) : 0;
        int ch = h->draw_surf ? cairo_image_surface_get_height(h->draw_surf) : 0;
        if ((uint64_t)cw != w || (uint64_t)ch != hp) {
            if (h->cr) cairo_destroy(h->cr);
            if (h->draw_surf) cairo_surface_destroy(h->draw_surf);
            h->draw_surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, (int)w, (int)hp);
            if (h->window) cairo_surface_set_device_scale(h->draw_surf, h->scale, h->scale);
            h->cr = cairo_create(h->draw_surf);
            if (h->layout) pango_cairo_update_layout(h->cr, h->layout);
            else h->layout = pango_cairo_create_layout(h->cr);
        }
    }

    cairo_reset_clip(h->cr);
    set_rgba(h->cr, bg_rgba);
    cairo_paint(h->cr);
    return 1u;
}

void md_host_end_frame(uint64_t h_raw) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->draw_surf) return;
    if (*h->preedit) {
        double unit = h->window ? h->unit : 1;
        double x = h->ime_area.x * unit, y = h->ime_area.y * unit;
        double width = fmax(20.0, h->width - x);
        md_host_fill_rect(h_raw, x, y, width, 24, 0, 0x263445ff);
        md_host_text_draw(h_raw, x, y, (uint8_t *)h->preedit, strlen(h->preedit), NULL, 0,
                          width, 16, 0, 0, 0xffffffff);
    }
    cairo_surface_flush(h->draw_surf);
    if (h->window) sdl_present(h);

    if (h->wl_disp && h->wl_surf && h->shm_buf[h->cur_slot]) {
        if (h->wl_comp && (h->opaque_w != h->width || h->opaque_h != h->height)) {
            struct wl_region *reg = wl_compositor_create_region(h->wl_comp);
            if (reg) {
                wl_region_add(reg, 0, 0, (int32_t)h->width, (int32_t)h->height);
                wl_surface_set_opaque_region(h->wl_surf, reg);
                wl_region_destroy(reg);
                h->opaque_w = h->width;
                h->opaque_h = h->height;
            }
        }
        if (h->frame_cb) {
            wl_callback_destroy(h->frame_cb);
            h->frame_cb = NULL;
        }
        h->frame_cb = wl_surface_frame(h->wl_surf);
        wl_callback_add_listener(h->frame_cb, &wl_frame_listener, h);
        h->frame_pending = 1;
        h->first_committed = 1;
        h->last_commit_ns = md_host_now_ns();

        h->shm_busy[h->cur_slot] = 1;
        wl_surface_attach(h->wl_surf, h->shm_buf[h->cur_slot], 0, 0);
        if (h->viewport) wp_viewport_set_destination(h->viewport, h->width, h->height);
        wl_surface_damage_buffer(h->wl_surf, 0, 0, INT32_MAX, INT32_MAX);
        wl_surface_commit(h->wl_surf);
        wl_display_flush(h->wl_disp);
    }
}

uint64_t md_host_save_png(uint64_t h_raw, const uint8_t *path, size_t path_len) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->draw_surf || !path || path_len == 0 || path_len >= PATH_MAX) return 0u;
    char p[PATH_MAX];
    memcpy(p, path, path_len);
    p[path_len] = '\0';
    return cairo_surface_write_to_png(h->draw_surf, p) == CAIRO_STATUS_SUCCESS ? 1u : 0u;
}

void md_host_clip_push(uint64_t h_raw, double x, double y, double w, double hp) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr) return;
    cairo_save(h->cr);
    cairo_rectangle(h->cr, x, y, w, hp);
    cairo_clip(h->cr);
}

void md_host_clip_pop(uint64_t h_raw) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr) return;
    cairo_restore(h->cr);
}

void md_host_fill_rect(uint64_t h_raw, double x, double y, double w, double hp, double r, uint32_t rgba) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr || w <= 0.0 || hp <= 0.0) return;
    set_rgba(h->cr, rgba);
    rounded_rect_path(h->cr, x, y, w, hp, r);
    cairo_fill(h->cr);
}

void md_host_stroke_rect(uint64_t h_raw, double x, double y, double w, double hp, double r, double lw, uint32_t rgba) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr || w <= 0.0 || hp <= 0.0) return;
    set_rgba(h->cr, rgba);
    cairo_set_line_width(h->cr, lw);
    cairo_set_dash(h->cr, NULL, 0, 0.0);
    rounded_rect_path(h->cr, x + lw * 0.5, y + lw * 0.5, w - lw, hp - lw, r);
    cairo_stroke(h->cr);
}

void md_host_draw_line(uint64_t h_raw, double x0, double y0, double x1, double y1, double lw, uint32_t rgba, double dash) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr) return;
    set_rgba(h->cr, rgba);
    cairo_set_line_width(h->cr, lw);
    cairo_set_line_cap(h->cr, CAIRO_LINE_CAP_ROUND);
    if (dash > 0.0) {
        double dashes[2] = { dash, dash };
        cairo_set_dash(h->cr, dashes, 2, 0.0);
    } else {
        cairo_set_dash(h->cr, NULL, 0, 0.0);
    }
    cairo_move_to(h->cr, x0, y0);
    cairo_line_to(h->cr, x1, y1);
    cairo_stroke(h->cr);
}

void md_host_draw_quad_bezier(uint64_t h_raw, double x0, double y0, double cx, double cy, double x1, double y1, double lw, uint32_t rgba, double dash) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr) return;
    set_rgba(h->cr, rgba);
    cairo_set_line_width(h->cr, lw);
    cairo_set_line_cap(h->cr, CAIRO_LINE_CAP_ROUND);
    if (dash > 0.0) {
        double dashes[2] = { dash, dash };
        cairo_set_dash(h->cr, dashes, 2, 0.0);
    } else {
        cairo_set_dash(h->cr, NULL, 0, 0.0);
    }
    // Elevate quadratic Bezier to cubic for Cairo
    double c1x = x0 + (2.0 / 3.0) * (cx - x0);
    double c1y = y0 + (2.0 / 3.0) * (cy - y0);
    double c2x = x1 + (2.0 / 3.0) * (cx - x1);
    double c2y = y1 + (2.0 / 3.0) * (cy - y1);
    cairo_move_to(h->cr, x0, y0);
    cairo_curve_to(h->cr, c1x, c1y, c2x, c2y, x1, y1);
    cairo_stroke(h->cr);
}

void md_host_draw_arc(uint64_t h_raw, double cx, double cy, double rad, double a0, double a1, double lw, uint32_t rgba) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr || rad <= 0.0) return;
    set_rgba(h->cr, rgba);
    cairo_set_line_width(h->cr, lw);
    cairo_set_dash(h->cr, NULL, 0, 0.0);
    cairo_new_sub_path(h->cr);
    cairo_arc(h->cr, cx, cy, rad, a0, a1);
    cairo_stroke(h->cr);
}

void md_host_fill_tri(uint64_t h_raw, double x0, double y0, double x1, double y1, double x2, double y2, uint32_t rgba) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr) return;
    set_rgba(h->cr, rgba);
    cairo_move_to(h->cr, x0, y0);
    cairo_line_to(h->cr, x1, y1);
    cairo_line_to(h->cr, x2, y2);
    cairo_close_path(h->cr);
    cairo_fill(h->cr);
}

void md_host_fill_circle(uint64_t h_raw, double cx, double cy, double rx, double ry, uint32_t rgba) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr || rx <= 0.0 || ry <= 0.0) return;
    cairo_save(h->cr);
    cairo_translate(h->cr, cx, cy);
    cairo_scale(h->cr, rx, ry);
    cairo_new_sub_path(h->cr);
    cairo_arc(h->cr, 0.0, 0.0, 1.0, 0.0, 2.0 * M_PI);
    cairo_close_path(h->cr);
    cairo_restore(h->cr);
    set_rgba(h->cr, rgba);
    cairo_fill(h->cr);
}

void md_host_stroke_circle(uint64_t h_raw, double cx, double cy, double rx, double ry, double lw, uint32_t rgba, double dash) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr || rx <= 0.0 || ry <= 0.0) return;
    cairo_save(h->cr);
    cairo_translate(h->cr, cx, cy);
    cairo_scale(h->cr, rx, ry);
    cairo_new_sub_path(h->cr);
    cairo_arc(h->cr, 0.0, 0.0, 1.0, 0.0, 2.0 * M_PI);
    cairo_close_path(h->cr);
    cairo_restore(h->cr);
    set_rgba(h->cr, rgba);
    cairo_set_line_width(h->cr, lw);
    if (dash > 0.0) {
        double dashes[2] = { dash, dash };
        cairo_set_dash(h->cr, dashes, 2, 0.0);
    } else {
        cairo_set_dash(h->cr, NULL, 0, 0.0);
    }
    cairo_stroke(h->cr);
}

void md_host_fill_wedge(uint64_t h_raw, double cx, double cy, double rad, double a0, double a1, uint32_t rgba) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr || rad <= 0.0) return;
    set_rgba(h->cr, rgba);
    cairo_move_to(h->cr, cx, cy);
    cairo_arc(h->cr, cx, cy, rad, a0, a1);
    cairo_close_path(h->cr);
    cairo_fill(h->cr);
}

// ============================================================================
// Images (RGBA8 -> Cairo Premultiplied ARGB32)
// ============================================================================

uint64_t md_host_image_upload(uint64_t h_raw, uint64_t id, const uint8_t *rgba, size_t rgba_len, uint64_t w, uint64_t hp) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || id == 0 || !rgba || w == 0 || hp == 0 || rgba_len < w * hp * 4u) return 0u;
    int slot = -1;
    for (int i = 0; i < MAX_HOST_IMAGES; i++) {
        if (h->images[i].id == id) { slot = i; break; }
        if (slot < 0 && h->images[i].id == 0) slot = i;
    }
    if (slot < 0) return 0u;
    if (h->images[slot].surf) cairo_surface_destroy(h->images[slot].surf);
    free(h->images[slot].pixels);

    size_t n_px = (size_t)(w * hp);
    uint8_t *dst = malloc(n_px * 4u);
    if (!dst) { h->images[slot].id = 0; h->images[slot].surf = NULL; h->images[slot].pixels = NULL; return 0u; }
    for (size_t i = 0; i < n_px; i++) {
        uint32_t r = rgba[i * 4u + 0u];
        uint32_t g = rgba[i * 4u + 1u];
        uint32_t b = rgba[i * 4u + 2u];
        uint32_t a = rgba[i * 4u + 3u];
        // Cairo ARGB32 on little-endian is BGRA premultiplied
        uint32_t pr = (r * a + 127u) / 255u;
        uint32_t pg = (g * a + 127u) / 255u;
        uint32_t pb = (b * a + 127u) / 255u;
        dst[i * 4u + 0u] = (uint8_t)pb;
        dst[i * 4u + 1u] = (uint8_t)pg;
        dst[i * 4u + 2u] = (uint8_t)pr;
        dst[i * 4u + 3u] = (uint8_t)a;
    }
    cairo_surface_t *surf = cairo_image_surface_create_for_data(dst, CAIRO_FORMAT_ARGB32, (int)w, (int)hp, (int)(w * 4u));
    h->images[slot].id = id;
    h->images[slot].surf = surf;
    h->images[slot].pixels = dst;
    h->images[slot].w = w;
    h->images[slot].h = hp;
    return 1u;
}

void md_host_image_draw(uint64_t h_raw, uint64_t id, double x, double y, double w, double hp) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr || id == 0 || w <= 0.0 || hp <= 0.0) return;
    for (int i = 0; i < MAX_HOST_IMAGES; i++) {
        if (h->images[i].id == id && h->images[i].surf) {
            cairo_save(h->cr);
            cairo_translate(h->cr, x, y);
            cairo_scale(h->cr, w / (double)h->images[i].w, hp / (double)h->images[i].h);
            cairo_set_source_surface(h->cr, h->images[i].surf, 0.0, 0.0);
            cairo_pattern_set_filter(cairo_get_source(h->cr), CAIRO_FILTER_BILINEAR);
            cairo_paint(h->cr);
            cairo_restore(h->cr);
            return;
        }
    }
}

void md_host_image_free(uint64_t h_raw, uint64_t id) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || id == 0) return;
    for (int i = 0; i < MAX_HOST_IMAGES; i++) {
        if (h->images[i].id == id) {
            if (h->images[i].surf) cairo_surface_destroy(h->images[i].surf);
            free(h->images[i].pixels);
            memset(&h->images[i], 0, sizeof(MdImage));
            return;
        }
    }
}

// ============================================================================
// PangoCairo Rich Text Shaping, Measurement, Hit Testing, Caret & Drawing
// ============================================================================

void md_host_set_fonts(uint64_t h_raw, const uint8_t *ui, size_t ui_len, const uint8_t *mono, size_t mono_len) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h) return;
    if (ui && ui_len > 0) {
        size_t n = ui_len < sizeof(h->ui_font) - 1 ? ui_len : sizeof(h->ui_font) - 1;
        memcpy(h->ui_font, ui, n);
        h->ui_font[n] = '\0';
    } else {
        strncpy(h->ui_font, "Sans", sizeof(h->ui_font) - 1);
    }
    if (mono && mono_len > 0) {
        size_t n = mono_len < sizeof(h->mono_font) - 1 ? mono_len : sizeof(h->mono_font) - 1;
        memcpy(h->mono_font, mono, n);
        h->mono_font[n] = '\0';
    } else {
        strncpy(h->mono_font, "Monospace", sizeof(h->mono_font) - 1);
    }
}

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t fnv1a_bytes(uint64_t h, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ull;
    }
    return h;
}

static void setup_pango_layout(
    MdHost *h,
    const uint8_t *text, size_t text_len,
    const uint8_t *spans, size_t spans_len,
    double max_w, double font_size, uint64_t is_mono, uint64_t align)
{
    PangoLayout *layout = h->layout;
    const char *fam = is_mono ? h->mono_font : h->ui_font;

    // Fast reuse check: back-to-back measure->draw or draw->caret hits 100% cache!
    uint64_t kh = 14695981039346656037ull;
    kh = fnv1a_bytes(kh, (const uint8_t *)fam, strlen(fam));
    kh = fnv1a_bytes(kh, (const uint8_t *)&max_w, sizeof(max_w));
    kh = fnv1a_bytes(kh, (const uint8_t *)&font_size, sizeof(font_size));
    kh = fnv1a_bytes(kh, (const uint8_t *)&align, sizeof(align));
    kh = fnv1a_bytes(kh, (const uint8_t *)&text_len, sizeof(text_len));
    kh = fnv1a_bytes(kh, text, text_len);
    kh = fnv1a_bytes(kh, (const uint8_t *)&spans_len, sizeof(spans_len));
    if (spans && spans_len > 0) kh = fnv1a_bytes(kh, spans, spans_len);
    if (h->layout_valid && h->layout_hash == kh) {
        return;
    }
    h->layout_hash = kh;
    h->layout_valid = 1;

    if (!h->cached_desc || h->cached_fsize != font_size || strcmp(h->cached_family, fam) != 0) {
        if (h->cached_desc) pango_font_description_free(h->cached_desc);
        h->cached_desc = pango_font_description_new();
        pango_font_description_set_family(h->cached_desc, fam);
        pango_font_description_set_absolute_size(h->cached_desc, font_size * (double)PANGO_SCALE);
        strncpy(h->cached_family, fam, sizeof(h->cached_family) - 1);
        h->cached_family[sizeof(h->cached_family) - 1] = '\0';
        h->cached_fsize = font_size;
    }
    pango_layout_set_font_description(layout, h->cached_desc);

    if (max_w > 0.0) {
        pango_layout_set_width(layout, (int)(max_w * (double)PANGO_SCALE));
        pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    } else {
        pango_layout_set_width(layout, -1);
    }
    pango_layout_set_spacing(layout, (int)(font_size * 0.24 * (double)PANGO_SCALE));
    PangoAlignment palign = PANGO_ALIGN_LEFT;
    if (align == 1u) palign = PANGO_ALIGN_CENTER;
    else if (align == 2u) palign = PANGO_ALIGN_RIGHT;
    pango_layout_set_alignment(layout, palign);

    pango_layout_set_text(layout, (const char *)text, (int)text_len);

    if (spans && spans_len >= 24u) {
        PangoAttrList *attrs = pango_attr_list_new();
        size_t count = spans_len / 24u;
        for (size_t i = 0; i < count; i++) {
            const uint8_t *rec = spans + i * 24u;
            uint32_t st    = read_u32_le(rec + 0);
            uint32_t en    = read_u32_le(rec + 4);
            uint32_t fg    = read_u32_le(rec + 8);
            uint32_t bg    = read_u32_le(rec + 12);
            uint32_t flags = read_u32_le(rec + 16);
            if (en > text_len) en = (uint32_t)text_len;
            if (st >= en) continue;
            if (flags & MD_SPAN_BOLD) {
                PangoAttribute *a = pango_attr_weight_new(PANGO_WEIGHT_BOLD);
                a->start_index = st; a->end_index = en;
                pango_attr_list_insert(attrs, a);
            } else if (flags & MD_SPAN_SEMIBOLD) {
                PangoAttribute *a = pango_attr_weight_new(PANGO_WEIGHT_SEMIBOLD);
                a->start_index = st; a->end_index = en;
                pango_attr_list_insert(attrs, a);
            }
            if (flags & MD_SPAN_ITALIC) {
                PangoAttribute *a = pango_attr_style_new(PANGO_STYLE_ITALIC);
                a->start_index = st; a->end_index = en;
                pango_attr_list_insert(attrs, a);
            }
            if (flags & MD_SPAN_STRIKE) {
                PangoAttribute *a = pango_attr_strikethrough_new(TRUE);
                a->start_index = st; a->end_index = en;
                pango_attr_list_insert(attrs, a);
            }
            if (flags & MD_SPAN_UNDERLINE) {
                PangoAttribute *a = pango_attr_underline_new(PANGO_UNDERLINE_SINGLE);
                a->start_index = st; a->end_index = en;
                pango_attr_list_insert(attrs, a);
            }
            if (flags & MD_SPAN_MONO) {
                PangoAttribute *a = pango_attr_family_new(h->mono_font);
                a->start_index = st; a->end_index = en;
                pango_attr_list_insert(attrs, a);
            }
            if ((fg & 0xffu) != 0u) {
                uint16_t r16 = (uint16_t)(((fg >> 24) & 0xffu) * 257u);
                uint16_t g16 = (uint16_t)(((fg >> 16) & 0xffu) * 257u);
                uint16_t b16 = (uint16_t)(((fg >> 8)  & 0xffu) * 257u);
                PangoAttribute *a = pango_attr_foreground_new(r16, g16, b16);
                a->start_index = st; a->end_index = en;
                pango_attr_list_insert(attrs, a);
            }
            if ((bg & 0xffu) != 0u) {
                uint16_t r16 = (uint16_t)(((bg >> 24) & 0xffu) * 257u);
                uint16_t g16 = (uint16_t)(((bg >> 16) & 0xffu) * 257u);
                uint16_t b16 = (uint16_t)(((bg >> 8)  & 0xffu) * 257u);
                PangoAttribute *a = pango_attr_background_new(r16, g16, b16);
                a->start_index = st; a->end_index = en;
                pango_attr_list_insert(attrs, a);
                uint16_t a16 = (uint16_t)((bg & 0xffu) * 257u);
                if (a16 < 65535u) {
                    PangoAttribute *aa = pango_attr_background_alpha_new(a16);
                    aa->start_index = st; aa->end_index = en;
                    pango_attr_list_insert(attrs, aa);
                }
            }
        }
        pango_layout_set_attributes(layout, attrs);
        pango_attr_list_unref(attrs);
    } else {
        pango_layout_set_attributes(layout, NULL);
    }
}

void md_host_text_measure(
    uint64_t h_raw,
    const uint8_t *text, size_t text_len,
    const uint8_t *spans, size_t spans_len,
    double max_w, double font_size, uint64_t is_mono, uint64_t align)
{
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->layout) return;
    setup_pango_layout(h, text, text_len, spans, spans_len, max_w, font_size, is_mono, align);
    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(h->layout, &pw, &ph);
    h->last_text_w = (double)pw;
    h->last_text_h = (double)ph;
}

double md_host_text_last_w(uint64_t h_raw) { MdHost *h = (MdHost *)(uintptr_t)h_raw; return h ? h->last_text_w : 0.0; }
double md_host_text_last_h(uint64_t h_raw) { MdHost *h = (MdHost *)(uintptr_t)h_raw; return h ? h->last_text_h : 0.0; }

double md_host_text_draw(
    uint64_t h_raw, double x, double y,
    const uint8_t *text, size_t text_len,
    const uint8_t *spans, size_t spans_len,
    double max_w, double font_size, uint64_t is_mono, uint64_t align, uint32_t base_rgba)
{
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr || !h->layout) return 0.0;
    setup_pango_layout(h, text, text_len, spans, spans_len, max_w, font_size, is_mono, align);
    set_rgba(h->cr, base_rgba);
    cairo_move_to(h->cr, x, y);
    pango_cairo_show_layout(h->cr, h->layout);
    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(h->layout, &pw, &ph);
    h->last_text_w = (double)pw;
    h->last_text_h = (double)ph;
    return (double)ph;
}

uint64_t md_host_text_hit(
    uint64_t h_raw,
    const uint8_t *text, size_t text_len,
    const uint8_t *spans, size_t spans_len,
    double max_w, double font_size, uint64_t is_mono, uint64_t align,
    double rel_x, double rel_y)
{
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->layout || text_len == 0) return 0u;
    setup_pango_layout(h, text, text_len, spans, spans_len, max_w, font_size, is_mono, align);
    int idx = 0, trailing = 0;
    pango_layout_xy_to_index(h->layout, (int)(rel_x * (double)PANGO_SCALE), (int)(rel_y * (double)PANGO_SCALE), &idx, &trailing);
    if (idx < 0) return 0u;
    size_t pos = (size_t)idx;
    while (trailing > 0 && pos < text_len) {
        pos++;
        while (pos < text_len && (text[pos] & 0xc0u) == 0x80u) pos++;
        trailing--;
    }
    return (uint64_t)pos;
}

void md_host_text_caret(
    uint64_t h_raw,
    const uint8_t *text, size_t text_len,
    const uint8_t *spans, size_t spans_len,
    double max_w, double font_size, uint64_t is_mono, uint64_t align,
    uint64_t byte_off)
{
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->layout) return;
    setup_pango_layout(h, text, text_len, spans, spans_len, max_w, font_size, is_mono, align);
    if (byte_off > text_len) byte_off = text_len;
    PangoRectangle pos = {0};
    pango_layout_index_to_pos(h->layout, (int)byte_off, &pos);
    h->last_caret_x = (double)pos.x / (double)PANGO_SCALE;
    h->last_caret_y = (double)pos.y / (double)PANGO_SCALE;
    h->last_caret_h = (double)pos.height / (double)PANGO_SCALE;
    if (h->last_caret_h < font_size) h->last_caret_h = font_size * 1.2;
}

double md_host_caret_x(uint64_t h_raw) { MdHost *h = (MdHost *)(uintptr_t)h_raw; return h ? h->last_caret_x : 0.0; }
double md_host_caret_y(uint64_t h_raw) { MdHost *h = (MdHost *)(uintptr_t)h_raw; return h ? h->last_caret_y : 0.0; }
double md_host_caret_h(uint64_t h_raw) { MdHost *h = (MdHost *)(uintptr_t)h_raw; return h ? h->last_caret_h : 0.0; }

void md_host_draw_glyph_text(uint64_t h_raw, double x, double y, const uint8_t *text, size_t text_len, double font_size, uint64_t is_mono, uint32_t rgba) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !h->cr || !h->layout || !text || text_len == 0) return;
    h->layout_valid = 0;
    PangoFontDescription *desc = pango_font_description_new();
    pango_font_description_set_family(desc, is_mono ? h->mono_font : h->ui_font);
    pango_font_description_set_absolute_size(desc, font_size * (double)PANGO_SCALE);
    pango_layout_set_font_description(h->layout, desc);
    pango_font_description_free(desc);
    pango_layout_set_width(h->layout, -1);
    pango_layout_set_attributes(h->layout, NULL);
    pango_layout_set_text(h->layout, (const char *)text, (int)text_len);
    set_rgba(h->cr, rgba);
    int baseline = pango_layout_get_baseline(h->layout);
    cairo_move_to(h->cr, x, y - (double)baseline / (double)PANGO_SCALE);
    pango_cairo_show_layout(h->cr, h->layout);
}

// ============================================================================
// Clipboard & Primary Selection
// ============================================================================

void md_host_clipboard_set(uint64_t h_raw, const uint8_t *text, size_t text_len, uint64_t primary) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h) return;
    char *copy = malloc(text_len + 1);
    if (!copy) return;
    if (text_len > 0) memcpy(copy, text, text_len);
    copy[text_len] = '\0';

    if (h->window) {
        if (primary) SDL_SetPrimarySelectionText(copy); else SDL_SetClipboardText(copy);
        free(copy);
        return;
    }
    if (primary) {
        free(h->prim_buf);
        h->prim_buf = copy;
        h->prim_len = text_len;
        if (h->wl_psdm && h->wl_psd) {
            if (h->wl_prim_src) zwp_primary_selection_source_v1_destroy(h->wl_prim_src);
            h->wl_prim_src = zwp_primary_selection_device_manager_v1_create_source(h->wl_psdm);
            zwp_primary_selection_source_v1_add_listener(h->wl_prim_src, &prim_src_listener, h);
            zwp_primary_selection_source_v1_offer(h->wl_prim_src, "text/plain;charset=utf-8");
            zwp_primary_selection_source_v1_offer(h->wl_prim_src, "UTF8_STRING");
            zwp_primary_selection_source_v1_offer(h->wl_prim_src, "text/plain");
            zwp_primary_selection_device_v1_set_selection(h->wl_psd, h->wl_prim_src, h->last_serial);
            wl_display_flush(h->wl_disp);
        }
    } else {
        free(h->clip_buf);
        h->clip_buf = copy;
        h->clip_len = text_len;
        if (h->wl_ddm && h->wl_dd) {
            if (h->wl_clip_src) wl_data_source_destroy(h->wl_clip_src);
            h->wl_clip_src = wl_data_device_manager_create_data_source(h->wl_ddm);
            wl_data_source_add_listener(h->wl_clip_src, &clip_src_listener, h);
            wl_data_source_offer(h->wl_clip_src, "text/plain;charset=utf-8");
            wl_data_source_offer(h->wl_clip_src, "UTF8_STRING");
            wl_data_source_offer(h->wl_clip_src, "text/plain");
            wl_data_device_set_selection(h->wl_dd, h->wl_clip_src, h->last_serial);
            wl_display_flush(h->wl_disp);
        }
    }
}

uint64_t md_host_clipboard_get(uint64_t h_raw, uint64_t primary, uint8_t *dst, size_t dst_cap) {
    MdHost *h = (MdHost *)(uintptr_t)h_raw;
    if (!h || !dst || dst_cap == 0) return 0u;
    if (h->window) {
        char *value = primary ? SDL_GetPrimarySelectionText() : SDL_GetClipboardText();
        if (!value) return 0;
        size_t n = strnlen(value, dst_cap);
        memcpy(dst, value, n);
        SDL_free(value);
        return n;
    }
    if (!primary && h->wl_clip_src && h->clip_buf) {
        size_t n = h->clip_len < dst_cap ? h->clip_len : dst_cap;
        memcpy(dst, h->clip_buf, n);
        return (uint64_t)n;
    }
    if (primary && h->wl_prim_src && h->prim_buf) {
        size_t n = h->prim_len < dst_cap ? h->prim_len : dst_cap;
        memcpy(dst, h->prim_buf, n);
        return (uint64_t)n;
    }
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return 0u;
    if (!primary && h->wl_clip_offer) {
        wl_data_offer_receive(h->wl_clip_offer, "text/plain;charset=utf-8", fds[1]);
    } else if (primary && h->wl_prim_offer) {
        zwp_primary_selection_offer_v1_receive(h->wl_prim_offer, "text/plain;charset=utf-8", fds[1]);
    } else {
        close(fds[0]); close(fds[1]);
        const char *fb = primary ? h->prim_buf : h->clip_buf;
        size_t fl = primary ? h->prim_len : h->clip_len;
        if (fb && fl > 0) {
            size_t n = fl < dst_cap ? fl : dst_cap;
            memcpy(dst, fb, n);
            return (uint64_t)n;
        }
        return 0u;
    }
    close(fds[1]);
    if (h->wl_disp) wl_display_flush(h->wl_disp);
    size_t total = 0;
    struct pollfd pfd = { .fd = fds[0], .events = POLLIN };
    while (total < dst_cap && poll(&pfd, 1, 200) > 0) {
        ssize_t n = read(fds[0], dst + total, dst_cap - total);
        if (n <= 0) break;
        total += (size_t)n;
    }
    close(fds[0]);
    return (uint64_t)total;
}

// ============================================================================
// Lazy Fontconfig Family Enumeration, File Stat, Atomic Save, Realpath
// ============================================================================

uint64_t md_host_list_fonts(uint8_t *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return 0u;
    FILE *fp = popen("fc-list : family | sort -uf", "r");
    if (!fp) return 0u;
    size_t written = 0;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        char *comma = strchr(line, ',');
        if (comma) { *comma = '\n'; comma[1] = '\0'; }
        size_t len = strlen(line);
        if (written + len >= dst_cap) break;
        memcpy(dst + written, line, len);
        written += len;
    }
    pclose(fp);
    return (uint64_t)written;
}

uint64_t md_host_file_stat(const uint8_t *path, size_t path_len, uint64_t *out_info, size_t out_len) {
    if (!path || path_len == 0 || path_len >= PATH_MAX || !out_info || out_len < 3u) return 0u;
    char p[PATH_MAX];
    memcpy(p, path, path_len);
    p[path_len] = '\0';
    struct stat st;
    if (stat(p, &st) != 0) {
        out_info[0] = 0u;
        out_info[1] = 0u;
        out_info[2] = 0u;
        return 0u;
    }
    out_info[0] = S_ISDIR(st.st_mode) ? 2u : 1u;
    out_info[1] = (uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec;
    out_info[2] = (uint64_t)st.st_size;
    return 1u;
}

uint64_t md_host_error_text(uint64_t code, uint8_t *dst, size_t cap) {
    const char *message = strerror((int)code);
    size_t n = strlen(message);
    if (n > cap) n = cap;
    memcpy(dst, message, n);
    return n;
}

uint64_t md_host_atomic_write(const uint8_t *path, size_t path_len, const uint8_t *data, size_t data_len, uint64_t no_clobber) {
    if (!path || !path_len) return 4u + EINVAL;
    if (path_len >= PATH_MAX - 64) return 4u + ENAMETOOLONG;
    char p[PATH_MAX];
    memcpy(p, path, path_len);
    p[path_len] = '\0';
    mode_t orig_mode = 0644;
    int has_orig = 0;
    if (no_clobber) {
        struct stat st;
        if (lstat(p, &st) == 0) return 2u; // already exists
    } else {
        struct stat lst;
        if (lstat(p, &lst) == 0) {
            if (S_ISLNK(lst.st_mode) || !S_ISREG(lst.st_mode) || (lst.st_mode & 0222) == 0) {
                return 3u; // symlink or read-only: refuse overwrite, prompt Save As
            }
            orig_mode = lst.st_mode & 0777;
            has_orig = 1;
        }
    }
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.mdeditor.%u.%llu.tmp", p, (unsigned)getpid(), (unsigned long long)(md_host_now_ns() & 0xfffffull));
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, orig_mode);
    if (fd < 0) return 4u + errno;
    int err = 0;
    if (has_orig && fchmod(fd, orig_mode) != 0) err = errno;
    if (!err && !write_all_fd(fd, data, data_len)) err = errno;
    if (!err && fsync(fd) != 0) err = errno;
    if (close(fd) != 0 && !err) err = errno;
    if (err) {
        unlink(tmp);
        return 4u + err;
    }
    if (no_clobber) {
        if (link(tmp, p) != 0) {
            int e = errno;
            unlink(tmp);
            return (e == EEXIST) ? 2u : 4u + e;
        }
        unlink(tmp);
    } else {
        if (rename(tmp, p) != 0) {
            int e = errno;
            unlink(tmp);
            return 4u + e;
        }
    }
    return 1u;
}

uint64_t md_host_realpath(const uint8_t *path, size_t path_len, uint8_t *dst, size_t dst_cap) {
    if (!path || path_len == 0 || path_len >= PATH_MAX || !dst || dst_cap == 0) return 0u;
    char p[PATH_MAX];
    memcpy(p, path, path_len);
    p[path_len] = '\0';
    char resolved[PATH_MAX];
    if (!realpath(p, resolved)) return 0u;
    size_t n = strlen(resolved);
    if (n > dst_cap) n = dst_cap;
    memcpy(dst, resolved, n);
    return (uint64_t)n;
}

// Return packed dimensions and one little-endian delay per uploaded frame.
// Bound aggregate decoded storage as well as the number of frame handles.
uint64_t md_host_decode_extra(uint64_t raw, uint64_t first, const uint8_t *bytes, size_t len,
                              uint8_t *delays, size_t cap) {
    if (!raw || !bytes || len < 8 || !delays || cap < 4) return 0;
    memset(delays, 0, cap);
    if (len >= 12 && !memcmp(bytes, "RIFF", 4) && !memcmp(bytes + 8, "WEBP", 4)) {
        WebPData data = {bytes, len};
        WebPAnimDecoder *dec = WebPAnimDecoderNew(&data, NULL);
        if (!dec) return 0;
        WebPAnimInfo info;
        uint64_t result = 0;
        if (WebPAnimDecoderGetInfo(dec, &info)) {
            uint64_t pixels = (uint64_t)info.canvas_width * info.canvas_height;
            int previous = 0, timestamp;
            uint8_t *frame;
            for (size_t i = 0; pixels && i < cap / 4 && pixels <= IMAGE_LIMIT / (i+1)
                 && WebPAnimDecoderHasMoreFrames(dec); ++i) {
                if (!WebPAnimDecoderGetNext(dec, &frame, &timestamp) ||
                    !md_host_image_upload(raw, first + i, frame, pixels * 4, info.canvas_width, info.canvas_height)) break;
                uint32_t delay = timestamp > previous ? timestamp - previous : 100;
                memcpy(delays + 4*i, &delay, 4);
                previous = timestamp;
                result = ((uint64_t)info.canvas_width << 32) | info.canvas_height;
            }
        }
        WebPAnimDecoderDelete(dec);
        return result;
    }
    const char *type = !memcmp(bytes, "II*\0", 4) || !memcmp(bytes, "MM\0*", 4) ? "tiff" :
                       !memcmp(bytes, "\0\0\1\0", 4) ? "ico" : NULL;
    if (!type) return 0;
    GdkPixbufLoader *loader = gdk_pixbuf_loader_new_with_type(type, NULL);
    if (!loader) return 0;
    gboolean valid = gdk_pixbuf_loader_write(loader, bytes, len, NULL);
    gboolean closed = gdk_pixbuf_loader_close(loader, NULL);
    GdkPixbuf *pix = valid && closed ? gdk_pixbuf_loader_get_pixbuf(loader) : NULL;
    uint64_t result = 0;
    if (pix) {
        int w = gdk_pixbuf_get_width(pix), h = gdk_pixbuf_get_height(pix);
        if (w > 0 && h > 0 && (uint64_t)w*h <= IMAGE_LIMIT) {
            GdkPixbuf *rgba = gdk_pixbuf_add_alpha(pix, FALSE, 0, 0, 0);
            if (rgba && gdk_pixbuf_get_rowstride(rgba) == w*4 &&
                md_host_image_upload(raw, first, gdk_pixbuf_get_pixels(rgba), (size_t)w*h*4, w, h)) {
                result = ((uint64_t)w << 32) | (uint32_t)h;
                delays[0] = 100;
            }
            if (rgba) g_object_unref(rgba);
        }
    }
    g_object_unref(loader);
    return result;
}
