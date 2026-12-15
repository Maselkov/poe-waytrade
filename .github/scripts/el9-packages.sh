#!/bin/bash
# Builds the release's tarball, .deb and .rpm, for distros other than Arch, in
# an almalinux:9 container: there the binaries link against glibc 2.34, so
# they run on Ubuntu 22.04, Debian 12, SteamOS and anything newer. GCC Toolset 15 gives
# the layer the same compiler as on Arch (#embed and all), and its newer
# libstdc++ is linked in statically.
#
#   .github/scripts/el9-packages.sh VERSION     writes them to dist/
#
# Locally, from the checkout:
#   docker run --rm -v "$PWD":/src -w /src almalinux:9 .github/scripts/el9-packages.sh 0.0.0
#
# All three hold the files the Arch package installs. The tarball has them
# under usr/, with packaging/install.sh to put them in /usr/local or
# ~/.local; the .deb and .rpm (packaging/nfpm/) install them in /usr.
set -euo pipefail
version="${1:?usage: el9-packages.sh VERSION}"
root="$(pwd)"

# Newer than any symbol a supported distro's glibc has: the build fails if a
# binary needs more (Ubuntu 22.04 has 2.35).
max_glibc=2.35

# EL9 has 1.37; the layer needs >= 1.47 (CMakeLists.txt). Only XML files, so
# nothing of it is needed at run time.
wp_version=1.50
wp_sha256=4460c20cfcf68b994a5ee206ed15fc19ad312f16c96075186e83b0e3f4aa48a5

# Builds the .deb and .rpm (github.com/goreleaser/nfpm).
nfpm_version=2.49.2
nfpm_sha256=494554fc9105c0bcea5c5e8e6cb9b4ac155ff5b22f27501c9e9e8d8803ca1c15

echo "::group::Dependencies"
dnf -y -q install dnf-plugins-core epel-release
dnf config-manager --set-enabled crb # ninja-build
dnf -y -q install \
    gcc-toolset-15-gcc-c++ gcc-toolset-15-binutils gcc \
    cmake ninja-build pkgconf-pkg-config meson glslc \
    wayland-devel freetype-devel vulkan-headers \
    binutils xz tar findutils
curl -sSfL -o /tmp/wp.tar.xz \
    "https://gitlab.freedesktop.org/wayland/wayland-protocols/-/releases/$wp_version/downloads/wayland-protocols-$wp_version.tar.xz"
echo "$wp_sha256  /tmp/wp.tar.xz" | sha256sum -c -
tar -C /tmp -xJf /tmp/wp.tar.xz
meson setup -Dtests=false --prefix=/opt/wayland-protocols /tmp/wp-build "/tmp/wayland-protocols-$wp_version"
meson install -C /tmp/wp-build
export PKG_CONFIG_PATH=/opt/wayland-protocols/share/pkgconfig
curl -sSfL -o /tmp/nfpm.tar.gz \
    "https://github.com/goreleaser/nfpm/releases/download/v$nfpm_version/nfpm_${nfpm_version}_Linux_x86_64.tar.gz"
echo "$nfpm_sha256  /tmp/nfpm.tar.gz" | sha256sum -c -
tar -C /usr/local/bin -xzf /tmp/nfpm.tar.gz nfpm
if ! command -v cargo >/dev/null; then
    curl -sSf https://sh.rustup.rs | sh -s -- -y --profile minimal
fi
export PATH="$HOME/.cargo/bin:$PATH"
echo "::endgroup::"

stage="$(mktemp -d)"
pkg="$stage/poe-waytrade-$version-x86_64"

echo "::group::Layer"
# shellcheck disable=SC1091 # the toolset's own script
. /opt/rh/gcc-toolset-15/enable
build="$(mktemp -d)"
# lib, not EL9's lib64: the same layout as the Arch package, which
# install.sh expects.
cmake -S "$root" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib
cmake --build "$build"
DESTDIR="$pkg" cmake --install "$build"
echo "::endgroup::"

echo "::group::Daemon"
CARGO_TARGET_DIR="$build/cargo" cargo build --locked --release --manifest-path "$root/daemon/Cargo.toml"
install -Dm755 "$build/cargo/release/poe-waytrade-daemon" "$pkg/usr/bin/poe-waytrade-daemon"
echo "::endgroup::"

echo "::group::Other files"
install -Dm644 -t "$pkg/usr/lib/systemd/user" \
    "$root/packaging/poe-waytrade-daemon.service" "$root/packaging/poe-waytrade-daemon.socket"
install -Dm644 "$root/packaging/ocrs-models-NOTICE.md" "$pkg/usr/share/licenses/poe-waytrade/ocrs-models-NOTICE.md"
# The OCR models, checked against the hashes the PKGBUILD pins.
# shellcheck disable=SC1091,SC2034,SC2154 # the PKGBUILD reads startdir and sets source and sha256sums
(
    startdir="$root/packaging/arch"
    . "$root/packaging/arch/PKGBUILD"
    for i in "${!source[@]}"; do
        file="$pkg/usr/share/poe-waytrade/ocrs/${source[$i]##*/}"
        mkdir -p "${file%/*}"
        curl -sSfL -o "$file" "${source[$i]}"
        echo "${sha256sums[$i]}  $file" | sha256sum -c -
        chmod 644 "$file"
    done
)
install -m755 "$root/packaging/install.sh" "$pkg/install.sh"
echo "::endgroup::"

# Without debug info, as makepkg ships the Arch package's.
strip --strip-unneeded "$pkg/usr/lib/libVkLayer_poe_waytrade.so" "$pkg/usr/bin/poe-waytrade-daemon"

echo "::group::Checks"
"$root/.github/scripts/check-exports.sh" "$pkg/usr/lib/libVkLayer_poe_waytrade.so"
for f in "$pkg/usr/lib/libVkLayer_poe_waytrade.so" "$pkg/usr/bin/poe-waytrade-daemon"; do
    newest="$(objdump -T "$f" | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -1)"
    echo "${f##*/} needs glibc $newest"
    if [ "$(printf '%s\n%s\n' "$newest" "$max_glibc" | sort -V | tail -1)" != "$max_glibc" ]; then
        echo "${f##*/} needs glibc $newest, newer than $max_glibc" >&2
        exit 1
    fi
done
"$pkg/usr/bin/poe-waytrade-daemon" --version
echo "::endgroup::"

mkdir -p "$root/dist"
# Owned by root in the archive: a CI user's uid would otherwise land on
# whatever the files are unpacked into.
tar -C "$stage" --owner=0 --group=0 --numeric-owner --sort=name \
    -czf "$root/dist/poe-waytrade-$version-x86_64.tar.gz" "poe-waytrade-$version-x86_64"
# nfpm expands ${VERSION} itself, but not ${STAGE} in file paths.
sed "s|\${STAGE}|$pkg|g" "$root/packaging/nfpm/nfpm.yaml" >"$build/nfpm.yaml"
for format in deb rpm; do
    VERSION="$version" nfpm package -f "$build/nfpm.yaml" -p "$format" -t "$root/dist/"
done
rm -rf "$stage" "$build"
ls -l "$root/dist"
