#!/bin/bash
# Helper for releases, used by .github/workflows/release.yml. See docs/releasing.md.
#
#   tools/release.sh version             print the version of meson.build
#   tools/release.sh check vX.Y.Z[-rc.N] check that a tag can be released, print its version
#   tools/release.sh notes VERSION       print the section of CHANGELOG.md for a version
#   tools/release.sh build VERSION DIR   build and test everything, write the tarball to DIR

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)

die()
{
    echo "error: $*" >&2
    exit 1
}

meson_version()
{
    local version
    version=$(sed -n "s/^project('vkBasalt',.* version : '\([^']*\)'.*/\1/p" "$root/meson.build")
    [[ $version =~ ^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$ ]] || die "meson.build has no version of the form X.Y.Z"
    echo "$version"
}

changelog_heading()
{
    # "## 0.4.0 - 2026-01-31"
    awk -v version="$1" '$1 == "##" && $2 == version { print; exit }' "$root/CHANGELOG.md"
}

check()
{
    local tag=$1 version base heading
    [[ $tag =~ ^v([0-9]+\.[0-9]+\.[0-9]+)(-rc\.[1-9][0-9]*)?$ ]] || die "the tag '$tag' is not of the form vX.Y.Z or vX.Y.Z-rc.N"
    base=${BASH_REMATCH[1]}
    version=${tag#v}

    [[ $base == "$(meson_version)" ]] || die "the tag '$tag' doesn't match the version $(meson_version) in meson.build"

    heading=$(changelog_heading "$base")
    [[ -n $heading ]] || die "CHANGELOG.md has no section for $base"
    # a release candidate may still be unreleased
    if [[ $version == "$base" ]]; then
        [[ $heading =~ ^##\ [0-9.]+\ -\ [0-9]{4}-[0-9]{2}-[0-9]{2}$ ]] || die "the section for $base in CHANGELOG.md has no release date"
    fi
    echo "$version"
}

notes()
{
    # release candidates use the section of the final version
    local base=${1%%-*} text
    text=$(awk -v version="$base" '
        $1 == "##" { found = ($2 == version); next }
        /^\[[^]]*\]: / { next }
        found { print }' "$root/CHANGELOG.md")
    [[ $text == *[![:space:]]* ]] || die "CHANGELOG.md has no notes for $base"
    # without the empty lines at the start, $() already removed those at the end
    sed '/./,$!d' <<< "$text"
}

# build_arch NAME BITS [meson options]
build_arch()
{
    local arch=$1 bits=$2
    shift 2
    # /usr makes the library look for the system-wide config in /etc
    meson setup --buildtype=release --prefix=/usr --libdir="lib/vkbasalt/$arch" -Dwith_json=false "$@" "$work/build-$arch" "$root"
    ninja -C "$work/build-$arch" ${JOBS:+-j "$JOBS"}
    meson test -C "$work/build-$arch" --print-errorlogs
    DESTDIR="$work/install-$arch" meson install -C "$work/build-$arch" --no-rebuild

    install -D -m 755 -s "$work/install-$arch/usr/lib/vkbasalt/$arch/libvkbasalt.so" "$stage/lib/vkbasalt/$arch/libvkbasalt.so"
    # only built for 64 bit
    if [[ -e $work/install-$arch/usr/bin/vkbasalt-shader-check ]]; then
        install -D -m 755 -s "$work/install-$arch/usr/bin/vkbasalt-shader-check" "$stage/bin/vkbasalt-shader-check"
    fi

    # A path relative to the json makes the tarball independent of the prefix and of the search path of ld.so.
    # That needs one json for every architecture. Both use the same name, so that the layer isn't
    # loaded twice if it is also installed by the distro. library_arch tells the loader which one to use.
    python3 - "$root/config/vkBasalt.json.in" "$stage/share/vulkan/implicit_layer.d/vkBasalt.$arch.json" "$arch" "$bits" << 'EOF'
import json, os, sys

source, target, arch, bits = sys.argv[1:]
with open(source, encoding="utf-8") as file:
    manifest = json.load(file)
manifest["file_format_version"] = "1.2.1"  # the first one with library_arch
manifest["layer"]["library_path"] = f"../../../lib/vkbasalt/{arch}/libvkbasalt.so"
manifest["layer"]["library_arch"] = bits
os.makedirs(os.path.dirname(target), exist_ok=True)
with open(target, "w", encoding="utf-8") as file:
    json.dump(manifest, file, indent=2)
    file.write("\n")
EOF
}

build()
{
    local version=$1 output name doc
    [[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?$ ]] || die "'$version' is not a version"
    mkdir -p "$2"
    output=$(cd "$2" && pwd)
    name="vkBasalt-$version-x86_64.tar.gz"

    # the same commit always gives the same timestamps
    local epoch=${SOURCE_DATE_EPOCH:-}
    [[ -n $epoch ]] || epoch=$(git -c safe.directory='*' -C "$root" log -1 --format=%ct)

    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
    stage="$work/stage"
    umask 022

    build_arch x86_64 64
    # without SSE the results of float calculations depend on the optimizations
    local flags="-m32 -msse2 -mfpmath=sse"
    CFLAGS=$flags CXXFLAGS=$flags LDFLAGS=-m32 PKG_CONFIG_LIBDIR=/usr/lib/i386-linux-gnu/pkgconfig:/usr/share/pkgconfig build_arch i386 32 -Dwith_tools=false

    # The config is only an example, a file in share/vkBasalt would be used by the layer.
    doc="$stage/share/doc/vkbasalt"
    install -D -m 644 "$root/config/vkBasalt.conf" "$doc/vkBasalt.conf.example"
    install -m 644 "$root/README.md" "$root/CHANGELOG.md" "$root/LICENSE" "$doc"
    install -m 644 "$root/src/imgui/LICENSE.txt" "$doc/LICENSE.imgui"
    install -m 644 "$root/src/reshade/LICENSE.md" "$doc/LICENSE.reshade"
    # the README links to these
    install -D -m 644 -t "$doc/docs" "$root"/docs/*.md

    # Only files, no directories. Otherwise tar would change the permissions of the directories in the prefix.
    (cd "$stage" && find . -type f -printf '%P\n' | LC_ALL=C sort) |
        tar -C "$stage" --files-from=- --mtime="@$epoch" --owner=0 --group=0 --numeric-owner --format=gnu -cf - |
        gzip -9n > "$output/$name"
    (cd "$output" && sha256sum "$name" > SHA256SUMS)

    echo "newest required symbol versions:"
    find "$stage" \( -name '*.so' -o -path '*/bin/*' \) -exec objdump -T {} + | grep -o 'GLIBC\(XX\)\?_[0-9.]*' | sort -uV | awk -F_ '{ v[$1] = $0 } END { for (i in v) print "  " v[i] }'
    tar -tvzf "$output/$name"
}

case "${1:-}:$#" in
    version:1) meson_version ;;
    check:2) check "$2" ;;
    notes:2) notes "$2" ;;
    build:3) build "$2" "$3" ;;
    *) sed -n '2,/^$/s/^# \{0,1\}//p' "${BASH_SOURCE[0]}" >&2; exit 2 ;;
esac
