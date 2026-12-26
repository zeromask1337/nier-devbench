#!/usr/bin/env bash
# Exercise the real Windows compiler cache in a disposable package.
set -euo pipefail
base=$(cd "$(dirname "$0")/../companion" && pwd -P)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
mkdir core
cp -R "$base"/{build.sh,src} .
cp -R "$base"/core/{package.blood,src} core/
./build.sh
cp build/dll.obj original.obj
cp build/xinput1_4.dll original.dll
inode=$(stat -c %i build/dll.obj)
./build.sh
[[ $(stat -c %i build/dll.obj) == "$inode" ]]
cmp original.dll build/xinput1_4.dll
printf 'damaged\n' > build/dll.obj
./build.sh
# Bytes 5–8 are the COFF object timestamp. The linked DLL is deterministic.
cmp -n 4 original.obj build/dll.obj
cmp -i 8 original.obj build/dll.obj
cmp original.dll build/xinput1_4.dll
sed -i 's/cannot bind loopback IPC socket/test-only loopback bind failure/' core/src/server.blood
./build.sh
if cmp -s -i 8 original.obj build/dll.obj || cmp -s original.dll build/xinput1_4.dll; then
    echo 'Stale companion output after an IR change' >&2
    exit 1
fi
sha256sum build/{dll.key,dll.obj,xinput1_4.dll} > previous
# Changing the toolchain must invalidate the cache. A failed compile must
# leave the previous complete pair and DLL intact.
mkdir broken
ln -s /bin/false broken/clang
if PATH="$tmp/broken:$PATH" ./build.sh; then exit 1; fi
sha256sum --check previous
echo 'Windows object reuse, corruption, input change and failed compile passed'
