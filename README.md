# SilkVTE — Pixel-smooth scrolling for xfce4-terminal

I wanted xfce4-terminal to scroll as smoothly as a web browser. The text
should move without jumping a whole line at a time, whether I’m scrolling
through history or watching a response being generated.

[GNOME VTE](https://gitlab.gnome.org/GNOME/vte) draws the text in Xfce
Terminal. I forked [VTE 0.84.1](https://gitlab.gnome.org/GNOME/vte/-/tree/0.84.1)
so the renderer could move text in pixel increments between rows. My
[xfce4-terminal fork](https://github.com/Terrydaktal/xfce4-terminal)
bundles SilkVTE and lets you tune live output separately from mouse wheel
and touchpad scrolling.

[Try the live demo](#try-it-without-installing) · [Arch Linux](#arch-linux) · [Use it in Xfce Terminal](#use-it-in-xfce-terminal) · [How it works](#how-it-works) · [Report an issue](https://github.com/Terrydaktal/silkvte/issues)

With the [build dependencies](#try-it-without-installing) installed, run
`./run-demo` from this repository to compare both modes on your own display.

## Side-by-side comparisons

Each preview replays the same session in both panes on a shared clock.
The left pane scrolls in whole rows. The right pane uses SilkVTE's smooth
scrolling. The previews run at up to 90 fps and the full videos at 120 fps.

### Codex in tmux

Codex investigates why Ember, a Python log viewer, colours all 50,000
lines on every wheel step when only 32 are visible. Around **7 seconds**,
watch the green patch enter the screen.

The demo uses scripted model responses. Codex applies the patch and runs
the tests and benchmark in a disposable project. The timings measure how
long Ember takes to format each frame before the terminal draws it.

![Codex patches Ember to colour only the 32 visible lines and compares the benchmark results in tmux.](doc/codex-tmux-ce4bd1e7.webp)

[Download the Codex comparison (22 seconds, 120 fps)](doc/codex-tmux-2b7065b0.mp4?raw=true)

[Compare earlier and updated SilkVTE on the same Codex run (22 seconds, 120 fps)](doc/codex-before-after-9c9bcfff.mp4?raw=true).
Both panes use smooth scrolling. At **7.2 seconds**, watch how far the
patch jumps on the left while the first few lines enter on the right.
At **12.75 seconds**, the prompt on the left briefly covers “Ember is
under budget.” On the right, the prompt stays put and the paragraph
remains visible.

### Pi with Qwen4

Pi uses Qwen4 35B A3B at `xhigh` to turn audio samples into terminal
waveforms. Both panes replay the same 16 seconds of Pi output.

Around **1.6 seconds**, follow the `read_file` block for `demo.mjs` as
the next two results arrive. It jumps up several rows on the left and
glides up the screen on the right.

![Pi reads three files and writes a waveform function with standard scrolling on the left and SilkVTE smooth scrolling on the right.](doc/pi-qwen4-05b7a5ce.webp)

[Download the Pi comparison (16 seconds, 120 fps)](doc/pi-qwen4-403d4525.mp4?raw=true)

### Mouse wheel scrolling through Codex history

Watch the wheel counter above the panes. The first few notches are spaced
apart, followed by faster bursts. Each pane receives 96 notches up and 96
back down. For this comparison both use five rows per notch, so they cover
**480 rows in each direction** and finish on the same line.

![Two panes scroll through a Codex session one wheel notch at a time, then in bursts, before returning to the starting line.](doc/codex-wheel-7ec47ef2.webp)

[Download the wheel comparison (30 seconds, 120 fps)](doc/codex-wheel-203dea2c.mp4?raw=true)

## Try it without installing

From a desktop terminal, run the following commands. If you already extracted
a SilkVTE source archive, run `./run-demo` inside it. The first run builds a
GTK 3 demo in `build-comparison/`. Later runs reuse the build directory.
Your system VTE and existing terminals stay unchanged.

```sh
git clone --depth 1 https://github.com/Terrydaktal/silkvte.git &&
  cd silkvte &&
  ./run-demo
```

The two panes receive the same simulated gallery build, including bursts of
output. Scroll over either pane to pause the stream and move both views.
**Resume** returns to live output. **Replay** starts the demonstration again.
Both panes move the same distance per wheel notch. The demo generates
sample text inside the widgets without running a shell.

<details>
<summary><strong>Build dependencies for Linux</strong></summary>

Use Git, Meson 1.3.2 or newer, Ninja, pkg-config, Python 3.7 or newer, gettext
and a GNU C11/C++23 toolchain. Install the development packages for
GTK 3.24, GLib/GIO 2.72 or newer, Cairo, Pango, PCRE2 (8-bit), LZ4, FriBidi,
GnuTLS, ICU and libsystemd. On systems without libsystemd, add
`-D_systemd=false` to the setup command.

Meson can fetch fmt, simdutf and fast_float if suitable system versions are
unavailable. The first build may need network access. See
[`meson.build`](meson.build) for version checks and
[`meson_options.txt`](meson_options.txt) for optional dependencies.

</details>

### Open a shell or run the test suite

To build the upstream sample application and tests as well, run the
following commands from the SilkVTE directory.

```sh
meson setup build-demo -Dgtk4=false -Dgir=false -Dvapi=false -Dglade=false &&
  meson compile -C build-demo
```

Run this in a graphical session. Once the counter reaches 160, use the wheel
or touchpad to scroll back through the events.

```sh
env VTE_SMOOTH_SCROLL=1 VTE_SMOOTH_SCROLL_WHEEL=1 \
  ./build-demo/src/app/vte-2.91 --no-load-config --no-kinetic-scrolling --keep -- \
  sh -c 'for n in $(seq 1 160); do printf "Event %03d\n" "$n"; sleep 0.06; done'
```

To compare the two modes, repeat the command with `VTE_SMOOTH_SCROLL=0`.
To open an interactive shell with both animations enabled, run

```sh
env VTE_SMOOTH_SCROLL=1 VTE_SMOOTH_SCROLL_WHEEL=1 \
  ./build-demo/src/app/vte-2.91 --no-load-config --no-kinetic-scrolling
```

The standalone GTK 3 demo starts with both animations off. Set
`VTE_SMOOTH_SCROLL=1` for live output and `VTE_SMOOTH_SCROLL_WHEEL=1` for
scrollback. Xfce Terminal controls both through its own preferences.
The GTK 4 build retains upstream scrolling.

## Arch Linux

Download the `xfce4-terminal-silkvte-*.src.tar.gz` source package from
[Releases](https://github.com/Terrydaktal/silkvte/releases). Extract it
and review the [recipe](packaging/arch/PKGBUILD.in) and patch. With
`base-devel` installed, run the following from the extracted directory.

```sh
makepkg -si &&
  xfce4-terminal-silkvte
```

Open **Xfce Terminal (SilkVTE)** from the application menu to start it
again. The package uses a private library and a separate launcher. You can
keep the distribution’s terminal installed. Both use your saved Xfce
preferences.

To build the same package from a full Git checkout, see
[Preparing release files](FORK-VERSIONING.md#preparing-release-files).

## Use it in Xfce Terminal

The [companion Xfce Terminal fork](https://github.com/Terrydaktal/xfce4-terminal)
normally builds a pinned version of the renderer. To try this checkout of
SilkVTE, start in the directory containing `silkvte/`. With the terminal’s
build dependencies installed, link the checkout into a fresh copy of the
terminal before running Meson.

```sh
git clone https://github.com/Terrydaktal/xfce4-terminal.git &&
  cd xfce4-terminal &&
  vte_dir=$(sed -n 's/^directory = //p' subprojects/vte.wrap) &&
  ln -sT ../../silkvte "subprojects/$vte_dir" &&
  meson setup build -Dpatched-vte=true &&
  meson compile -C build &&
  ./build/terminal/xfce4-terminal --disable-server
```

The link command uses GNU `ln` and requires an unused destination.
`--disable-server` opens a new process with the freshly built library.
Your system VTE stays unchanged.

Open **Preferences → General → Smooth scrolling** to adjust each animation.
These defaults apply to fresh profiles in the Arch package and the current
development build. Saved preferences take precedence.

| Control | Xfce Terminal default | What it changes |
|---|---:|---|
| Animate terminal output | On | Scroll the transcript as new lines arrive |
| Acceleration time | 50 ms | How gradually incoming text starts moving |
| Deceleration time | 70 ms | How gradually output settles after a burst |
| Maximum lag | 20 rows | How far animation can trail a continuous stream |
| Animate mouse wheel and touchpad | On | Smooth movement through scrollback |
| Rows per wheel notch | 9 | Distance per click in native scrollback and compatible local tmux sessions |
| Wheel animation time | 155 ms | Duration of a single wheel step |
| Touchpad settle time | 200 ms | Time to align with a row after a gesture when GTK kinetic scrolling is off |

**Using tmux?** Mouse-aware applications choose how many rows to move.
SilkVTE animates the movement they actually display. The Xfce wheel-distance
setting also works in local tmux history when the server has compatible
bindings that implement `@xfce-wheel-integration`. Remote sessions keep
their own scroll distance.

## How it works

- **Live output.** The widget retains the outgoing pixels and uses the GTK
  frame clock to move them alongside the new text. It carries speed across
  updates and gradually catches up as the lag limit approaches. A single large
  redraw can briefly exceed that limit so the start of the change stays visible.
- **Wheel and touchpad.** Fractional wheel steps accumulate across clicks.
  Rapid input extends the current movement. Reversing the wheel first cancels
  the distance still waiting to be shown. Wheel animations use the median
  of five recent frame intervals to spread recovery from a late frame over
  subsequent draws.
- **Scrolling under load.** While scrolling, SilkVTE sizes PTY reads to aim
  for about 1.5 ms of processing per batch. On GTK 3 it can process several
  batches between paints. It yields to GTK after each batch and checks that
  the next one fits before the same refresh deadline, leaving 0.5 ms to
  spare. The regular frame callback handles any remaining data. A flood of
  output can take longer to drain. The normal byte budget returns when
  movement stops, with a 50 ms grace period after output scrolls. The
  widget reuses image buffers during bursts and releases the spare when
  the animation finishes.
- **Frame pacing.** On fast displays (roughly 120 Hz and above), four
  consecutive draws using at least 80% of a refresh interval trigger
  half-rate animation requests. At 180 Hz this targets 90 fps. Eight lighter
  draws restore full speed. Fresh output and the final position can still
  draw immediately.
- **Full-screen redraws.** Programs such as tmux, Codex and Pi can rewrite
  rows in place. SilkVTE compares the text before and after a repaint to find
  the moving region and leave a stationary prompt or status bar in place.
  If the match is ambiguous, a redraw can still appear as a jump.
- **Reusing rows.** During wheel scrolling, SilkVTE moves cached pixels with
  the text. It checks each row's characters, colours and other attributes
  before reusing it. Changes to a highlight or cursor also repaint adjacent
  rows so glyphs can extend across row boundaries. A selection or a change
  to the font or colour palette triggers a full repaint. Between wheel
  updates, SilkVTE checks the right margin in idle time. GTK can skip
  repainting columns whose pixels stay identical across the moving region
  and the outgoing strip.

The fork also keeps PTY output flowing during a selection drag. An unchanged
selection stays highlighted. The Xfce integration can hand a drag to tmux
and export retained VTE history as plain text or HTML.

## Which version am I running?

Run `./build-comparison/src/app/silkvte-demo --version` after building the
demo. The first number is the SilkVTE release, `0.0.N`, where `N` counts
first-parent commits since the upstream fork point. The rest identifies
the exact library build. GNOME VTE keeps its own version and ABI.
[Versioning details](FORK-VERSIONING.md) cover build numbers, source
archives and shallow clones.

## Reporting a scrolling problem

[Open an issue](https://github.com/Terrydaktal/silkvte/issues/new) and include
your terminal version, X11 or Wayland, refresh rate and whether tmux was
running. Describe whether the jump occurred during live output, wheel input
or a touchpad gesture. A short recording with private text removed helps.

For GTK 3 timing diagnostics, start a new terminal process with
`VTE_SCROLL_TIMING=1`. For example, if your Xfce Terminal uses SilkVTE,
run a short session with stderr redirected to a file.

```sh
VTE_SCROLL_TIMING=1 xfce4-terminal --disable-server 2>silkvte-timing.log
```

Each `silkvte` line identifies the process, terminal, motion and GTK frame.
`process_us` measures input processing since the last draw, including work
between frames. `idle_batches` counts batches processed between frames.
`budget` is the current PTY read limit in bytes, and `draw_us` measures
the widget paint.
Compare `frame_us` with `draw_start_us` and `refresh_us` to look for delayed
draws. `presented_us` belongs to the earlier frame named by `completed`.
Zero means GTK supplied no presentation timestamp. Timing lines contain
no terminal text. Check the file for unrelated stderr messages before
sharing it. Leave tracing off for normal use as writing logs can affect timing.

## Development

From the SilkVTE checkout, run the native tests after compiling the demo.
The [GTK 3 tests](src/live-scroll-test.c) track pixels across frames to
catch split tool output, clipped lines and jumps when a window first fills.
They require a display. On a headless machine with Xvfb and the GTK X11
backend, run

```sh
GDK_BACKEND=x11 xvfb-run -a meson test -C build-demo --print-errorlogs
```

On Linux the GTK3 motion tests compare the moving region of sanitized
[Pi and Codex recordings](src/scroll-fixtures/) pixel by pixel. Synthetic
full-pane viewer repaints cover fast wheel input, scrolling lag and changes
in speed. Both 1× and 2× runs exercise the real widget. A test-only clock
supplies 60, 120 and 180 Hz timestamps. Separate tests use a real PTY to
check input scheduling and measure GTK response time, CPU time and frame
intervals using the host clock on Xvfb. These measurements exclude the
physical display and compositor.

To see timing details or isolate a failure, run

```sh
GDK_BACKEND=x11 xvfb-run -a meson test -C build-demo -v scroll-motion-1x scroll-motion-2x
```

The [combined runner](https://github.com/Terrydaktal/xfce4-terminal/blob/main/tests/verify-scrolling.py)
in the Xfce Terminal checkout also exercises the privately bundled library.

The [Xfce integration tests](https://github.com/Terrydaktal/xfce4-terminal/blob/main/tests/test-terminal-smooth-scroll.c)
cover wheel bursts, reversals, selection drags and streaming command
previews. From the `xfce4-terminal/` directory built above, run

```sh
GDK_BACKEND=x11 xvfb-run -a meson test -C build --print-errorlogs terminal-smooth-scroll
```

<details>
<summary><strong>Source layout and integration points</strong></summary>

```text
silkvte/
├── meson.build, meson_options.txt   Build configuration and dependency checks
├── run-demo                         Build and run the GTK 3 comparison
├── FORK-*                           Upstream boundary, counters, history and rules
├── scripts/                         Version readers, build counters and release export
├── packaging/arch/                  Arch recipe template, patch and launcher
├── tests/                           Fork versioning and release guard tests
├── src/
│   ├── app/silkvte-demo.c           Two GTK 3 terminals driven by a shared timer
│   ├── vte.cc, vteinternal.hh       Frame timing, row matching and scroll state
│   ├── vteseq.cc                    Terminal control sequences
│   ├── live-scroll-test.c           GTK 3 scrolling and redraw tests
│   ├── widget.cc, widget.hh         GTK events and wheel input
│   ├── vtegtk.cc                    GTK API and private Xfce hooks
│   ├── vte/                         Public headers
│   └── app/                         GTK sample application
├── subprojects/                     Meson dependency definitions
├── bindings/                        Introspection and Vala bindings
├── perf/                            Rendering samples and stress tests
├── doc/                             Reference material and scrolling recordings
└── po/                              Translations
```

Meson generates the parser and mode tables, builds the widget, and links
the sample and tests against it. The GTK 3 library retains the upstream
`libvte-2.91` name. A standalone system installation can conflict with your
distribution’s VTE. The Xfce build installs its copy privately.

The Xfce-specific setters in [`src/vtegtk.cc`](src/vtegtk.cc) are
`vte_terminal_set_xfce_smooth_scroll_output` and
`vte_terminal_set_xfce_smooth_scroll_wheel`. They are private to the fork.
See [the terminal’s call sites](https://github.com/Terrydaktal/xfce4-terminal/blob/main/terminal/terminal-screen.c)
for an integration example.

</details>

<details>
<summary><strong>Build scripts and manual test tools</strong></summary>

Meson runs the generators it needs. The manual tools are independent and
can be used in any order. Use a disposable terminal for stress tests.

| Build or maintenance script | Input and result |
|---|---|
| `run-demo` | Configures a local GTK 3 build and opens the comparison, or prints the build identity with `--version`. |
| `scripts/source-version.sh` | Reads the current revision and prints its provenance, public version, tag or commit. |
| `scripts/build-version.sh` | Reserves a build and writes the version files to a build directory. |
| `scripts/bump-version.sh` | Records an explicit upstream port or full history rewrite in the fork ledger. |
| `scripts/fork_version.py` | Reads Git or exported provenance and generates Meson’s compiled build identity. |
| `scripts/prepare_release.py` | Exports committed sources and optional Arch packaging into a numbered directory. |
| `src/parser-seq.py`, `src/modes.py` | Turn built-in sequence and mode definitions into C/C++ include files in the target directory. |
| `src/minifont-coverage.py` | Reads minifont source files and writes glyph coverage or test data. |
| `src/unicode-width-generate.py` | Reads GLib Unicode properties and prints character width tables. |
| `src/terminfo/run_tic.py` | Compiles a terminfo source and extracts the requested entries. |
| `src/app/meson_desktopfile.py` | Checks installed desktop entries and optionally hides the sample app in GNOME. |
| `src/vte.sh.in`, `src/vte.csh.in` | Shell templates that report the working directory to the terminal using the installed encoder. |
| `src/test-vte-urlencode-cwd.sh`, `src/check-doc-syntax.sh` | Check the supplied encoder against sample paths and scan documentation for markup errors, respectively. |
| `meson_changelog.sh`, `meson_subprojects.sh` | During distribution packaging, write the Git history to `ChangeLog` and fetch dependencies into the distribution tree. |
| `.gitlab-ci/make-release.sh` | Upstream release helper that takes a token file, ref and version and triggers GNOME GitLab pipelines. |

| Manual tool | Input and result |
|---|---|
| `src/decset`, `src/osc`, `src/window` | Emit terminal mode, operating system or window control sequences from the supplied arguments. |
| `perf/inc.sh`, `perf/utf8.sh` | Print a counter or repeat the UTF-8 sample for an optional count. Run the latter from `perf/`. |
| `perf/256test.sh`, `perf/deco.sh`, `perf/sgr-test.sh` | Display colour, decoration and text attribute samples. The first two accept a colour syntax option. |
| `perf/img.sh`, `perf/checkered.sh` | Render an image file in terminal colours or display a text file over a checkerboard. |
| `perf/1fb.sh`, `perf/block.py`, `perf/legacy.py` | Print glyph charts for U+1FBxx, a supplied hexadecimal block or legacy computing symbols. |
| `perf/line-drawing-missing.sh` | Compare line drawing characters with `boxes.txt` in the current directory and print missing code points. |
| `perf/bidi.sh`, `perf/printwinsize.py` | Define shell aliases for bidirectional text modes or print terminal dimensions from standard input. |
| `perf/vim.sh`, `perf/scroll.vim` | Run timed Vim scrolling exercises on `UTF-8-demo.txt` using the bundled Vim functions. |
| `perf/random.sh` | Write random bytes to the terminal and reset its state. |

</details>

## Credits and licensing

SilkVTE builds on the work of the [VTE developers](AUTHORS).
[SilkTerm](https://github.com/yottacore/silkterm) inspired the smooth output
experiment. SilkVTE is an independent project with its own GTK implementation.

See [COPYING.README](COPYING.README) and the individual source headers for
licensing. For upstream VTE work, follow the
[GNOME project's contribution guidelines](https://gitlab.gnome.org/GNOME/vte/-/blob/master/README.md#contributing).
