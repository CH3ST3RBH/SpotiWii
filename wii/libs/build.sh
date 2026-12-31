#!/bin/bash
# Builds Mbed TLS and curl for the Wii into libs/out. Takes a few minutes.
# Needs devkitPPC, plus dpkg-dev, make and python3 on Debian or Ubuntu.
set -euo pipefail
cd "$(dirname "$0")"
here=$PWD out=$PWD/out work=$PWD/work
: "${DEVKITPRO:=/opt/devkitpro}"
export PATH=$PATH:$DEVKITPRO/devkitPPC/bin
# A fixed date, because Ubuntu's normal servers drop these versions when they're updated.
pool=https://snapshot.ubuntu.com/ubuntu/20261231T000000Z/pool
machine="-DGEKKO -mrvl -mcpu=750 -meabi -mhard-float"

rm -rf "$out" "$work"
mkdir -p "$out/lib" "$out/include" "$work"
cd "$work"
fetch() { # folder, version, sha256 of the .dsc file
	local name; name=$(basename "$1")
	curl -fsSO "$pool/$1/${name}_$2.dsc"
	echo "$3  ${name}_$2.dsc" | sha256sum -c -
	# The .dsc file lists the checksums of the rest, which dpkg-source checks.
	sed -n '/^Checksums-Sha256/,/^Files/s/^ [0-9a-f]* [0-9]* //p' "${name}_$2.dsc" |
		while read -r file; do curl -fsSO "$pool/$1/$file"; done
	dpkg-source --no-check -x "${name}_$2.dsc" "$name"
}
fetch universe/m/mbedtls 2.28.8-1 40dc28f22291e73ecf5bc72c713fece29243ab23ac429103d851b55d1c33497d
fetch main/c/curl 8.5.0-2ubuntu10.18 14478d20929b3e3869220a722340de378dd1c4b30ee98634efb2ce2b33ba59d2

cp "$here/mbedtls_wii.h" mbedtls/include/mbedtls/user_config_wii.h
mkdir mbedtls/wii
(cd mbedtls/wii
for file in ../library/*.c; do
	echo "$file"
done | xargs -P"$(nproc)" -I{} sh -c "powerpc-eabi-gcc -O2 -ffunction-sections -fdata-sections $machine \
	-I$DEVKITPRO/libogc/include -I../include -I../library \
	'-DMBEDTLS_USER_CONFIG_FILE=\"mbedtls/user_config_wii.h\"' -c {} -o \$(basename {} .c).o"
powerpc-eabi-ar rcs "$out/lib/libmbedtls.a" *.o)
cp -r mbedtls/include/. "$out/include"

# curl's setup looks for two more Mbed TLS files and a random number source.
mkdir stub
echo 'int mbedtls_unused;' > stub/empty.c
echo 'int mbedtls_hardware_poll(void) { return -1; }' > stub/random.c
for name in empty random; do powerpc-eabi-gcc $machine -c stub/$name.c -o stub/$name.o; done
for name in mbedx509 mbedcrypto; do powerpc-eabi-ar rcs stub/lib$name.a stub/empty.o; done
powerpc-eabi-ar rcs stub/librandomstub.a stub/random.o

patch -d curl -p1 < "$here/curl-wii.patch"
mkdir curl/wii
cd curl/wii
CC=powerpc-eabi-gcc AR=powerpc-eabi-ar RANLIB=powerpc-eabi-ranlib \
CFLAGS="-O2 -ffunction-sections -fdata-sections $machine" \
CPPFLAGS="-I$DEVKITPRO/libogc/include -I$out/include -DMBEDTLS_USER_CONFIG_FILE='\"mbedtls/user_config_wii.h\"'" \
LDFLAGS="$machine -L$DEVKITPRO/libogc/lib/wii -L$out/lib -L$work/stub" \
LIBS="-lmbedtls -lrandomstub -logc -lm" \
../configure --host=powerpc-eabi --disable-shared --enable-static --with-mbedtls="$out" \
	--enable-websockets --without-ca-bundle --without-ca-path --disable-threaded-resolver \
	--without-{libpsl,zlib,brotli,zstd,nghttp2,libidn2} \
	--disable-{ipv6,unix-sockets,ftp,file,ldap,rtsp,dict,telnet,tftp,pop3,imap,smb,smtp,gopher,mqtt,manual,ntlm,socketpair,libcurl-option} \
	> configure.log || { tail configure.log; exit 1; }
make -s -j"$(nproc)" -C lib libcurl.la
cp lib/.libs/libcurl.a "$out/lib"
cp -r ../include/curl "$out/include"
rm -rf "$work"
echo "Done: $out"
