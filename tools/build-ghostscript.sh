#!/bin/sh
# The Ghostscript Blue.app and the AppImages carry (to make the PDFs of what Mac OS prints), built from its source: on
# macOS for an older macOS than Homebrew's (as tools/macos-deps.sh builds the libraries), on Linux in the old
# distribution the AppImage is built on (tools/package-linux.sh --setup runs this).
# Into PREFIX: PREFIX/ghostscript/gs, one executable (Ghostscript's initialization files, CMaps, ICC profiles and
# fonts are compiled into it, so it needs no files beside it, and loads only the system's libraries: libSystem and
# libiconv on macOS, glibc on Linux), with its licences in PREFIX/share/licenses/Ghostscript. Needs curl, tar with
# xz, make and a C compiler. On macOS, MACOSX_DEPLOYMENT_TARGET is 11.0 unless set, and the architecture this
# Mac's or ARCH's (x86_64 on Apple silicon runs its checks in Rosetta); `make app GS=PREFIX` bundles it.
#
# Ghostscript is under the GNU AGPL, version 3 or later (or Artifex's commercial licences). Blue is under the AGPL
# too, and runs it as a program of its own, which is how Artifex asks that it be used (see docs/printing.md).
# PREFIX/share/sources keeps its exact source: the tarball (checked by SHA-256, and fetched only if it isn't there
# already) and this script, with SOURCES saying what each is for (tools/package-macos.sh sources and
# tools/package-linux.sh take them) and SHA256SUMS their sums.
set -eu

GS_VERSION=10.08.0
GS_SHA256=c20492bc8ebb96c87fa2e52a0926e1cda8cde95d66145e018ac713fed5da38cf
GS_FILE=ghostscript-$GS_VERSION.tar.xz
GS_TAG=gs$(echo "$GS_VERSION" | tr -d .)
GS_URL=https://github.com/ArtifexSoftware/ghostpdl-downloads/releases/download/$GS_TAG/$GS_FILE

die() {
	echo "build-ghostscript: $*" >&2
	exit 1
}

if [ $# -ne 1 ]; then
	echo "usage: $0 PREFIX" >&2
	exit 2
fi
mkdir -p "$1"
prefix=$(cd "$1" && pwd)

sha256() {
	if command -v sha256sum > /dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi
}

jobs=$(getconf _NPROCESSORS_ONLN)
os=$(uname -s)
# Only these flags: Ghostscript isn't Blue's, and an inherited -Werror (CI builds Blue with it) would stop it on any
# warning another compiler raises
flags="-O2"
if [ "$os" = Darwin ]; then
	: "${MACOSX_DEPLOYMENT_TARGET:=11.0}"
	export MACOSX_DEPLOYMENT_TARGET
	arch=${ARCH:-$(uname -m)}
	# (a function newer than MACOSX_DEPLOYMENT_TARGET would be missing on the older macOS, where calling it crashes)
	flags="$flags -Werror=unguarded-availability-new"
	[ "$arch" = "$(uname -m)" ] || flags="$flags -arch $arch"
	[ "$arch" = "$(uname -m)" ] || export LDFLAGS="-arch $arch ${LDFLAGS:-}"
fi
export CFLAGS="$flags" CXXFLAGS="$flags"
# (what's built here only, not the system's or Homebrew's)
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
unset PKG_CONFIG_PATH CPATH LIBRARY_PATH 2>/dev/null || true
work=$(mktemp -d "${TMPDIR:-/tmp}/blue-gs.XXXXXX")
trap 'rm -rf "$work"' EXIT

src=$prefix/share/sources
mkdir -p "$src"
cmp -s "$0" "$src/build-ghostscript.sh" || cp "$0" "$src/build-ghostscript.sh"
: > "$work/SOURCES"

echo "build-ghostscript: Ghostscript $GS_VERSION ($(date +%H:%M:%S))"
if ! echo "$GS_SHA256  $src/$GS_FILE" | sha256 -c - > /dev/null 2>&1; then
	curl -sSfL -o "$work/$GS_FILE" "$GS_URL"
	echo "$GS_SHA256  $work/$GS_FILE" | sha256 -c - > /dev/null || die "$GS_FILE: not the file expected (SHA-256)"
	mv "$work/$GS_FILE" "$src/$GS_FILE"
fi
tar -xf "$src/$GS_FILE" -C "$work"
gs=$work/ghostscript-$GS_VERSION

# Only what Blue uses: PDF and PNG output (a PostScript job in, a PDF out), and no X11, CUPS, fontconfig, Tesseract,
# D-Bus, GTK, libidn or libpaper (the libraries it loads are the system's alone)
(cd "$gs" && ./configure --prefix="$prefix/ghostscript-unused" \
	--disable-cups --disable-fontconfig --disable-dbus --disable-gtk --without-x --without-libidn \
	--without-libpaper --without-tesseract --without-ijs --without-pdftoraster --without-urf \
	--disable-contrib --with-drivers=PS,PNG > "$work/configure.log" 2>&1) ||
	{ tail -30 "$work/configure.log"; die "Ghostscript wouldn't configure"; }
(cd "$gs" && make -j "$jobs" > "$work/make.log" 2>&1) || { tail -30 "$work/make.log"; die "Ghostscript wouldn't build"; }
[ -x "$gs/bin/gs" ] || die "no bin/gs was built"

mkdir -p "$prefix/ghostscript"
cp "$gs/bin/gs" "$prefix/ghostscript/gs"
chmod 755 "$prefix/ghostscript/gs"
[ "$os" = Darwin ] || strip --strip-unneeded "$prefix/ghostscript/gs"

# The system's libraries only (glibc's, or macOS's libSystem and libiconv)
if [ "$os" = Darwin ]; then
	for ref in $(otool -L "$prefix/ghostscript/gs" | tail -n +2 | awk '{ print $1 }'); do
		case $ref in /usr/lib/* | /System/*) ;; *) die "gs loads $ref (it should load only the system's libraries)" ;; esac
	done
else
	for lib in $(readelf -d "$prefix/ghostscript/gs" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
		case $lib in
		libc.so.* | libm.so.* | libdl.so.* | libpthread.so.* | librt.so.* | ld-linux*.so.*) ;;
		*) die "gs needs $lib (it should need only glibc's libraries)" ;;
		esac
	done
fi
"$prefix/ghostscript/gs" --version | grep -q "^$GS_VERSION\$" || die "the gs built isn't $GS_VERSION"

# Its licences: Ghostscript's own (LICENSE says which files are whose, doc/COPYING is the AGPL), the notice of the
# fallback font it carries (Apache-2.0), and those of the libraries built into it
lic=$prefix/share/licenses/Ghostscript
rm -rf "$lic"
mkdir -p "$lic"
cp "$gs/LICENSE" "$gs/doc/COPYING" "$gs/DroidSansFallback.NOTICE" "$lic/"
# (each library's licence as <library>-<file>; the IJG's is in its README, FreeType's is its FTL, one of two it offers)
for f in brotli/LICENSE extract/COPYING freetype/LICENSE.TXT freetype/docs/FTL.TXT jbig2dec/LICENSE jbig2dec/COPYING \
	 jpeg/README lcms2mt/COPYING libpng/LICENSE openjpeg/LICENSE tiff/LICENSE.md zlib/LICENSE; do
	[ -f "$gs/$f" ] || die "$f: not in Ghostscript's source"
	cp "$gs/$f" "$lic/$(dirname "$f" | tr / -)-$(basename "$f")"
done
cat > "$lic/README.txt" << EOF
Ghostscript $GS_VERSION: $GS_URL

GPL Ghostscript is free software under the GNU Affero General Public License, version 3 or later (COPYING). LICENSE
says which of its files are whose: the CMap files are Adobe's, the fonts are the AGPL's with an exception for
documents that use them, and the fallback font (DroidSansFallback.NOTICE) is Apache-2.0. The libraries built into it,
each with its own licence, are here as <library>-<file>: Brotli, extract, FreeType (its FTL, or the GPL version 2),
JBIG2dec, the Independent JPEG Group's, LittleCMS (lcms2mt), libpng, OpenJPEG, libtiff and zlib.

Blue runs it as a separate program, to make PDFs of what Mac OS prints. Its exact source is in
Blue-third-party-sources.tar.gz, with the script that built it (https://github.com/mcbridet/Blue/releases).
EOF

recipe="Blue's tools/build-ghostscript.sh, which built it"
agpl=AGPL-3.0-or-later
printf '%s\t%s\t%s\t%s\t%s\t%s\n' gs Ghostscript "$GS_VERSION" "$agpl" "$GS_FILE" "$GS_URL" >> "$work/SOURCES"
printf '%s\t%s\t%s\t%s\t%s\t%s\n' gs Ghostscript "$GS_VERSION" "$agpl" build-ghostscript.sh "$recipe" >> "$work/SOURCES"

echo "build-ghostscript: done ($(date +%H:%M:%S)): $(du -h "$prefix/ghostscript/gs" | cut -f1) ${arch:-$(uname -m)}"

# The sources' list, and their sums
mv "$work/SOURCES" "$src/SOURCES"
(cd "$src" && for f in $(cut -f5 SOURCES | sort -u); do sha256 "$f"; done) > "$work/SHA256SUMS"
mv "$work/SHA256SUMS" "$src/SHA256SUMS"
