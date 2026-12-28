#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Build/package the pinned compositor, without installing onto the build host.
set -euo pipefail
ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
source_dir="$ROOT_DIR/wexcomp"
build_dir="${WEXCOMP_BUILD_DIR:-$ROOT_DIR/build/wexcomp}"
out_dir="${OUT_DIR:-$ROOT_DIR/installer/live-build/config/packages.chroot}"
test -f "$source_dir/meson.build" || { echo 'Initialize the wexcomp submodule first.' >&2; exit 1; }
git -C "$source_dir" diff --quiet HEAD -- || { echo 'Compositor source has uncommitted changes.' >&2; exit 1; }
# SceneFX is linked statically into wexcomp-fx and its MIT notice must ship with it: check before the long builds
test -f "$source_dir/subprojects/scenefx/LICENSE" || { echo 'The vendored SceneFX has no LICENSE; its notice must ship with wexcomp-fx.' >&2; exit 1; }
revision=$(git -C "$source_dir" rev-parse HEAD)
# the commit's time before its hash, so that a later commit always has the higher version (a hash alone does not sort);
# "wex" sorts after the "git" of the older versions (0.8.3+git<hash>), so an installed one is upgraded
commit_time=$(TZ=UTC git -C "$source_dir" log -1 --format=%cd --date=format-local:%Y%m%d%H%M%S HEAD)
# OS-154: the same commit gives the same package, bit by bit (package-wine.sh, set_source_date; here the source is never dirty)
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$source_dir" log -1 --format=%ct HEAD)}" TZ=UTC
umask 022
fx_build_dir="${WEXCOMP_FX_BUILD_DIR:-${build_dir}-fx}"
# nor does the folder: the debug information has /usr/src/wineexplorer/build/... for it, as Wine's (installer/configure-wine.sh)
mapped() { echo "${CFLAGS:-} -fdebug-prefix-map=$(realpath -m "$1")=/usr/src/wineexplorer/build/$2"; }
if [ ! -f "$build_dir/build.ninja" ]; then
    CFLAGS=$(mapped "$build_dir" wexcomp) meson setup "$build_dir" "$source_dir" --prefix=/usr/local -Dxwayland=enabled -Dman-pages=disabled -Dtest=disabled
fi
# The second build has SceneFX (backdrop blur and the material blend on a GPU). A SceneFX build runs only on SceneFX's own
# renderer (GLES2), so it is a separate binary, wexcomp-fx; wexcomp stays the plain build (pixman where there is no GPU).
# The session script starts wexcomp-fx when a DRM render node is accessible and wexcomp otherwise.
if [ ! -f "$fx_build_dir/build.ninja" ]; then
    # SceneFX is linked in statically (the vendored subproject would otherwise be a private libscenefx-0.3.so that the
    # package would have to install and dpkg-shlibdeps could not find)
    CFLAGS=$(mapped "$fx_build_dir" wexcomp-fx) meson setup "$fx_build_dir" "$source_dir" --prefix=/usr/local -Dxwayland=enabled -Dman-pages=disabled -Dtest=disabled \
        -Dscenefx=enabled -Dscenefx:default_library=static
fi
# A stale build of a different checkout must not silently supply the ISO binary.
for d in "$build_dir" "$fx_build_dir"; do
    meson introspect --buildsystem-files "$d" |
        python3 -c 'import json,sys,os; expected=os.path.realpath(sys.argv[1]); assert any(os.path.realpath(p)==expected for p in json.load(sys.stdin)), "Compositor build belongs to another source tree"' "$source_dir/meson.build"
    meson compile -C "$d"
done

stage=$(mktemp -d "${TMPDIR:-/tmp}/wexcomp-package.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
package_dir="$stage/debian/wexcomp"
mkdir -p "$package_dir/DEBIAN" "$package_dir/usr/local/bin" "$package_dir/usr/share/doc/wexcomp" "$out_dir"
install -m755 "$build_dir/labwc" "$package_dir/usr/local/bin/wexcomp"
install -m755 "$fx_build_dir/labwc" "$package_dir/usr/local/bin/wexcomp-fx"
install -m644 "$source_dir/LICENSE" "$package_dir/usr/share/doc/wexcomp/copyright"
# the vendored SceneFX (MIT) is linked into wexcomp-fx, so its notice ships with it: a missing file ends the build
install -m644 "$source_dir/subprojects/scenefx/LICENSE" "$package_dir/usr/share/doc/wexcomp/scenefx-LICENSE"
if [ -f "$source_dir/subprojects/libsfdo/LICENSE" ]; then
    install -m644 "$source_dir/subprojects/libsfdo/LICENSE" "$package_dir/usr/share/doc/wexcomp/libsfdo-LICENSE"
fi
printf '%s\n' "$revision" > "$package_dir/usr/share/doc/wexcomp/source-commit"
cat > "$stage/debian/control" <<'EOF'
Source: wexcomp
Section: x11
Priority: optional
Maintainer: WineExplorer contributors <wineexplorer@localhost>

Package: wexcomp
Architecture: any
Description: WineExplorer Wayland compositor
EOF
depends=$(cd "$stage" && dpkg-shlibdeps -O -e "$package_dir/usr/local/bin/wexcomp" -e "$package_dir/usr/local/bin/wexcomp-fx")
depends=${depends#shlibs:Depends=}
cat > "$package_dir/DEBIAN/control" <<EOF
Package: wexcomp
Version: 0.8.3+wex${commit_time}.${revision:0:12}-1
Architecture: $(dpkg --print-architecture)
Section: x11
Priority: optional
Maintainer: WineExplorer contributors <wineexplorer@localhost>
Depends: $depends, xwayland, libseat1, dbus-user-session
Description: WineExplorer Wayland compositor
 The project's pinned labwc fork, including its private shell socket and
 native window grouping. X11 remains the default WineExplorer session.
EOF
dpkg-deb --build --root-owner-group "$package_dir" "$out_dir/wexcomp_0.8.3+wex${commit_time}.${revision:0:12}-1_amd64.deb"
