# mdeditor-blood

A native Linux desktop Markdown viewer and live editor ported from `mdeditor-rs` (v0.4.2) to **[Blood](https://anomaly.dev)** — omitting PDF export by design, with equal or better performance across cold startup, warm single-instance IPC, CLI latency, and binary size.

## Architecture

- **`core/` (`mdcore`)** — Pure Blood, zero-capability (`caps: []`), zero-FFI domain engine:
  - SIMD-accelerated GFM Markdown parsing (`md.EventStream`) with YAML/TOML front-matter stripping, footnote extraction, GFM callouts (`[!NOTE]`–`[!CAUTION]`), GitHub-compatible deduplicated heading slugs, inline `$...$` LaTeX (protected from CommonMark emphasis), display `$$...$$` / ```` ```math ```` blocks (`math.tex`), and ```` ```mermaid ```` diagrams (`mermaid`).
  - Hand-written syntax highlighter covering 30+ languages (Blood, Rust, C/C++, Go, Python, JS/TS, Shell, SQL, JSON, YAML/TOML, Diff, HTML/XML, CSS, Zig, Nix, Haskell, Elixir, etc.).
  - Virtualized row model (`Rows`) with content-hash scroll remapping on reload/edit, UTF-8 `Buffer` with coalesced undo/redo, live in-place delimiter hiding (`DisplayText`), `EditableTable` (cell navigation, rectangular selection, Markdown/TSV paste, drag reorder), full Vim modal engine, image path completion, smooth scroll physics, and JSON settings (`~/.config/mdeditor/settings.json`).
- **`app/` (`mdeditor`)** — Native Linux Wayland and X11 + Cairo/Pango desktop application:
  - Thin C23 Wayland host (`app/native/host_linux.c`) with `xdg-shell`, `xdg-decoration`, quad-buffered opaque `wl_shm` + `wl_surface.frame` vsync pacing, `wl_pointer` v8 (`axis_value120` + touchpad fling), `xkbcommon` keyboard + compose + repeat, clipboard & primary selection, drag-and-drop, native XDG Desktop Portal file dialogs (via GIO, with `zenity`/`kdialog` fallback), non-blocking async remote image fetches, and single-instance Unix socket IPC (`mdeditor-blood-2.sock`).
  - Native Wayland fractional scaling, text input and activation protocols, SDL3 X11 fallback, and desktop color-scheme tracking via GIO.
  - Pure Cairo vector rendering for `math.tex` display formulas, the original 13 Mermaid diagram types (`flowchart`, `graph`, `sequenceDiagram`, `classDiagram`, `stateDiagram`/`stateDiagram-v2`, `erDiagram`, `gantt`, `pie`, `mindmap`, `journey`, `gitGraph`, `timeline`, `quadrantChart`), checkboxes, bullets, table drag handles, and toolbar icons; local + async HTTP(S) image cache supporting PNG, JPEG, WebP, BMP, QOI, PPM, SVG, TIFF, ICO, animated WebP and animated GIFs.
  - **No PDF export** (omitted intentionally).

Additional Mermaid support includes XY charts, Sankey flows, basic C4 relationships, compound states, sequence actors and activations, and hex class colors. See [feature parity](FEATURE-PARITY.md) for limitations.

## Build & Run

Linux builds need SDL3, Cairo, GLib/GIO, Pango, Wayland, xkbcommon, libcurl, GdkPixbuf and libwebpdemux development files. TIFF and ICO support uses the installed GdkPixbuf loaders. Generated Wayland protocol bindings and Unicode tables are checked in. To refresh the Unicode tables with local ICU, run `python3 tools/unicode_tables.py`. Set `MDVIEW_SDL=1` to prefer the SDL backend. The benchmarks below predate these changes.

```bash
# Typecheck workspace
blood check

# Run unit tests
blood test core/

# Build optimized release binary
blood build --opt 3 --lto thin mdeditor.main -o target/mdeditor

# Launch
./target/mdeditor examples/demo.md
./target/mdeditor -n examples/demo.md   # separate instance
```

### Environment Variables

- `MDVIEW_TRACE_STARTUP=1|quit` — print time to first frame on stderr (and exit immediately when `quit`)
- `MDVIEW_HEADLESS=1` — run offscreen without a Wayland display
- `MDVIEW_DUMP_PNG=/path/out.png` — capture the first rendered frame to PNG
- `MDVIEW_FONT` / `MDVIEW_MONO_FONT` — override UI or monospace font family

## Keybindings

- `Ctrl+N` new tab · `Ctrl+O` open · `Ctrl+S` save · `Ctrl+Shift+S` save as · `Ctrl+W` close tab · `Ctrl+Q` quit
- `Ctrl+E` toggle Preview / Source · `Ctrl+R` / `F5` reload · `Ctrl+,` settings
- `Ctrl+Tab` / `Ctrl+Shift+Tab` / `Ctrl+1`–`Ctrl+9` / `Ctrl+0` switch tabs
- `Ctrl++` / `Ctrl+-` / `Ctrl+Wheel` zoom (50%–200%)
- `Ctrl+B` bold · `Ctrl+I` italic · `Ctrl+K` link · `Ctrl+Z` / `Ctrl+Shift+Z` undo/redo · `Esc` commit live block / clear selection
- Optional Vim mode (toggle in Settings): Normal, Insert, Replace, Visual (Char/Line/Block), and `:w` / `:q` / `:wq` / `:q!` / `:N` / `:sort` / `:s/old/new/g`.

## Benchmarks vs `mdeditor-rs` (Linux Wayland)

Measured interleaved on the same machine (`WAYLAND_DISPLAY=wayland-1`, `mdeditor-blood` built with `--opt 3 --lto thin` vs `mdeditor-rs` `--release`):

| Metric | `mdeditor-blood` | `mdeditor-rs` | Speedup / Ratio |
|---|---:|---:|---:|
| `--help` latency (21 runs, median) | **1.72 ms** | 3.56 ms | **2.07× faster** |
| Warm single-instance IPC (15 runs, median) | **1.03 ms** | 2.62 ms | **2.55× faster** |
| Cold start `demo.md` first frame (15 runs, median) | **50.88 ms** (min 30.13 ms) | 55.02 ms (min 43.61 ms) | **1.08× faster** |
| Cold start `demo.md` wall clock (15 runs, median) | **53.51 ms** (min 32.91 ms) | 76.90 ms (min 63.90 ms) | **1.44× faster** |
| Cold start 66 KiB doc first frame (15 runs, median) | **49.78 ms** (min 29.35 ms) | 53.42 ms (min 43.84 ms) | **1.07× faster** |
| Cold start 66 KiB doc wall clock (15 runs, median) | **53.00 ms** (min 31.67 ms) | 73.91 ms (min 63.95 ms) | **1.39× faster** |
| Release binary size (shared libs) | **5.1 MiB** (8 libs) | 30.64 MiB (11 libs) | **6.0× smaller** |
