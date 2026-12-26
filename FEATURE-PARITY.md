# mdeditor-rs and mdeditor-blood feature inventory

## Implementation update

The comparison below records the original baseline. The following notes supersede the corresponding gaps. Code coverage and hands-on verification are listed separately.

**Verified in an isolated X11 session** — startup deduplication, opening Settings, switching modes, double-clicking “word” in “First word here.” and replacing only that word, preserving an invalid UTF-8 file byte for byte after attempted editing, and refusing to recreate a deleted original on Save. A native Wayland first frame and all nine offscreen fixture first frames also succeeded.

**Covered by core regression tests** — grapheme navigation, nested task toggling and undo, formatted selection endpoints, Unicode heading slugs, footnote ordering, shortcut migration, class colors, sequence numbering, basic XY, Sankey and C4 rendering, and rejection of cyclic Sankey input.

**Implemented with further interaction checks needed** — wrapped-line movement, unchanged mode round trips, nested tables, active cell resizing and links, retaining the table column, Vim reset and rebound reload, scroll clamping and bottom pinning, tab panning, wrapped tooltips, numbered shortcuts and gear dispatch, portal theme changes, automatic font choice, last directory, save flush errors, failed reload cleanup, graphics panning, Rust literals, image fallback links, Wayland activation, fractional scaling and IME preedit/commit. Compositor behavior, multiple monitors and real IME sessions need hands-on validation.

**Second implementation pass**

- A windowed test closed an open Rust fence, pressed Enter, inserted prose and saved. The original heading and list stayed outside the fence. Another inserted a line into a quoted Rust block and verified the quote prefix on disk. Nested code has separate source ranges, copy controls and horizontal offsets.
- Vim now uses visible text for word motions inside a formatted fragment, walks adjacent table cells, draws nested relative numbers, and intersects visual ranges with cell content for yank, delete and change. The regression suite covers cross-cell deletion and single-step undo.
- Unicode footnote matching uses case folding, including multi-character folds. Uppercase Unicode heading anchors are normalized before lookup. Failed reads include the I/O error kind.
- Compound state diagrams now render child graphs with their own transitions. Inline TeX maps calligraphic, bold, sans and monospace alphabets, and display math attempts native typesetting before compatibility substitutions.
- Remote images use libcurl directly. Completed downloads release their slots, and PNG/JPEG decoding runs on the download thread. A local HTTP test displayed the expected 64 × 64 PNG. Local ICO, TIFF and animated WebP samples rendered their first frame. GIF and WebP decoding now use memory and frame budgets.

**Third implementation pass**

- Preview selection now uses paragraph source ranges and matches individual lines in multiline quotes. Tests cover repeated text in nested lists and quoted paragraphs.
- Reload compares block content independently of source offsets. Regression tests cover insertions before paragraphs, lists, quotes and code fences. Long code chunks and table rows now have separate height estimates.
- Resizing retains measured heights for remeasurement as rows enter view. Zoom scales the cached layout and scroll positions. Both views clamp scrolling to the available height. An unchanged mode round trip restores the live editor, including its table cell and grid selection. Exact cell restoration still needs a windowed test.
- All nine Markdown fixtures rendered offscreen. The Wayland startup check and isolated X11 checks for fenced editing, quoted code, word replacement, save safeguards and remote PNG display passed. In the large code fixture, inserting a paragraph at the top and pressing F5 left the sampled 750 × 560 viewport region pixel-identical.

**Fourth implementation pass**

- Native Wayland now supplies up to 4,000 bytes of UTF-8 context in Source and ordinary live Preview edits. Deletion plus replacement is a single undo step. The editor rejects stale context, out-of-range requests and split characters. Core tests cover these byte boundaries, selection direction and undo. A native callback test checked combined edits and stale serials.
- File reads show Linux messages for common error categories and known OS codes. Atomic saves preserve errors from permission changes, writes, flushes, close and final replacement. A native test verified the error for a destination under a non-directory.
- All 33 core tests passed. All nine fixtures rendered offscreen, native Wayland startup succeeded and X11 editing, save safeguards and reload checks passed.

**Remaining differences**

- Selection mapping refuses ambiguous source ranges. Mixed quote/list prefixes, movement through blank lines around fences and exact position restoration need more coverage.
- Vim counts across multiple formatted blocks, Visual Block column alignment and operator-pending motions still need comparison. Cell navigation uses displayed byte offsets. Scroll anchoring does not yet preserve every pending movement.
- Non-UTF-8 Linux filenames are not round-tripped. Some read errors are normalized by the runtime. Wayland surrounding-text edits still need a real IME session and exclude table cells, virtual trailing lines and selections over 4,000 bytes.
- Nested footnote definitions and advanced Rust lexical cases still need comparison. Diagram support covers a subset of Mermaid syntax. C4 uses flowchart layout, flowchart class styling uses the built-in Mermaid layout, and advanced layout and TeX fidelity remain incomplete. Diagram and equation layout, local image decoding and several remote formats still run on the UI thread. Remote downloads have a 64 MiB limit and a 60-second timeout.
- Windows and macOS backends remain outstanding.

## Original comparison

The reference is `/home/jorge/.local/bin/mdeditor` from `PATH`. Its Settings panel showed **v0.4.2**. The comparison target is this checkout at `ed43c51`, using `./target/mdeditor` (**v0.4.2-blood**). I also read the Rust source at tag `v0.4.2` (`4ce2a66`). The newer Rust checkout and its PDF export are outside this baseline. [Rust v0.4.2 source](https://github.com/JorgeAgar/mdeditor-rs/tree/v0.4.2)

**Observed** means I reproduced or saw the difference in the running apps. **Source** means I traced the relevant execution path in both versions. **Dependency** means the capability is enabled by the Rust rendering stack and I spot-checked examples in the installed binary. The inventory covers documented features and the user-facing behavior I could establish from the source and runtime checks. Arbitrary Markdown inputs, physical touchpads, IMEs, and cross-platform desktops were outside the live checks.

Three differences can change the wrong data during ordinary editing. Blood can insert at the start of a block when replacing selected Preview text, toggle the parent of a nested checkbox, or save replacement characters over invalid UTF-8. The broadest feature gaps are Mermaid coverage, horizontal navigation for graphics and tabs, and native platform input.

## Rust behaviors missing or incomplete in Blood

### Editing and text input

| Behavior | Difference | Evidence |
| --- | --- | --- |
| Replace a rendered selection in Preview | Rust maps a selection back to the original Markdown, including the clicked occurrence of repeated text. If the mapping is ambiguous, Rust guards the edit. Blood clears the rendered selection when starting to type or paste and puts the caret at the top visible block. Selecting the second `target` with a double click and typing replaced that word in Rust and inserted at the start of the first paragraph in Blood. Cut has the same missing mapping. | Observed and source |
| Edit only valid UTF-8 | Rust shows a lossy Preview and refuses to enter editing when the file contains invalid UTF-8. Blood opens Source with replacement characters and can save those lossy bytes back over the original. | Observed mode behavior, source save path |
| Grapheme-aware caret, deletion, and Vim | Rust treats flags, combining marks, and joined emoji as single characters for editing. Blood advances or deletes a Unicode scalar at a time. Backspace after `a🇨🇴` saved `a` in Rust and left the first regional indicator in Blood. The same distinction affects tab-title truncation and Vim block columns. | Observed deletion, source for the other paths |
| Platform IME input | Rust registers an input handler for marked text, candidate placement, composition and commit, including in live Preview and table cells. Blood processes keysyms and XKB Compose, so direct Unicode and dead keys work. The Wayland text-input protocol, preedit range, and candidate geometry are missing. | Source |
| Move through visual lines in live Preview | Rust uses shaped lines for Up and Down inside wrapped prose, with a preferred horizontal position for vertical motion. Blood uses the same byte column on a neighboring source line. Wrapping, lines of different lengths, and multibyte text can move the caret to a different place. | Source |
| Keep the reading and editing positions across mode changes | Rust retains the prior caret and selection on an unchanged round trip and can map the top visible line within a code chunk or wrapped block. Blood has row-to-line mapping and a shared buffer, but clears the live block and restores Preview from an estimated row position without Rust's saved view offsets. The one-heading test scrolled its heading above the normal top inset after going Source → Preview; Rust kept it in place. | Observed heading offset, source for the other cases |
| Continue editing the same quote or nested list line | Rust maps individual nested, quoted, repeated and wrapped lines to their source spans. It can expose only the active quote markers and preserve the rest of the rendered block. Blood uses a coarser row range and a shared source hint for recursively drawn children. Caret placement and line-specific markers are incomplete for these cases. | Source |
| Toggle the exact nested task checkbox | Rust changes the clicked Markdown marker and makes it undoable. In `02-tablas-y-tareas.md`, clicking `Alineación` cleared that nested task in Rust. Blood checked its parent, `Revisar tablas`. Top-level task toggling exists in both. | Observed and source |
| Navigate and close fences while editing in Preview | The common typed opener test produced one closer in both apps. Rust additionally skips the hidden fence lines in both directions, keeps the closing line editable, and immediately reparses following prose when a matching closer is typed or pasted inside an open fence. Blood derives the live code range from the current block and reparses on a newline, range exit or selected structural triggers. Typing a closer within that range lacks the Rust closer detection and paste path. | Observed opener, source for closer and navigation |
| Edit code inside quotes and lists | Rust recognizes nested fenced code as a code body for live editing and can copy and horizontally scroll that nested block independently. Blood draws nested code, but its edit/copy/wheel routing identifies the top-level block. A nested copy icon can point at the enclosing quote or list instead of the code. | Source, rendering examined in fixture `07` |

Primary code paths are [the Blood viewer](app/src/viewer.blood), [buffer](core/src/buffer.blood), and [native input host](app/native/host_linux.c). Rust references include [live editing](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/viewer/live.rs), [editor input](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/viewer/editor.rs), [code editing](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/viewer/code.rs), and [the buffer](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/viewer/buffer.rs).

### Tables and Vim

| Behavior | Difference | Evidence |
| --- | --- | --- |
| Render tables inside quotes, lists, or footnotes | Rust has a nested table renderer. Blood's table renderer is on its top-level row path; its recursive block renderer falls through on a table. | Source |
| Follow an inline link while its table cell is being edited | Rust registers the live cell's links. Blood registers links in the rendered-cell branch and omits their hit targets in the active-cell branch. | Source |
| Preserve the column when Enter adds a bottom row | Rust lands in the new row at the current column. Blood's shared add-row action focuses column one, including when invoked by Enter from another column. | Source |
| Grow an active cell around its editing layout | Rust lays out the row around the active editor. Blood sizes from the parsed cell content and then paints the active text separately. Revealed delimiters and wrapped editing text can use more space than the row allocation. | Source |
| Vim relative numbers for nested list items | Rust shows numbers for individual nested list layouts along with the active source line. Blood paints one number per virtual row. | Source |
| Vim word movement in formatted Preview and tables | Rust moves across visible text, hidden delimiters, cells and nested list items using their display-to-source mapping. Blood uses the buffer's word motions and a coarser live row update. This loses the cell-aware and rendered-span-aware behavior. | Source |
| Vim Visual ranges and destructive commands in tables | Rust paints the appropriate text fragments or columns in rendered rows and switches to Source for certain destructive Normal commands in a cell. Blood has rectangular table selection and Vim Visual modes, but its live Preview Vim selection and Source fallback lack that table-specific integration. | Source |
| Vim mode and shortcuts after settings changes | Rust resets per-tab Vim state when enabling or disabling the mode and preserves its existing global shortcuts when default Vim aliases conflict. Blood keeps the old per-tab state and has different conflict handling. A rebound reload shortcut is skipped whenever Vim is on, even if the new key is separate from Ctrl+R. | Source |

The Blood paths are [table editing](core/src/table_edit.blood), [Vim](core/src/vim.blood), [viewer dispatch](app/src/viewer.blood), and [rendering](app/src/render.blood). Rust references include [table editing](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/viewer/table.rs), [Vim](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/viewer/vim.rs), and [app behavior tests](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/viewer/app_tests.rs).

### Navigation, tabs, settings, and files

| Behavior | Difference | Evidence |
| --- | --- | --- |
| Reach the last line or row on the first End press | Rust pins the end while its final rows are measured. Blood jumps to estimated content height, then changes the height as it measures the destination. A single End left the bottom off-screen on fixtures `05`, `06`, `07`, and `09`, especially with large code blocks. | Observed and source |
| Keep scroll position as layout changes | Rust carries pending wheel and key travel through measured rows, clamps after rows shrink, and cancels scrollbar or selection drag when switching tabs. Blood uses estimated pixel offsets and resets heights on resize and zoom. It lacks the equivalent bottom pin, measured scroll carry, and tab-bound drag cancellation. | Source, End behavior observed |
| Manual scroll of a crowded tab strip | Rust allows horizontal panning in the strip independently of the active tab. Blood moves the strip automatically when selecting a hidden tab. Horizontal input is routed to Source or code, so it cannot pan the strip by hand. | Source |
| Full file-path tooltip in a narrow window | Both show the path after about a second. Rust wraps it inside the window and keeps a very long tab's close button within the visible strip. Blood calculates a natural-width one-line tooltip and does not cap the active tab to the strip width. A sufficiently long path or label can be clipped. | Source, long-name fixture opened in both |
| Configure the ten numbered tab shortcuts in Settings | Rust lists each position from 1 through 10 with a shortcut editor. Blood's keyboard dispatch honors those bindings and JSON can override them, but the ten rows are omitted from the Settings UI. | Observed and source |
| Keep the Settings button usable after rebinding its shortcut | Rust opens Settings through a separate UI action. Blood's gear sends the original `Ctrl+,` keystroke through customizable shortcut dispatch. Rebinding that shortcut can make the gear inert. | Source |
| Shortcut validation and preference migration | Rust rejects bare printable or modifier-only bindings and protects editing navigation and Vim paging keys. It also handles collisions between old custom bindings and newer zoom or numbered-tab defaults when loading JSON. Blood has duplicate and reserved-key checks, but permits several of these invalid bindings and loads overrides without the migration. Rust groups alternate keys in their action row and provides recording instructions. Blood splits the alternate rows and uses a fixed scroll ceiling that can hide bottom settings when the window is short. | Observed layout, source for validation and migration |
| Follow the desktop's live System theme | Rust reads the XDG portal color scheme and reacts to changes. Blood checks `GTK_THEME` or `MDVIEW_THEME` at startup, defaults to dark, and keeps that value for the session. Both have explicit Light and Dark settings with a preview and Cancel. | Source |
| Choose the same fonts automatically | Rust looks for an ordered list of installed families, including Inter and IBM Plex Sans for the UI and JetBrains Mono and Lilex for code. It skips unavailable environment overrides. Blood uses Pango's generic `Sans` and `Monospace` aliases and delegates fallback to Pango. This can change wrapping and font metrics under Automatic. | Source |
| Deduplicate repeated startup paths | Rust normalizes, deduplicates and activates the last requested document. Blood deduplicates later open requests, but initial CLI arguments are pushed directly as tabs. Passing the same file twice can produce two tabs on a cold launch. | Source |
| Raise the existing window on a later CLI launch | Rust sends an activation request to the compositor when it receives paths, including a launch with no paths. Blood's IPC delivers files to the running instance, but the host lacks the corresponding window-activation request. | Source |
| Keep the native file chooser's last directory after closing CLI-opened tabs | Rust records the directory of initially loaded files. Blood initializes the fallback directory to the working directory and updates it only on later opens. After closing every CLI-opened tab, Open can start in a different directory. | Source |
| Save conflict if the original disappeared | Rust checks the original file and requires Save As when it cannot verify the original. Blood only checks for a mismatch if reading the original succeeds. A dirty tab can recreate a file removed since it was opened. | Source |
| Report file errors and clear stale buffers after a failed reload | Rust shows the OS error and drops the existing source buffer if an explicit reload fails. Blood uses `Unable to read file` and leaves the buffer in place. Both keep showing the last content when a file disappears during background polling. | Observed explicit error text, source for buffer state |
| Report failure to flush a save | Rust propagates a failed `sync_all()` before it replaces the original. Blood calls `fsync()` but ignores the result and can report a successful save after that failure. | Source |
| Preserve filename bytes on Linux | Rust keeps paths as `OsString`/`PathBuf` through argv and IPC. Blood IPC decodes paths into UTF-8 lossily, so a filename containing invalid UTF-8 cannot reliably round-trip through the CLI handoff. | Source |

Relevant Blood code is [startup](app/src/main.blood), [settings](core/src/settings.blood), [tab labels](core/src/tabs.blood), and [file and scroll actions](app/src/viewer.blood). Rust references include [viewer](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/viewer.rs), [settings](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/viewer/settings.rs), [startup](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/main.rs), and [IPC encoding](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/cli.rs).

### Markdown, images, and graphics

| Behavior | Difference | Evidence |
| --- | --- | --- |
| Footnote position and label semantics | Rust renders the definition where it was authored, including recognized nested definitions, and pairs labels with Unicode case folding. Blood extracts definitions into a footer, uses narrower label matching, and parses each definition with its own slug set. In fixture `04`, the definition moved from immediately below the reference to after the final table. | Observed placement, source for matching and nesting |
| Unicode heading anchors | Rust lowercases non-ASCII letters and removes punctuation and emoji from slugs. Blood only lowercases ASCII and keeps every non-ASCII scalar. A heading such as `# École 🚀` can fail to resolve from a GitHub-style `#école-` anchor. The port already supports ordinary and deduplicated anchors. | Source |
| Pan across wide math and Mermaid blocks | Rust gives each graphic a horizontal viewport, and document zoom can make it wider than the reading column. Blood only pans Source and top-level code. It fits Mermaid into the column, limiting further apparent zoom, and a wide equation can extend beyond its usable viewport. | Source |
| Additional Mermaid families | Rust rendered XY Chart, Sankey and C4 in probes. Blood showed an error for all three. The Rust build enables Merman's additional AgentFlow, Architecture, Block, Cynefin, Event Modeling, Info, Ishikawa, Kanban, Packet, Radar, Railroad, Requirement, Swimlane, Tree View, Treemap, Use Case, Venn, Wardley and ZenUML families too. The individual variants of those additional families were not live-tested. | Observed for three families, dependency for the rest |
| Full flowchart styling and layout | Rust rendered the custom `classDef` fills and colors in fixture `09`. Blood rendered the graph and the subgraph title, but lost the service and storage colors. Rust also preserves subgraph title clearance and backgrounds matching custom group fills. Blood's flowchart preprocessing and fallback simplify part of the style and layout model. | Observed and source |
| Sequence actors, message numbering and activations | Fixture `09` showed an actor glyph, automatic message numbers, and an activation bar in Rust. Blood rendered the messages and groups, but used a participant box for the actor and omitted the numbers and activation bar. | Observed and source |
| Compound state diagrams | Rust lays out a compound state with its own child states and transitions. Blood collapses the nested `Procesando` block in fixture `09` into a label containing the state names. | Observed and source |
| Typeset display math and inline TeX fidelity | Both rendered the supplied large formulas. Rust retains TeX-specific glyph and spacing treatments that Blood simplifies in the equation layouts. Blood normalizes display `\mathcal`, `\mathsf`, and `\operatorname` toward upright text. The Rust inline converter also handles commands Blood lacks or simplifies, including `\binom`, `\mathscr`, `\mathfrak`, `\overset`, `\underset`, `\not` and `\tag`. | Observed formula differences, source for command coverage |
| Highlight advanced Rust syntax | The original lexer recognizes a Rust shebang, raw byte and C strings, Unicode character literals, and attributes containing comments or quoted brackets. The Blood lexer covers common Rust types, keywords, lifetimes, and ordinary raw strings, with simpler rules for those cases. | Source |
| Render errors, background layout and stable loading | Rust renders diagrams and display equations off the UI thread, keeps the previous graphic visible while a new one renders, caps its cache, and displays diagnostic messages with the source for invalid input. Blood synchronously lays out on drawing, shows a generic diagram error or a Unicode math fallback, and lacks the equivalent previous-frame and bounded-cache behavior. | Source, generic Mermaid error observed |
| Image fallback and supported formats | Rust keeps unsupported-scheme placeholders clickable and uses the destination as fallback when alt text is empty. Blood treats those schemes as a local path and only makes a fallback clickable when the image has a surrounding link. Rust's decoder can also animate WebP and supports formats beyond Blood's decoder list, including TIFF and ICO. Blood's GIF path caps decoded animation at 120 frames. | Source and dependency |
| Remote image behavior | Rust uses its own HTTP client and decodes image assets in the background. Blood launches `curl`, uses a 10-second timeout, has a 64-slot host fetch queue, and moves response data through a 4 MiB application buffer. Local decode is synchronous in Blood too. An image can render in Rust while hitting a Blood tool or size limit. | Source |

Relevant Blood paths are [Markdown](core/src/markdown.blood), [links](core/src/links.blood), [Mermaid](core/src/mermaid_diagrams.blood), [inline TeX](core/src/latex.blood), [display TeX and image decode](core/src/graphics.blood), and [graphics cache](app/src/graphics_cache.blood). Rust references include [Markdown](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/crates/mdview-core/src/markdown.rs), [inline TeX](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/crates/mdview-core/src/latex.rs), [graphics](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/graphics.rs), and [image rendering](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/render.rs).

### Desktop integration

| Behavior | Difference | Evidence |
| --- | --- | --- |
| X11 Linux sessions | Rust can open an X11 window as well as a Wayland window. Blood's interactive host opens a Wayland connection. Its offscreen mode is available without a display. | Source |
| Per-monitor and fractional scaling | Rust binds the Wayland fractional scaling and output handling and tracks the window scale for rendering. Blood's native host initializes scale to `1.0` without the corresponding protocol handling. High-DPI rendering depends on compositor upscaling. | Source |
| Windows and macOS | Rust ships native Linux and Windows builds and has a macOS backend with Finder/Dock file delivery, reopen behavior and Command shortcuts. Blood's windowing, dialogs and IPC target Linux Wayland. | Source and release packaging |

See [the Blood native host](app/native/host_linux.c), [Rust platform setup](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/src/main.rs), and the [Rust v0.4.2 release notes](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/docs/release-notes/v0.4.2.md).

## Blood extras and deliberate divergences

| Behavior | What Blood adds or changes | Evidence |
| --- | --- | --- |
| Searchable font Settings | Separate Reading & interface and Source & code pickers, typed filtering, an Automatic choice, and saved family selections. The reference release has environment font overrides and automatic fallback. | Observed Settings rows, source for the controls |
| Local image path completion | While typing a Markdown image destination in Preview or Source, Blood suggests files and directories, allows keyboard and mouse acceptance, and drills into folders. This appears in later Rust source, after the installed v0.4.2. | Source |
| Bare autolinks | Blood links the plain URL and email address in `02-tablas-y-tareas.md`. Rust leaves both as text in this fixture. Explicit Markdown links work in both. | Observed |
| Unescaped pipe inside a table's code span | In fixture `02`, Blood keeps `` `a | b` `` together in the price cell and retains `Revisar` in the last cell. Rust splits the code span at the pipe and shows `b` in the last column. | Observed |
| Blood language highlighting | `blood` and `bl` fences get their own lexer. Rust's reference release has no Blood language entry. | Source |
| `:wq` and `:q!` | Blood adds Vim save-and-close and force-close commands for the active tab. Rust v0.4.2 provides `:w`, `:q`, line jumps, sorting and substitutions. | Source |
| Version and offscreen tooling | `-V` and `--version` print the version. `MDVIEW_HEADLESS=1` opens an offscreen surface and `MDVIEW_DUMP_PNG` can capture its first frame. `MDVIEW_THEME` provides an environment override for the host's System theme. Both builds have startup tracing. | Observed version and PNG capture, source for the theme override |
| Separate single-instance endpoint | Both apps can coexist without handing each other their file arguments. The port uses `mdeditor-blood-2.sock`; the original uses `mdeditor-2.sock`. | Source |

The port's additions are implemented in [Settings rendering](app/src/render.blood), [completion](core/src/completion.blood), [highlighting](core/src/highlight.blood), [Vim](core/src/vim.blood), and [CLI](core/src/cli.blood).

## Fixture pass and scope checks

| Supplied fixture | What the GUI pass covered |
| --- | --- |
| `01-sintaxis-basica.md` | Headings, inline styles, hard breaks, nested quotes and list rendering. Both present the same broad structure with different font metrics and spacing. |
| `02-tablas-y-tareas.md` | Table alignment and wrapping, code-span pipe behavior, plain URL and email, and clicking a nested checkbox before checking Source. |
| `03-codigo-y-html.md` | Fenced and indented code, language labels, inline code, and handling of raw and inline HTML. Both skip the raw tags in this sample and preserve visible prose. |
| `04-casos-limite.md` | Long unbroken text, mixed scripts, broken link/image text, footnotes, math, a flowchart, and empty cells. |
| `05-documento-grande.md` | Start and End on 200 sections with nested content and code. |
| `06-estres-grande.md` | Start and End on the 10,000-row table. |
| `07-codigo-grande.md` | Start and End on long code and nested code blocks. |
| `08-nombre-increiblemente-largo-de-archivo-markdown-para-probar.md` | Long title in a crowded tab strip. Both show a shortened tab name and preserve the full window title. |
| `09-mermaid-y-latex-complejos.md` | Page navigation, graph styling, sequence annotations, nested states, ER and display math. |

Targeted copies covered selection replacement, Unicode deletion, invalid UTF-8, explicit reload of a deleted file, three additional Mermaid families, and entry of a new fenced block. Testing used an isolated nested Wayland session, copied fixtures, and temporary settings. The native input and platform findings come from source inspection.

PDF export and standalone per-block graphic zoom controls are absent from the installed v0.4.2 baseline. Both versions have editable Source and Preview, lazy buffers, shared undo history between views, dirty-tab prompts, local Markdown links that open in tabs, configurable document zoom, task lists, and top-level table editing. [Rust release notes](https://github.com/JorgeAgar/mdeditor-rs/blob/v0.4.2/docs/release-notes/v0.4.2.md)
