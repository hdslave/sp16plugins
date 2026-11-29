# SPDX-License-Identifier: MIT
#
# A cross toolchain for sp16plugins plug-ins on the SP-16 (SPEC 1.3): GCC for 32-bit ARMv7-A (Cortex-A9 with NEON,
# the softfp calling convention) against a glibc 2.13 sysroot from Debian 7 "wheezy" armel, so that what it builds
# needs no newer C library than the unit has.
#
#   /opt/sp16/toolchain   binutils and GCC for C and C++, commands prefixed arm-linux-gnueabi-
#   /opt/sp16/sysroot     wheezy armel's libc6, libc6-dev and linux-libc-dev
#   qemu-arm              runs ARM programs (a cross-built checker, tests) on the build machine
#   cmake, ninja, python3 for the template (template/cmake/sp16plugins-unit.cmake, template/package.sh)
#
#   docker build -t sp16plugins-toolchain toolchain
#
# STATUS: the GNU source download, GPG check, SHA-256 sums and smoke test are verified, and the CMake toolchain file
# is proven against GCC 11.4.0 + wheezy glibc 2.13; a full end-to-end `docker build` has not been run yet. Building it
# downloads Debian packages from archive.debian.org and the GNU sources from ftp.gnu.org, and compiles GCC (allow an
# hour or more).
#
# The base image is named by its tag; for a build that never changes, pin it by digest as well
# (FROM debian:bookworm-slim@sha256:...).
FROM debian:bookworm-slim

ARG BINUTILS_VERSION=2.40
ARG GCC_VERSION=11.4.0
# SHA-256 sums of the two GNU tarballs, checked against their GPG signatures from ftp.gnu.org. The build refuses any
# file that does not match.
ARG BINUTILS_SHA256=0f8a4c272d7f17f369ded10a4aca28b8e304828e95526da482b0ccc4dfc9d8e1
ARG GCC_SHA256=3f2db222b007e8a4a23cd5ba56726ef08e8b1f1eb2055ee72c1402cea73a8dd9
ARG DEBIAN_ARCHIVE=http://archive.debian.org/debian
ARG JOBS=3

ENV TARGET=arm-linux-gnueabi \
    PREFIX=/opt/sp16/toolchain \
    SYSROOT=/opt/sp16/sysroot

RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      build-essential bison flex texinfo file wget ca-certificates xz-utils gpgv \
      libgmp-dev libmpfr-dev libmpc-dev zlib1g-dev \
      debootstrap debian-archive-keyring \
      cmake ninja-build python3 qemu-user \
 && rm -rf /var/lib/apt/lists/*

# 1. The sysroot. debootstrap --foreign only downloads and unpacks; it never runs ARM code. The three packages a
#    sysroot needs are then unpacked from its download folder. Wheezy's archive keys have expired, so the Release file
#    is checked against Debian's keyring of retired keys. Absolute symbolic links (libm.so -> /lib/...) are made
#    relative, so they point inside the sysroot rather than at the build machine's own libraries.
RUN debootstrap --foreign --arch=armel --variant=minbase \
      --keyring=/usr/share/keyrings/debian-archive-removed-keys.gpg \
      --include=libc6-dev,linux-libc-dev wheezy /tmp/wheezy "$DEBIAN_ARCHIVE" \
 && mkdir -p "$SYSROOT" \
 && for package in libc6 libc6-dev linux-libc-dev; do \
      dpkg-deb -x /tmp/wheezy/var/cache/apt/archives/${package}_*_armel.deb "$SYSROOT" || exit 1; \
    done \
 && cd "$SYSROOT" \
 && find . -type l -lname '/*' > /tmp/links \
 && while read -r link; do ln -sfnr "$SYSROOT$(readlink "$link")" "$link" || exit 1; done < /tmp/links \
 && rm /tmp/links \
 && test -f "$SYSROOT/lib/arm-linux-gnueabi/libc-2.13.so" \
 && rm -rf /tmp/wheezy

# 2. The GNU sources, checked against their signatures.
RUN cd /tmp \
 && wget -q https://ftp.gnu.org/gnu/gnu-keyring.gpg \
      https://ftp.gnu.org/gnu/binutils/binutils-$BINUTILS_VERSION.tar.xz \
      https://ftp.gnu.org/gnu/binutils/binutils-$BINUTILS_VERSION.tar.xz.sig \
      https://ftp.gnu.org/gnu/gcc/gcc-$GCC_VERSION/gcc-$GCC_VERSION.tar.xz \
      https://ftp.gnu.org/gnu/gcc/gcc-$GCC_VERSION/gcc-$GCC_VERSION.tar.xz.sig \
 && gpgv --keyring /tmp/gnu-keyring.gpg binutils-$BINUTILS_VERSION.tar.xz.sig binutils-$BINUTILS_VERSION.tar.xz \
 && gpgv --keyring /tmp/gnu-keyring.gpg gcc-$GCC_VERSION.tar.xz.sig gcc-$GCC_VERSION.tar.xz \
 && if [ -n "$BINUTILS_SHA256" ]; then echo "$BINUTILS_SHA256  binutils-$BINUTILS_VERSION.tar.xz" | sha256sum -c; fi \
 && if [ -n "$GCC_SHA256" ]; then echo "$GCC_SHA256  gcc-$GCC_VERSION.tar.xz" | sha256sum -c; fi \
 && tar -xJf binutils-$BINUTILS_VERSION.tar.xz \
 && tar -xJf gcc-$GCC_VERSION.tar.xz \
 && rm -f *.tar.xz *.sig gnu-keyring.gpg

# 3. binutils for the target, looking for libraries in the sysroot.
RUN mkdir /tmp/build-binutils && cd /tmp/build-binutils \
 && /tmp/binutils-$BINUTILS_VERSION/configure --target=$TARGET --prefix=$PREFIX --with-sysroot=$SYSROOT \
      --disable-nls --disable-werror --disable-multilib \
 && make -j$JOBS \
 && make install \
 && rm -rf /tmp/build-binutils /tmp/binutils-$BINUTILS_VERSION

# 4. GCC, C and C++, built against the finished glibc of the sysroot in one pass. The defaults match SPEC 1.3; the
#    template's toolchain file passes the same flags again, so a plug-in does not depend on them. --enable-multiarch
#    makes GCC look in wheezy's lib/arm-linux-gnueabi folders.
ENV PATH=$PREFIX/bin:$PATH
RUN mkdir /tmp/build-gcc && cd /tmp/build-gcc \
 && /tmp/gcc-$GCC_VERSION/configure --target=$TARGET --prefix=$PREFIX --with-sysroot=$SYSROOT \
      --enable-languages=c,c++ \
      --with-arch=armv7-a --with-tune=cortex-a9 --with-fpu=neon --with-float=softfp \
      --with-glibc-version=2.13 \
      --enable-multiarch --enable-threads=posix --enable-shared --enable-__cxa_atexit \
      --disable-multilib --disable-nls --disable-bootstrap --disable-libsanitizer --disable-libquadmath \
      --disable-libitm --disable-libvtv --disable-libssp --disable-libgomp --disable-libstdcxx-pch \
 && make -j$JOBS all-gcc all-target-libgcc all-target-libstdc++-v3 \
 && make install-gcc install-target-libgcc install-target-libstdc++-v3 \
 && rm -rf /tmp/build-gcc /tmp/gcc-$GCC_VERSION

# 5. A smoke test: a C++ shared object built with the template's flags needs only the libraries SPEC 1.3 allows and no
#    glibc symbol newer than 2.13. (The kit's sp16plugins-check --elf-only checks the whole binary rule.)
RUN printf '#include <string>\nextern "C" __attribute__((visibility("default"))) int probe(int n) { return (int)std::to_string(n).size(); }\n' > /tmp/probe.cpp \
 && $TARGET-g++ -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=softfp -fPIC -shared \
      -static-libstdc++ -static-libgcc -o /tmp/probe.so /tmp/probe.cpp \
 && $TARGET-readelf -d /tmp/probe.so > /tmp/probe.dyn \
 && ! grep NEEDED /tmp/probe.dyn | grep -vE '\[(libc\.so\.6|libm\.so\.6|libpthread\.so\.0|libdl\.so\.2|librt\.so\.1|ld-linux\.so\.3)\]' \
 && $TARGET-readelf -V /tmp/probe.so > /tmp/probe.ver \
 && ! grep -E 'Name: GLIBC_(2\.(1[4-9]|[2-9][0-9])|[3-9][0-9]*\.|PRIVATE)' /tmp/probe.ver \
 && rm -f /tmp/probe.cpp /tmp/probe.so /tmp/probe.dyn /tmp/probe.ver

WORKDIR /work
