#!/usr/bin/env bash
# Exercise the real Windows compiler cache in a disposable package.
set -euo pipefail
base=$(cd "$(dirname "$0")/../companion" && pwd -P)
# shellcheck source=tools/build-cache.sh
source "$base/../tools/build-cache.sh"
inode_of() {
    if [[ $OSTYPE == darwin* ]]; then stat -f %i "$1"; else stat -c %i "$1"; fi
}
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir "$tmp/companion" "$tmp/tools"
cp "$base/../tools/build-cache.sh" "$tmp/tools/"
cd "$tmp/companion"
mkdir core
cp -R "$base"/{build.sh,src} .
cp -R "$base"/core/{package.blood,src} core/
./build.sh
cp build/dll.obj original.obj
cp build/xinput1_4.dll original.dll

# Repeated builds skip Blood, still validate imports and relink the DLL.
check_cache_hit() (
    inode=$(inode_of build/dll.obj)
    rm build/xinput1_4.dll
    # shellcheck disable=SC2329 # The child build calls the compiler.
    blood() {
        [[ $1 != build ]] || { echo 'Unexpected IR emission' >&2; return 1; }
        command blood "$@"
    }
    export -f blood
    BLOOD_JOBS=1 ./build.sh
    [[ $(inode_of build/dll.obj) == "$inode" ]]
    cmp original.dll build/xinput1_4.dll
)
inode=$(inode_of build/dll.obj)
check_cache_hit
mkdir broken
ln -s /usr/bin/false broken/llvm-nm
if PATH="$PWD/broken:$PATH" ./build.sh; then exit 1; fi
rm broken/llvm-nm
cmp original.dll build/xinput1_4.dll

# New package files invalidate the source shortcut. Identical generated
# IR can still use the same object after a harmless source edit.
echo 'invalid source' > core/extra.blood
if ./build.sh > extra.log 2>&1; then exit 1; fi
grep -q extra.blood extra.log
rm core/extra.blood
echo >> core/src/server.blood
./build.sh
[[ $(inode_of build/dll.obj) == "$inode" ]]

# Failed fingerprints normally just disable reuse. Record even attempted
# hashes so a forced build cannot silently do that work.
cp build/dll.key original.key
key_inode=$(inode_of build/dll.key)
cat > broken/sha256sum <<'EOF'
#!/bin/sh
touch "$0.called"
exit 1
EOF
chmod +x broken/sha256sum
rm build/xinput1_4.dll
PATH="$PWD/broken:$PATH" DEVBENCH_FORCE_REBUILD=1 ./build.sh
[[ ! -e broken/sha256sum.called ]]
rm broken/sha256sum
[[ $(inode_of build/dll.key) == "$key_inode" ]]
cmp original.key build/dll.key
[[ $(inode_of build/dll.obj) != "$inode" ]]
cmp original.dll build/xinput1_4.dll

# A different COFF timestamp invalidates the old record. Either way the
# first ordinary build must leave a valid source shortcut for the second.
./build.sh
cmp original.dll build/xinput1_4.dll
check_cache_hit

printf 'damaged\n' > build/dll.obj
./build.sh
# Bytes 5–8 are the COFF object timestamp. The linked DLL is deterministic.
cmp <(head -c 4 original.obj) <(head -c 4 build/dll.obj)
cmp original.obj build/dll.obj 8 8
cmp original.dll build/xinput1_4.dll
sed -i.bak 's/cannot bind loopback IPC socket/test-only loopback bind failure/' core/src/server.blood
./build.sh
if cmp -s original.obj build/dll.obj 8 8 || cmp -s original.dll build/xinput1_4.dll; then
    echo 'Stale companion output after an IR change' >&2
    exit 1
fi
sha256sum build/{dll.key,dll.obj,xinput1_4.dll} > previous
# Changing the toolchain must invalidate the cache. A failed compile must
# leave the previous complete pair and DLL intact.
ln -s /usr/bin/false broken/clang
if PATH="$PWD/broken:$PATH" ./build.sh; then exit 1; fi
sha256sum --check previous
echo 'Windows object reuse, forced rebuild, corruption, input change and failed compile passed'
