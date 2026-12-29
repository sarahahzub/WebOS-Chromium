#!/usr/bin/env bash
# build-libs.sh DIR: builds the four libraries that TVs before webOS 4.4 lack, for mkipk.py --old-tv-libs. DIR is an empty
# working folder. Only the four libraries and their notices ship.
set -eo pipefail
umask 022
ROOT=$(cd "$(dirname "$0")"/../.. && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "${1:?pass a working directory}"
cd "$1"
fetch() {
  local file=${1##*/} url=$1
  file=${2:-$file}
  if [[ ! -f "$file" ]]; then
    curl -fLsS --retry 3 -o "$file" "$url"
  fi
}
archive=https://archive.debian.org/debian/pool/main
pool=https://deb.debian.org/debian/pool/main
for pkg in libc6 libc6-dev; do
  fetch "$archive/g/glibc/${pkg}_2.19-18+deb8u10_armel.deb"
done
for pkg in libffi6 libffi-dev; do
  fetch "$archive/libf/libffi/${pkg}_3.2.1-6_armel.deb"
done
fetch "$pool/d/dbus/dbus_1.14.10.orig.tar.xz"
fetch "$pool/libx/libxkbcommon/libxkbcommon_1.7.0.orig.tar.xz"
fetch "$pool/w/wayland/wayland_1.23.1.orig.tar.gz"
fetch https://codeload.github.com/illiliti/libudev-zero/tar.gz/841e23817fbf79715c8dfa7c1edc30050cb7153c udev.tar.gz
sha256sum -c - <<'SUMS'
fe1beac9ff010229e4d075430a89d6f19bdac4510c14c47f7717927c51ad2399  libc6-dev_2.19-18+deb8u10_armel.deb
0b53023e421022a6b25b0e63cbfe1bd15df01cd41bf8cc62a1de8e375a674ebd  libc6_2.19-18+deb8u10_armel.deb
1b45365e4335c6dfd66f80aafb7e67ac48f0fe6b863938c62fe6dc83677b7690  libffi-dev_3.2.1-6_armel.deb
80d1bfdcfad5072615afdce5cae57ade3c2039ff544465b74cd4df3473ee3f61  libffi6_3.2.1-6_armel.deb
ba1f21d2bd9d339da2d4aa8780c09df32fea87998b73da24f49ab9df1e36a50f  dbus_1.14.10.orig.tar.xz
65782f0a10a4b455af9c6baab7040e2f537520caa2ec2092805cdfd36863b247  libxkbcommon_1.7.0.orig.tar.xz
158ec49af498f2558c7fbf7e8b070d010d4e270cc6076003a18a6c813f87e244  wayland_1.23.1.orig.tar.gz
3cfc1ce9a523a5bdd4465b57c288788085ad7f08d813d78b593eea67394a7cf3  udev.tar.gz
SUMS
for pkg in libc6 libc6-dev libffi6; do dpkg-deb -x "${pkg}"_*.deb libc6_2.19; done
dpkg-deb -x libffi-dev_*.deb libffi-dev_3.2.1-6
for file in *.orig.tar.*; do tar xf "$file"; done
mkdir libudev-zero licenses
tar xf udev.tar.gz -C libudev-zero --strip-components=1
cp dbus-1.14.10/COPYING licenses/dbus.txt
cp wayland-1.23.1/COPYING licenses/wayland.txt
cp libxkbcommon-1.7.0/LICENSE licenses/xkbcommon.txt
cp libudev-zero/LICENSE licenses/libudev-zero.txt
cat > licenses/webos3.txt <<'NOTICES'
The webOS 3 build includes D-Bus 1.14.10 (Academic Free License 2.1),
libxkbcommon 1.7.0, libudev-zero 841e238 and Wayland 1.23.1 with
XInput protocol descriptors from source/tvproto/tv-stubs.xml.
Wayland is changed for the request numbers of webOS 3 (wayland-old-text-model.patch).
Source URLs, checksums and build instructions are in source/tools/legacy/build-libs.sh
in https://github.com/sarahahzub/WebOS-Chromium.
NOTICES
TOP=$PWD
S=$TOP/libc6_2.19
M=arm-linux-gnueabi
OUT=$TOP/out
mkdir -p "$OUT"
cat > "$TOP/cross-gcc" <<EOF
#!/bin/sh
exec $M-gcc --sysroot=$S -B$S/usr/lib/$M/ -isystem $S/usr/include/$M -isystem $S/usr/include -idirafter /usr/$M/include -L$S/lib/$M -Wl,-rpath-link,$S/lib/$M -Wl,-rpath-link,$S/usr/lib/$M -mfloat-abi=softfp -march=armv7-a -mfpu=neon -Os -fPIC "\$@"
EOF
chmod +x "$TOP/cross-gcc"
export CC=$TOP/cross-gcc
(
cd dbus-1.14.10
./configure --host=$M --prefix=/usr --disable-static --disable-tests --disable-asserts --disable-xml-docs --disable-doxygen-docs --disable-ducktype-docs --disable-systemd --disable-launchd --disable-x11-autolaunch --without-x --disable-selinux --disable-apparmor --disable-libaudit --disable-modular-tests --disable-verbose-mode --disable-inotify --disable-kqueue --disable-user-session EXPAT_CFLAGS=-I/nonexistent EXPAT_LIBS=-lexpat PKG_CONFIG_LIBDIR=/nonexistent ac_cv_have_abstract_sockets=yes
make -j3 -C dbus libdbus-1.la
cp -L dbus/.libs/libdbus-1.so.3 "$OUT/"
)
(
PROTO=$ROOT/tvproto/tv-stubs.xml
FFI=$TOP/libffi-dev_3.2.1-6/usr/include/$M
cd wayland-1.23.1
patch -p1 < "$HERE/wayland-old-text-model.patch"
echo '#define HAVE_ACCEPT4 1' > config.h
sed -e 's/@WAYLAND_VERSION_MAJOR@/1/g;s/@WAYLAND_VERSION_MINOR@/23/g;s/@WAYLAND_VERSION_MICRO@/1/g;s/@WAYLAND_VERSION@/1.23.1/g' src/wayland-version.h.in > wayland-version.h
wayland-scanner client-header protocol/wayland.xml wayland-client-protocol.h
wayland-scanner -c client-header protocol/wayland.xml wayland-client-protocol-core.h
wayland-scanner public-code protocol/wayland.xml wayland-protocol.c
python3 - "$PROTO" <<'PY'
import sys,xml.etree.ElementTree as xml
p=xml.parse(sys.argv[1])
for x in list(p.getroot()):
    if x.get('name') not in ('wl_webos_xinput','wl_webos_xinput_extension'):
        p.getroot().remove(x)
assert len(p.getroot())==2
p.write('xinput.xml')
PY
wayland-scanner public-code xinput.xml xinput.c
"$CC" -I. -Isrc -I"$FFI" -std=gnu11 -fvisibility=hidden -shared -Wl,-z,defs -Wl,-soname,libwayland-client.so.0 -o "$OUT/libwayland-client.so.0" src/wayland-{client,os,util}.c src/connection.c wayland-protocol.c xinput.c -l:libffi.so.6 -pthread -lm -lrt
)
(
echo 'LIBUDEV_183 { global: udev_*; local: *; };' >udev.map
make -j2 -C libudev-zero CC="$CC" LDFLAGS="-Wl,--version-script=$TOP/udev.map -Wl,-z,defs" libudev.so.1
cp libudev-zero/libudev.so.1 "$OUT/"
)
(
cat > cross.ini <<EOF
[binaries]
c = '$CC'
ar = '$M-ar'
strip = '$M-strip'
[host_machine]
system = 'linux'
cpu_family = 'arm'
cpu = 'armv7'
endian = 'little'
EOF
meson setup build-xkb libxkbcommon-1.7.0 --cross-file cross.ini --prefix=/usr -Dbuildtype=minsize -Denable-x11=false -Denable-docs=false -Denable-tools=false -Denable-wayland=false -Denable-xkbregistry=false -Denable-bash-completion=false -Dxkb-config-root=/usr/share/X11/xkb
ninja -j3 -C build-xkb libxkbcommon.so.0.0.0
cp -L build-xkb/libxkbcommon.so.0.0.0 "$OUT/libxkbcommon.so.0"
)
"$M-strip" --strip-unneeded "$OUT"/*.so.*
for file in "$OUT"/*.so.*; do
  "$M-readelf" -d "$file" | grep NEEDED
  highest=$("$M-readelf" -V "$file" | grep -Eo 'GLIBC_[0-9.]+' | sort -V | tail -1)
  dpkg --compare-versions "${highest#GLIBC_}" le 2.19 || exit 1
done
