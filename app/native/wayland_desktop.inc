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

static void input_enter(void *data, struct zwp_text_input_v3 *input, struct wl_surface *surface) {
    MdHost *h = data;
    if (surface != h->wl_surf) return;
    h->ime_focused = true;
    zwp_text_input_v3_enable(input);
    zwp_text_input_v3_set_content_type(input, ZWP_TEXT_INPUT_V3_CONTENT_HINT_MULTILINE,
                                       ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
    zwp_text_input_v3_set_cursor_rectangle(input, h->ime_area.x, h->ime_area.y, 2, h->ime_area.h);
    zwp_text_input_v3_commit(input);
}

static void input_leave(void *data, struct zwp_text_input_v3 *input, struct wl_surface *surface) {
    MdHost *h = data;
    h->ime_focused = false;
    h->preedit[0] = h->marked[0] = h->commit_text[0] = 0;
    host_push_event(h, (MdEvent){.kind = MD_EV_REDRAW});
}

static void input_mark(void *data, struct zwp_text_input_v3 *input, const char *text, int32_t start, int32_t end) {
    MdHost *h = data;
    snprintf(h->marked, sizeof(h->marked), "%s", text ? text : "");
}

static void input_commit(void *data, struct zwp_text_input_v3 *input, const char *text) {
    MdHost *h = data;
    snprintf(h->commit_text, sizeof(h->commit_text), "%s", text ? text : "");
}

static void input_delete(void *data, struct zwp_text_input_v3 *input, uint32_t before, uint32_t after) {
    // No surrounding text advertised, so there is no surrounding range to remove.
}

static void input_done(void *data, struct zwp_text_input_v3 *input, uint32_t serial) {
    MdHost *h = data;
    if (!h->ime_focused) return;
    strcpy(h->preedit, h->marked);
    h->marked[0] = 0;
    if (*h->commit_text) {
        host_push_text_event(h, MD_EV_KEY_DOWN, h->commit_text, strlen(h->commit_text));
        h->commit_text[0] = 0;
    }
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
    }
}
