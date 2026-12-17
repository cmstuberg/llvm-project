#!/bin/sh
# Replay a link recorded by xcc on the build Mac: drop compile-only flags GCC 15 rejects
# at link time (clang -W/-f options, -pedantic) and -lrt (no librt on Darwin), and
# add the PowerPC runtime bits compiler-rt would normally provide. (No
# CoreFoundation: on 10.5 it loads Apple's libstdc++, which clashes with GCC 15's.)
#
#   XCC_ROOT=/path/to/build-copy xlink.sh NAME   (NAME as in .xcc-links/NAME.sh;
#   XCC_ROOT is where the build tree was copied, holding os_version_check.o)
set -e
cd "${XCC_ROOT:-$HOME/xbuild/build-ppchost}"
XCC_ROOT=$PWD; export XCC_ROOT
EXTRA="$XCC_ROOT/os_version_check.o"
sed -e "s/ '-W[^']*'//g" -e "s/ '-f[^']*'//g" -e "s/ '-pedantic'//g" -e "s/ '-lrt'//g" \
    -e "s/ '-DNDEBUG'//g" -e "s|libatomic.a\$|libatomic.a $EXTRA|" \
    .xcc-links/$1.sh > .xcc-links/$1.filtered.sh
mkdir -p bin
time sh .xcc-links/$1.filtered.sh
