static void scale_changed(void *data, struct wp_fractional_scale_v1 *obj, uint32_t value) {
    MdHost *h = data;
    if (!value || value > 960 || h->scale == value / 120.0) return;
    h->scale = value / 120.0;
    host_push_event(h, (MdEvent){.kind = MD_EV_RESIZE});
}
static const struct wp_fractional_scale_v1_listener scale_listener = { .preferred_scale = scale_changed };

static void activation_ready(void *data, struct xdg_activation_token_v1 *token, const char *value) {
    MdHost *h = data;
    xdg_activation_v1_activate(h->activation, value, h->wl_surf);
    xdg_activation_token_v1_destroy(token);
}
static const struct xdg_activation_token_v1_listener activation_listener = { .done = activation_ready };

static void raise_window(MdHost *h) {
    if (h->window) { SDL_RaiseWindow(h->window); return; }
    if (!h->activation || !h->wl_surf) return;
    struct xdg_activation_token_v1 *token = xdg_activation_v1_get_activation_token(h->activation);
    xdg_activation_token_v1_add_listener(token, &activation_listener, h);
    xdg_activation_token_v1_set_app_id(token, "mdeditor");
    xdg_activation_token_v1_commit(token);
    wl_display_flush(h->wl_disp);
}

static void send_context(MdHost *h) {
    zwp_text_input_v3_set_surrounding_text(h->input, h->surrounding, h->ime_cursor, h->ime_anchor);
}

uint64_t md_host_input_context(uint64_t raw, const uint8_t *text, size_t len,
                               uint64_t cursor, uint64_t anchor, uint64_t tab, uint64_t offset) {
    MdHost *h = (MdHost *)(uintptr_t)raw;
    if (!h || !h->input) return 0;
    if (len > 4000 || cursor > len || anchor > len || (len && memchr(text, 0, len))) {
        len = cursor = anchor = tab = offset = 0;
    }
    if (h->ime_tab != tab || h->ime_offset != offset || h->ime_cursor != cursor ||
        h->ime_anchor != anchor || strlen(h->surrounding) != len ||
        (len && memcmp(h->surrounding, text, len))) {
        if (len) memcpy(h->surrounding, text, len);
        h->surrounding[len] = 0;
        h->ime_tab = tab;
        h->ime_offset = offset;
        h->ime_cursor = cursor;
        h->ime_anchor = anchor;
        h->ime_generation++;
        if (h->ime_focused) {
            send_context(h);
            zwp_text_input_v3_commit(h->input);
            h->ime_serial++;
        }
    }
    return h->ime_generation;
}

static void input_enter(void *data, struct zwp_text_input_v3 *input, struct wl_surface *surface) {
    MdHost *h = data;
    if (surface != h->wl_surf) return;
    h->ime_focused = true;
    zwp_text_input_v3_enable(input);
    zwp_text_input_v3_set_content_type(input, ZWP_TEXT_INPUT_V3_CONTENT_HINT_MULTILINE,
                                       ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
    zwp_text_input_v3_set_cursor_rectangle(input, h->ime_area.x, h->ime_area.y, 2, h->ime_area.h);
    send_context(h);
    zwp_text_input_v3_commit(input);
    h->ime_serial++;
}

static void input_leave(void *data, struct zwp_text_input_v3 *input, struct wl_surface *surface) {
    MdHost *h = data;
    h->ime_focused = false;
    h->ime_generation++;
    h->ime_before = h->ime_after = 0;
    h->ime_committed = false;
    h->preedit[0] = h->marked[0] = h->commit_text[0] = 0;
    host_push_event(h, (MdEvent){.kind = MD_EV_REDRAW});
}

static void input_mark(void *data, struct zwp_text_input_v3 *input, const char *text, int32_t start, int32_t end) {
    MdHost *h = data;
    snprintf(h->marked, sizeof(h->marked), "%s", text ? text : "");
}

static void input_commit(void *data, struct zwp_text_input_v3 *input, const char *text) {
    MdHost *h = data;
    h->ime_committed = true;
    snprintf(h->commit_text, sizeof(h->commit_text), "%s", text ? text : "");
}

static void input_delete(void *data, struct zwp_text_input_v3 *input, uint32_t before, uint32_t after) {
    MdHost *h = data;
    h->ime_before = before;
    h->ime_after = after;
}

static void input_done(void *data, struct zwp_text_input_v3 *input, uint32_t serial) {
    MdHost *h = data;
    if (!h->ime_focused) return;
    strcpy(h->preedit, h->marked);
    h->marked[0] = 0;
    if (h->ime_before || h->ime_after) {
        // Never apply byte offsets to a newer surrounding-text snapshot.
        if (serial == h->ime_serial && h->ime_tab) {
            MdEvent ev = { .kind = MD_EV_INPUT_EDIT, .mods = h->ime_generation,
                .button = h->ime_before, .clicks = h->ime_after, .precise = h->ime_committed };
            ev.text_len = strlen(h->commit_text);
            ev.text = strdup(h->commit_text);
            if (ev.text) host_push_event(h, ev);
        }
    } else if (*h->commit_text) {
        host_push_text_event(h, MD_EV_KEY_DOWN, h->commit_text, strlen(h->commit_text));
    }
    h->commit_text[0] = 0;
    h->ime_before = h->ime_after = 0;
    h->ime_committed = false;
    host_push_event(h, (MdEvent){.kind = MD_EV_REDRAW});
}

static const struct zwp_text_input_v3_listener input_listener = {
    .enter = input_enter, .leave = input_leave, .preedit_string = input_mark,
    .commit_string = input_commit, .delete_surrounding_text = input_delete, .done = input_done
};

void md_host_input_area(uint64_t raw, double x, double y, double height) {
    MdHost *h = (MdHost *)(uintptr_t)raw;
    if (!h) return;
    double unit = h->window ? h->unit : 1.0;
    SDL_Rect rect = {lround(x / unit), lround(y / unit), 2, lround(height / unit)};
    if (rect.x == h->ime_area.x && rect.y == h->ime_area.y && rect.h == h->ime_area.h) return;
    h->ime_area = rect;
    if (h->window) SDL_SetTextInputArea(h->window, &rect, 0);
    if (h->ime_focused) {
        zwp_text_input_v3_set_cursor_rectangle(h->input, rect.x, rect.y, 2, rect.h);
        zwp_text_input_v3_commit(h->input);
        h->ime_serial++;
    }
}
