// X11 fallback and optional SDL Wayland backend. SDL owns text input,
// including XIM/IBus composition and the clipboard. All calls run on the UI thread.
static void sdl_size(MdHost *h) {
    int w, height, px, py;
    if (!SDL_GetWindowSize(h->window, &w, &height) ||
        !SDL_GetWindowSizeInPixels(h->window, &px, &py) || w <= 0 || height <= 0) return;
    h->scale = SDL_GetWindowDisplayScale(h->window);
    if (h->scale <= 0) h->scale = 1;
    h->unit = (double)px / w / h->scale;
    h->width = lround(px / h->scale);
    h->height = lround(py / h->scale);
}

static int init_sdl(MdHost *h, const char *title) {
    SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");
    SDL_SetAppMetadata("mdeditor", NULL, "mdeditor");
    if (!SDL_Init(SDL_INIT_VIDEO)) return 0;
    h->window = SDL_CreateWindow(title, h->width, h->height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!h->window) { SDL_Quit(); return 0; }
    SDL_SetWindowMinimumSize(h->window, 320, 240);
    SDL_StartTextInput(h->window);
    sdl_size(h);
    return 1;
}

static uint64_t sdl_mods(SDL_Keymod m) {
    return ((m & SDL_KMOD_SHIFT) ? MD_MOD_SHIFT : 0) | ((m & SDL_KMOD_CTRL) ? MD_MOD_CTRL : 0) |
           ((m & SDL_KMOD_ALT) ? MD_MOD_ALT : 0) | ((m & SDL_KMOD_GUI) ? MD_MOD_SUPER : 0);
}

static void sdl_event(MdHost *h, const SDL_Event *e) {
    MdEvent ev = { .mods = sdl_mods(SDL_GetModState()) };
    switch (e->type) {
    case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED: ev.kind = MD_EV_CLOSE; break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_RESIZED:
        sdl_size(h); ev.kind = MD_EV_RESIZE; break;
    case SDL_EVENT_WINDOW_EXPOSED: ev.kind = MD_EV_REDRAW; break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: case SDL_EVENT_WINDOW_FOCUS_LOST:
        ev.kind = MD_EV_FOCUS; ev.button = e->type == SDL_EVENT_WINDOW_FOCUS_GAINED; break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE: ev.kind = MD_EV_MOUSE_LEAVE; break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
        ev.kind = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN ? MD_EV_MOUSE_DOWN : MD_EV_MOUSE_UP;
        ev.button = e->button.button; ev.clicks = e->button.clicks;
        ev.x = e->button.x * h->unit; ev.y = e->button.y * h->unit; break;
    case SDL_EVENT_MOUSE_MOTION:
        ev.kind = MD_EV_MOUSE_MOVE;
        ev.x = e->motion.x * h->unit; ev.y = e->motion.y * h->unit; break;
    case SDL_EVENT_MOUSE_WHEEL:
        ev.kind = MD_EV_WHEEL;
        ev.dx = e->wheel.x; ev.dy = -e->wheel.y;
        if (e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) { ev.dx *= -1; ev.dy *= -1; }
        break;
    case SDL_EVENT_DROP_FILE:
        if (e->drop.data) host_push_text_event(h, MD_EV_DROP_PATH, e->drop.data, strlen(e->drop.data));
        return;
    case SDL_EVENT_TEXT_EDITING:
        snprintf(h->preedit, sizeof(h->preedit), "%s", e->edit.text ? e->edit.text : "");
        ev.kind = MD_EV_REDRAW; break;
    case SDL_EVENT_TEXT_INPUT:
        h->preedit[0] = 0;
        if (!e->text.text || !*e->text.text) return;
        ev.kind = MD_EV_KEY_DOWN;
        ev.mods &= MD_MOD_SHIFT;
        ev.text = strdup(e->text.text);
        if (!ev.text) return;
        ev.text_len = strlen(ev.text);
        // Some XIM servers commit the unshifted ASCII key even with Shift held.
        // Only repair a matching single-byte commit using the active keyboard layout.
        if (ev.text_len == 1) {
            if ((unsigned char)ev.text[0] == h->plain_key && h->shifted_key >= 32 && h->shifted_key < 127)
                ev.text[0] = (char)h->shifted_key;
            ev.key[0] = g_ascii_tolower(ev.text[0]);
        }
        h->plain_key = h->shifted_key = 0;
        break;
    case SDL_EVENT_KEY_DOWN: {
        SDL_Keycode k = e->key.key;
        ev.mods = sdl_mods(e->key.mod);
        h->plain_key = h->shifted_key = 0;
        if ((e->key.mod & SDL_KMOD_SHIFT) && !(e->key.mod & (SDL_KMOD_MODE | SDL_KMOD_CAPS)) && !*h->preedit) {
            h->plain_key = k;
            h->shifted_key = SDL_GetKeyFromScancode(e->key.scancode, e->key.mod, false);
        }
        if (k >= 32 && k != SDLK_DELETE && k < 0x110000 &&
            (!(ev.mods & (MD_MOD_CTRL | MD_MOD_ALT | MD_MOD_SUPER)) || (e->key.mod & SDL_KMOD_MODE))) return;
        ev.kind = MD_EV_KEY_DOWN;
        switch (k) {
        case SDLK_KP_ENTER: case SDLK_RETURN: strcpy(ev.key, "Return"); break;
        case SDLK_PAGEUP: strcpy(ev.key, "PageUp"); break;
        case SDLK_PAGEDOWN: strcpy(ev.key, "PageDown"); break;
        default:
            if (k >= 32 && k < 127) ev.key[0] = g_ascii_tolower(k);
            else if ((e->key.scancode >= SDL_SCANCODE_LCTRL && e->key.scancode <= SDL_SCANCODE_RGUI)) return;
            else snprintf(ev.key, sizeof(ev.key), "%s", SDL_GetKeyName(k));
        }
        break;
    }
    default: return;
    }
    host_push_event(h, ev);
}

static void sdl_present(MdHost *h) {
    SDL_Surface *dest = SDL_GetWindowSurface(h->window);
    if (!dest) return;
    SDL_Surface *src = SDL_CreateSurfaceFrom(cairo_image_surface_get_width(h->draw_surf),
        cairo_image_surface_get_height(h->draw_surf), SDL_PIXELFORMAT_XRGB8888,
        cairo_image_surface_get_data(h->draw_surf), cairo_image_surface_get_stride(h->draw_surf));
    if (!src) return;
    SDL_BlitSurfaceScaled(src, NULL, dest, NULL, SDL_SCALEMODE_NEAREST);
    SDL_DestroySurface(src);
    SDL_UpdateWindowSurface(h->window);
}
