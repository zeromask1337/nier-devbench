#!/usr/bin/env bash
# Run in an empty staging directory under build/ with the package lock
# held until linking is complete. Cache one object per stable adapter.
set -euo pipefail
name=$1
source_file=$2
driver=$3
shift 3
"$driver" "$@" -E "$source_file" -o "$name.ii"
frontend=$("$driver" "$@" -print-prog-name=cc1plus)
assembler=$("$driver" "$@" -print-prog-name=as)
key=$(
    {
        printf '%s\0' "$name" "$source_file" "$driver" "$@"
        stat -Lc '%n %i %s %y' "$(command -v "$driver")" "$(command -v "$frontend")" "$(command -v "$assembler")"
        cat "$name.ii"
    } | sha256sum
)
# Check both hashes. Even an interruption between the two renames should
# cause a cache miss if the files at the destination are inconsistent.
if [[ -s ../$name.o && -f ../$name.key &&
      $(<"../$name.key") == "$key $(sha256sum < "../$name.o")" ]]; then
    exit 0
fi
"$driver" "$@" -c "$name.ii" -o "$name.o"
printf '%s %s\n' "$key" "$(sha256sum < "$name.o")" > "$name.key"
mv -f -- "$name.o" "../$name.o"
mv -f -- "$name.key" "../$name.key"
