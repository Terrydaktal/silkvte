# SilkVTE versioning

SilkVTE labels a release `v0.0.N`. The Arch package uses `0.0.N` with its
own package revision. `N` counts the commits on the first-parent path from
the excluded `FORK-BASE` to the release commit. The starting boundary is
GNOME VTE 0.84.1. The first SilkVTE import counts as 1. Each merge counts
once, and 99 advances to 100.

For example, a first build at fork commit 42 on the original upstream
base reports `SilkVTE 0.0.42 (0.84.1-fork0.0.42-0, …)`. Meson, pkg-config,
the public VTE version functions and the shared library name continue to
use the upstream version and ABI.

## Reading a version

From the repository root, run these read-only commands.

```sh
scripts/source-version.sh --public
scripts/source-version.sh --tag
scripts/source-version.sh
python3 scripts/fork_version.py source
```

The third command includes the short Git ID and marks local edits with
`.dirty`. JSON includes the full revision. Run the built `silkvte-demo`
or `vte-2.91` sample with `--version` to inspect the library it loaded.

The internal format is `UPSTREAM-forkPORTS.REWRITES.COMMITS-BUILD`.

- `FORK-VERSION` stores the upstream version and the first two counters.
  The final zero is a placeholder for Git’s commit count.
- The initial port and rewrite counters are zero. After porting the fork to a
  new upstream base, record it with `scripts/bump-version.sh rebase --base COMMIT --upstream VERSION`.
  Update the upstream Meson version as part of that port.
- After reconstructing the entire fork history, run `scripts/bump-version.sh history`.
  Ordinary amendments, partial rebases and force pushes leave both counters
  alone. These commands update the tracking files and `FORK-HISTORY.json`
  without changing Git history.
- Each full commit ID gets a build sequence starting at zero. Rebuilds and
  retries advance it. An amended commit starts a new sequence, while dirty
  edits keep the current sequence. Meson compiles the identity into a small
  separate object. The demo and terminal query the loaded library.

## Build and archive metadata

Meson writes `BUILD-VERSION`, `BUILD-ID`, `SOURCE-VERSION`, `SOURCE-COMMIT`
and the two version JSON files in its project build directory.
`scripts/build-version.sh DIRECTORY` reserves a build explicitly. Use the
read-only commands above for inspection. Checkout builds share locked
counter state under `build/build-number*`. Exported trees use their build
directory so they can be read-only. Set `BUILD_COUNTER_FILE` to choose a
different shared counter.

The numbered release archive carries the commit, count and source metadata.
A generic Git archive can identify the revision from `ARCHIVE-COMMIT` but
lacks a history graph. Its internal count reads `archive`. A clone that
ends before the upstream boundary reads `shallow`. Both can build the demo,
and both refuse to invent a public version. Prepare releases from a clean,
full checkout and keep published tags immutable.

Run `python3 tests/test-fork-version.py` to verify the counter behaviour.

## Preparing release files

Finish the changes on `main` and check that the working tree is clean.
Use a full checkout with current release tags. Run the following in the
repository root to create the compact source archive and an Arch build
directory. The Arch option requires `makepkg`. Omit `--arch` to export
only the renderer.

```sh
python3 scripts/prepare_release.py --arch &&
  cd "dist/$(scripts/source-version.sh --tag)/xfce4-terminal-silkvte" &&
  makepkg &&
  makepkg --allsource
```

The exporter reads the release version from Git, includes the source
identity for Git-free builds, and checks the fast_float 8.1.0 download.
Use `--fast-float PATH` to supply the same tarball locally. The exporter
writes to `dist/v0.0.N/` by default and accepts `--output DIRECTORY` for
a different parent. It rejects an existing output directory and checks
local release tags for reused or decreasing numbers.

The Arch directory contains the generated `PKGBUILD`, `.SRCINFO`, private
prefix patch, launcher and checksummed renderer archive. The first
`makepkg` builds the terminal and runs its scrolling tests. The second
bundles the sources for distribution. Neither command publishes anything.
Check the library’s `--version` output through the demo before releasing.
