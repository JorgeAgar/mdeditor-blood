#pragma once
#include <stdint.h>
#include <stddef.h>

// Event kinds returned by md_host_poll_event
#define MD_EV_NONE         0u
#define MD_EV_CLOSE        1u
#define MD_EV_RESIZE       2u
#define MD_EV_REDRAW       3u
#define MD_EV_MOUSE_DOWN   4u
#define MD_EV_MOUSE_UP     5u
#define MD_EV_MOUSE_MOVE   6u
#define MD_EV_WHEEL        7u
#define MD_EV_AXIS_STOP    8u
#define MD_EV_KEY_DOWN     9u
#define MD_EV_IPC_PATH     10u
#define MD_EV_DROP_PATH    11u
#define MD_EV_DIALOG_OPEN  12u
#define MD_EV_DIALOG_SAVE  13u
#define MD_EV_THEME_CHANGE 14u
#define MD_EV_FOCUS        15u
#define MD_EV_INPUT_EDIT   17u
#define MD_EV_MOUSE_LEAVE  16u

// Modifier bits
#define MD_MOD_SHIFT  1u
#define MD_MOD_CTRL   2u
#define MD_MOD_ALT    4u
#define MD_MOD_SUPER  8u

// Mouse buttons
#define MD_BTN_LEFT   1u
#define MD_BTN_MIDDLE 2u
#define MD_BTN_RIGHT  3u

// Cursor shapes
#define MD_CUR_DEFAULT  0u
#define MD_CUR_TEXT     1u
#define MD_CUR_POINTER  2u
#define MD_CUR_GRAB     3u
#define MD_CUR_GRABBING 4u

// Rich text span wire record (24 bytes, packed little-endian u32/u8 array from Blood):
// [start: u32, end: u32, fg_rgba: u32, bg_rgba: u32, flags: u32, pad: u32]
// flags: bit0=bold, bit1=italic, bit2=strike, bit3=underline, bit4=mono
#define MD_SPAN_BOLD      1u
#define MD_SPAN_ITALIC    2u
#define MD_SPAN_STRIKE    4u
#define MD_SPAN_UNDERLINE 8u
#define MD_SPAN_MONO      16u
#define MD_SPAN_SEMIBOLD  32u

uint64_t md_host_input_context(uint64_t raw, const uint8_t *text, size_t len, uint64_t cursor, uint64_t anchor, uint64_t tab, uint64_t offset);
void md_host_input_area(uint64_t raw, double x, double y, double height);

// Lifecycle & timing
uint64_t md_host_now_ns(void);
uint64_t md_host_open(uint64_t w, uint64_t h, const uint8_t *title, size_t title_len, uint64_t headless);
void     md_host_close(uint64_t h);
void     md_host_set_title(uint64_t h, const uint8_t *title, size_t title_len);
void     md_host_set_cursor(uint64_t h, uint64_t kind);
uint64_t md_host_width(uint64_t h);
uint64_t md_host_height(uint64_t h);
double   md_host_scale(uint64_t h);
uint64_t md_host_system_dark(void);
void     md_host_open_url(const uint8_t *url, size_t url_len);

// Events (polling fills internal current event slot; getters read fields without struct ABI issues)
uint64_t md_host_poll_event(uint64_t h, uint64_t wait_ms);
uint64_t md_host_ev_mods(uint64_t h);
uint64_t md_host_ev_button(uint64_t h);
uint64_t md_host_ev_clicks(uint64_t h);
double   md_host_ev_x(uint64_t h);
double   md_host_ev_y(uint64_t h);
double   md_host_ev_dx(uint64_t h);
double   md_host_ev_dy(uint64_t h);
uint64_t md_host_ev_precise(uint64_t h);
uint64_t md_host_ev_key(uint64_t h, uint8_t *dst, size_t dst_cap);
uint64_t md_host_ev_text(uint64_t h, uint8_t *dst, size_t dst_cap);

// Frame & 2D drawing
uint64_t md_host_begin_frame(uint64_t h, uint32_t bg_rgba);
void     md_host_end_frame(uint64_t h);
uint64_t md_host_save_png(uint64_t h, const uint8_t *path, size_t path_len);
void     md_host_clip_push(uint64_t h, double x, double y, double w, double hp);
void     md_host_clip_pop(uint64_t h);
void     md_host_fill_rect(uint64_t h, double x, double y, double w, double hp, double r, uint32_t rgba);
void     md_host_stroke_rect(uint64_t h, double x, double y, double w, double hp, double r, double lw, uint32_t rgba);
void     md_host_draw_line(uint64_t h, double x0, double y0, double x1, double y1, double lw, uint32_t rgba, double dash);
void     md_host_draw_quad_bezier(uint64_t h, double x0, double y0, double cx, double cy, double x1, double y1, double lw, uint32_t rgba, double dash);
void     md_host_draw_arc(uint64_t h, double cx, double cy, double rad, double a0, double a1, double lw, uint32_t rgba);
void     md_host_fill_tri(uint64_t h, double x0, double y0, double x1, double y1, double x2, double y2, uint32_t rgba);
void     md_host_fill_circle(uint64_t h, double cx, double cy, double rx, double ry, uint32_t rgba);
void     md_host_stroke_circle(uint64_t h, double cx, double cy, double rx, double ry, double lw, uint32_t rgba, double dash);
void     md_host_fill_wedge(uint64_t h, double cx, double cy, double rad, double a0, double a1, uint32_t rgba);

// Images
uint64_t md_host_image_upload(uint64_t h, uint64_t id, const uint8_t *rgba, size_t rgba_len, uint64_t w, uint64_t hp);
void     md_host_image_draw(uint64_t h, uint64_t id, double x, double y, double w, double hp);
void     md_host_image_free(uint64_t h, uint64_t id);

// Rich Text (PangoCairo)
void     md_host_set_fonts(uint64_t h, const uint8_t *ui, size_t ui_len, const uint8_t *mono, size_t mono_len);
void     md_host_text_measure(
             uint64_t h,
             const uint8_t *text, size_t text_len,
             const uint8_t *spans, size_t spans_len,
             double max_w, double font_size, uint64_t is_mono, uint64_t align);
double   md_host_text_last_w(uint64_t h);
double   md_host_text_last_h(uint64_t h);
double   md_host_text_draw(
             uint64_t h, double x, double y,
             const uint8_t *text, size_t text_len,
             const uint8_t *spans, size_t spans_len,
             double max_w, double font_size, uint64_t is_mono, uint64_t align, uint32_t base_rgba);
uint64_t md_host_text_hit(
             uint64_t h,
             const uint8_t *text, size_t text_len,
             const uint8_t *spans, size_t spans_len,
             double max_w, double font_size, uint64_t is_mono, uint64_t align,
             double rel_x, double rel_y);
void     md_host_text_caret(
             uint64_t h,
             const uint8_t *text, size_t text_len,
             const uint8_t *spans, size_t spans_len,
             double max_w, double font_size, uint64_t is_mono, uint64_t align,
             uint64_t byte_off);
double   md_host_caret_x(uint64_t h);
double   md_host_caret_y(uint64_t h);
double   md_host_caret_h(uint64_t h);
void     md_host_draw_glyph_text(uint64_t h, double x, double y, const uint8_t *text, size_t text_len, double font_size, uint64_t is_mono, uint32_t rgba);

// Clipboard & primary selection
void     md_host_clipboard_set(uint64_t h, const uint8_t *text, size_t text_len, uint64_t primary);
uint64_t md_host_clipboard_get(uint64_t h, uint64_t primary, uint8_t *dst, size_t dst_cap);

// Single-instance Unix socket IPC (callable BEFORE md_host_open!)
uint64_t md_host_get_uid(void);
uint64_t md_host_ipc_try_send(const uint8_t *dir, size_t dir_len, const uint8_t *msg, size_t msg_len);
uint64_t md_host_ipc_bind(const uint8_t *dir, size_t dir_len);
void     md_host_ipc_attach(uint64_t h, uint64_t ipc_handle);
void     md_host_ipc_close(uint64_t ipc_handle);

// Native dialogs, font listing, file stats & atomic save
void     md_host_dialog_open(uint64_t h, const uint8_t *start_dir, size_t dir_len);
void     md_host_dialog_save(uint64_t h, const uint8_t *start_dir, size_t dir_len, const uint8_t *default_name, size_t name_len);
uint64_t md_host_fetch_url_async(uint64_t h, const uint8_t *url, size_t url_len);
uint64_t md_host_fetch_poll(uint64_t h, const uint8_t *url, size_t url_len, uint8_t *dst, size_t dst_cap);
uint64_t md_host_list_fonts(uint8_t *dst, size_t dst_cap);
uint64_t md_host_file_stat(const uint8_t *path, size_t path_len, uint64_t *out_info, size_t out_len);
uint64_t md_host_error_text(uint64_t code, uint8_t *dst, size_t cap);
// 1 success, 2 collision, 3 protected destination, 4 + errno on OS failure.
uint64_t md_host_atomic_write(const uint8_t *path, size_t path_len, const uint8_t *data, size_t data_len, uint64_t no_clobber);
uint64_t md_host_realpath(const uint8_t *path, size_t path_len, uint8_t *dst, size_t dst_cap);
uint64_t md_host_decode_extra(uint64_t raw, uint64_t first, const uint8_t *bytes, size_t len,
                              uint8_t *delays, size_t cap);
uint64_t md_host_take_download(uint64_t raw, const uint8_t *url, size_t len, uint64_t id);
