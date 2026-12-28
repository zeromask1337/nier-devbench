# Compiler caching on older renderer checkouts

Both `build-nvr` and `test-nvr` select compiler caching automatically. Read
the preflight line on stderr before compilation. A run with a hookless native
build and a named bridge workspace might print

```text
DevBench ccache native=launcher (renderer hook unavailable), bridge=renderer | DXVK Ninja workspace=named iteration
DevBench ccache hits=3 misses=1
```

The second line summarizes the entire invocation. The candidate path or
test output remains on stdout.

## How DevBench chooses each mode

| Mode | Behavior |
| --- | --- |
| `renderer` | Enable the checkout's existing hook. Leave the toolchain PATH unchanged. |
| `launcher` | Keep the hook off. Prepend private compiler launchers to that phase's PATH. |
| `off` | Use the original tools with ccache disabled. Check the reason in preflight. |

The native mode covers the layer builds and test scripts. The bridge mode
covers the MinGW build requested by `--dxvk`. The two phases have separate
environments. `--no-ccache` or an inherited `CCACHE_DISABLE` turns both off.
Set `NVR_CCACHE=0` for native only or `NVR_BRIDGE_CCACHE=0` for bridge only.
These controls apply to both hooks and launchers.

The native hook requires both layer scripts and the checkout's ccache helper.
Partial native hooks stay off. Without hooks, DevBench supports PATH lookups
for `g++`, `c++`, `clang++`, `gcc`, `cc` and `clang` on the host and the
`x86_64-w64-mingw32-g++` and `x86_64-w64-mingw32-gcc` pair for DXVK.
Missing tools, a relative PATH entry, a multiword or path-based `CXX`
override, or a recognized compiler wrapper can prevent launcher selection.
DevBench resolves the actual tools before changing PATH and preserves the
driver's invocation name, including symlinks such as `clang++`.

Only compile commands with an explicit `-c` use the launcher cache.
Linking, combined compile-and-link commands, preprocessing and compiler
queries pass through to the original driver with the original arguments.
Absolute compiler calls bypass PATH. An explicit `ccache g++` looks up
the compiler on the original PATH. DevBench does not edit the renderer,
install tools or change the calling shell.

## Reading the results

The verified receipt's `cache` object records `native_hook`, `bridge_hook`,
each mode and reason, compiler identities, cache locations and the named
workspace, if requested. The isolated settings keep compiler content checks
and clear inherited remote storage, relaxed checks and statistics paths.
Only final direct hits, preprocessed hits and cache misses from this run's
statistics log contribute to the totals. A missing log or a log with no
such outcomes yields `unknown` on stderr and null counts in the receipt.
A selected launcher alone gives no evidence that a command hit the cache.

`--dxvk-cache NAME` independently keeps a synchronized source and Ninja
tree. Ninja can reuse an object without invoking a compiler at all. The
workspace key uses the original toolchain environment. Launchers for a named
tree stay private to that locked tree so a compiler path saved during setup
still works after the disposable source copy is gone. They pass through
when caching is disabled. Other launchers disappear with the source copy.
For a fresh bridge build, omit `--dxvk-cache` and use `--no-ccache`.
Keep the same test coverage when comparing variants.

## Offline regression tests

Run `BLOOD_NO_VERDICT_CACHE=1 blood test --release -k 'nvr hookless' --show-output`
in the DevBench project. The fixtures create their own scripts and tools.
When G++ and ccache are available, a two-file C++ build checks cold and warm
counts, a one-file edit, and byte equality against an uncached link. This
exercise uses a temporary local store and makes no renderer timing claim.
