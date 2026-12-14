# Transcript replay inputs

Each file contains two consecutive 90-column, 44-row tmux repaints from the
disposable benchmark demos. The Pi recording used the forked client with
Qwen4. The Codex recording used the terminal performance benchmark. No
personal session capture is needed.

The Pi pair starts around 1.717 seconds and moves three rows. The Codex pair
starts around 10.813 seconds and moves six rows. The expected movement comes
from matching unchanged lines in the terminal output. The tests compare all
pixels in that region against its initial image throughout the animation.

A line containing only `---` separates the repaints. A tilde represents ESC.
Line breaks inside a repaint represent CRLF. Printable words were replaced
with equal-length alphabetic strings while preserving repeated runs, spaces,
separators and cursor and colour sequences. Never add raw session logs, OSC
payloads, credentials or user paths. The Pi-opsec viewer cases use generated
rows and disposable state.

To exercise the failure detector locally, copy these inputs into a temporary
directory, duplicate two middle rows over the next two rows of the second
repaint and set `SCROLL_FIXTURES` to that directory when invoking
`test-scroll-motion-gtk3` directly under Xvfb with `VTE_SMOOTH_SCROLL=1`.
Both altered replays should fail the translation check.
