# Notes for agents

## Run the CI checks before you commit

CI ([.github/workflows/ci.yml](.github/workflows/ci.yml)) runs `lint`, `test`
and `layer` in parallel on every pull request and push to main, and `package`
only on pushes to main. Run the `lint` and `test`
commands before every commit that touches `daemon/`:

```bash
cd daemon
cargo fmt --check                                   # rustfmt.toml: max_width = 120
cargo clippy --locked --all-targets -- -D warnings  # any warning fails CI
cargo test --locked
```

If `cargo fmt --check` complains, run `cargo fmt` and commit the result. Don't
hand-wrap lines to 120 columns; let rustfmt do it.

CI uses Arch's `rust` package, which is the latest stable toolchain. A newer
clippy can add lints, so keep the local toolchain current
(`rustup update stable`), or a clean local run can still fail in CI.

The daemon's tests for poe.ninja and trade-site replies run against real
replies saved in `daemon/fixtures/`. When you change how those replies are
read, or suspect the APIs changed, re-capture them and re-run the tests (a
dozen requests, no account needed):

```bash
python3 daemon/fixtures/refresh.py
```

The map roller's list of every PoE1 map mod line,
`daemon/data/poe1-map-mods.txt`, is generated from RePoE-fork's export of the
game data. After a patch that changes map mods, re-generate it (three
requests, about 30 MB) and re-run the tests:

```bash
python3 daemon/data/refresh_map_mods.py
```

When you touch the launcher (`packaging/waytrade`), run the rest of `test`:

```bash
cargo build --locked --manifest-path daemon/Cargo.toml
.github/scripts/test-launcher.sh daemon/target/debug/poe-waytrade-daemon
```

When you touch the layer (`src/`, `CMakeLists.txt`, `assets/`), run what the
`layer` job runs. This needs GCC 15 for `#embed`:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
.github/scripts/check-exports.sh build/libVkLayer_poe_waytrade.so
```

The `package` job (`cd packaging/arch && makepkg`) takes about 4 minutes in
CI and doesn't run on pull requests, so a broken package shows up only after
the merge. Run it locally when you change `packaging/`.

The `packages` job builds the release's tarball, `.deb` and `.rpm` for other
distros in an AlmaLinux 9 container (glibc 2.34, with GCC Toolset 15), and
fails if a binary needs a glibc newer than 2.35. It also runs only after the
merge. Run it when you change the build, `packaging/` or the layer's
dependencies (it writes `dist/` as root):

```bash
docker run --rm -v "$PWD":/src -w /src almalinux:9 .github/scripts/el9-packages.sh 0.0.0
```

The `.deb` and `.rpm` come from `packaging/nfpm/`, which lists every file
they install: a new installed file goes there too, as well as in both
PKGBUILDs and `packaging/install.sh`. Install-test them where you changed
their dependencies or scripts, e.g. `apt install ./dist/*.deb` in an
`ubuntu:22.04` container and `dnf install ./dist/*.rpm` in `fedora:latest`.

## Versions and releases

To release, tag a commit on `main` with its version and push the tag:
`git tag v22.0.0 && git push origin v22.0.0`. `release.yml` sets the
PKGBUILD's `pkgver` from the tag for its build, builds and makes the GitHub
release. No version bump is committed. Tags are `vX.Y.Z` (pacman's `pkgver`
can't have `-`).

After the release, its `aur` job updates the AUR package from
`packaging/aur/PKGBUILD` (`.github/scripts/aur-update.sh` sets the version and
the tarball's checksum), builds it, and pushes it. `packaging/aur/PKGBUILD` is
the same build as `packaging/arch/PKGBUILD` but from the tag's tarball, so
change both when the build, dependencies or installed files change. The tag
must contain everything the PKGBUILD installs.

The committed `pkgver` and `daemon/Cargo.toml`'s `version` are only the
fallback for builds without git; the `lint` job checks they're equal. They
don't need to change for a release.

The binaries report the exact build from `git describe` (`daemon/build.rs`,
`cmake/version.cmake`): `0.21.0` on the tag, `0.21.0-5-gcf90910` after it,
`-dirty` with uncommitted changes. The daemon prints it with `--version` and at
start; the layer logs it when the game creates its Vulkan instance.
