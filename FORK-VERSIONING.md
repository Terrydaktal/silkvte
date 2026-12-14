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
