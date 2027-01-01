#!/usr/bin/env bash
# Optional stock adapter only. Supply the verified renderer DLL separately.
set -euo pipefail
cd "$(dirname "$0")"
x86_64-w64-mingw32-gcc -std=c17 -O2 -Wall -Wextra -Werror -shared -static \
    -Wl,--exclude-all-symbols,--no-insert-timestamp,--dynamicbase,--high-entropy-va,--nxcompat \
    -s stock.c -o stock.dll
if [[ $OSTYPE == linux* ]]; then
    g++ -std=c++20 -O2 -Wall -Wextra -Werror samples.cpp -o samples
fi
