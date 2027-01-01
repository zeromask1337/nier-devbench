#!/usr/bin/env bash
set -euo pipefail
base=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
# shellcheck source=tools/build-cache.sh
source "$base/../tools/build-cache.sh"
devbench_lock_build
cd "$base"
if (( $# > 1 )) || [[ -n ${1:-} && $1 != --check ]]; then
    echo "Usage: $0 [--check]" >&2
    exit 2
fi
mkdir -p build
exec 8>>build/companion.lock
lock_fd -x 8
work=$(mktemp -d "$PWD/build/.control.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

emit_ir() {
    local rt variables
    (
        cd core
        BLOOD_CPU=generic blood build --release --emit ir --target windows-x64 -o "$work/ir"
    )

    # Emit Windows IR from a Blood 0.0.24 program. Keep its actual callback
    # wrappers, TLS and checked-arithmetic traps. Do not initialize a standalone
    # program or replace the host's exception filter. Use the same fallback
    # symbols as MSVC /alternatename when targeting the GNU linker.
    rt=("$work"/ir/*-rt.ll)
    mapfile -t variables < <(grep -l '^@ndb_variables = external global i8$' "$work"/ir/*-shard_*.ll)
    if [[ ${#rt[@]} != 1 || ${#variables[@]} != 1 ]] ||
       [[ $(grep -h -c '^@llvm.global_ctors = ' "$work"/ir/*.ll | grep -v '^0$') != 1 ]] ||
       ! grep -q '^@llvm.global_ctors = appending global \[1 x .*ptr @__blood_rt_init, ptr null }]$' "${rt[0]}" ||
       [[ $(grep -c '/alternatename:' "${rt[0]}") != 3 ]]; then
        echo "Unexpected Windows IR layout. Review the Blood DLL link before updating the compiler." >&2
        exit 1
    fi
    sed -i.bak -e '/^@llvm.global_ctors = /d' -e '/^!llvm.linker.options = /d' -e '/^!.*alternatename:/d' \
        -e '/^declare .*@blood_restore_abnormal_exit/d' -e '/^declare .*@__b2_stage_ids_ptr/d' \
        -e 's/@blood_restore_abnormal_exit/@__blood_default_blood_restore_abnormal_exit/g' \
        -e 's/@__b2_stage_ids_ptr/@__blood_default___b2_stage_ids_ptr/g' "${rt[0]}"
    # Reserve zero-filled, aligned PE storage for windows.blood's shared slots.
    sed -i.bak 's/^@ndb_variables = external global i8$/@ndb_variables = hidden global [4096 x i8] zeroinitializer, align 16/' "${variables[0]}"
}

# Only DllMain and the seven entries in the ordinal map are external.
exports=DllMain,$(awk '$1 ~ /^XInput/ {print $1}' src/xinput1_4.def | paste -sd, -)
windows=(clang --no-default-config --target=x86_64-w64-windows-gnu -c -O3 -Wno-override-module -ffp-contract=off -fno-emulated-tls)

# Keep the IR digest as a second chance when source edits emit identical
# code. An ABI check always needs fresh IR for its portable callbacks.
object_inputs() {
    sha256sum build.sh ../tools/build-cache.sh src/xinput1_4.def || return 1
    printf '%s\0' "$exports" "${windows[@]}" "${CCC_OVERRIDE_OPTIONS:-}" "${LD_PRELOAD:-}"
    compiler_tools llvm-link opt clang
}

source_inputs() {
    printf '%s\0' "$tools"
    blood_sources core || return 1
    (cd core && blood_toolchain clang)
}

# One record binds both input digests to the same validated COFF object.
tools=
inputs=
if [[ ${DEVBENCH_FORCE_REBUILD:-} != 1 ]] && tools=$(object_inputs | sha256sum); then
    inputs=$(source_inputs | sha256sum) || inputs=
else
    tools=
fi
cached=()
if [[ ${DEVBENCH_FORCE_REBUILD:-} != 1 && -s build/dll.obj && -f build/dll.obj && ! -L build/dll.obj &&
      -f build/dll.key && ! -L build/dll.key ]]; then
    mapfile -t cached < build/dll.key
    if [[ ${#cached[@]} != 3 ]] || ! digest=$(sha256sum < build/dll.obj) || [[ ${cached[2]} != "$digest" ]]; then
        cached=()
    fi
fi
key=
if [[ ${1:-} != --check && -n $inputs && $inputs == "${cached[0]:-}" ]]; then
    cp build/dll.obj "$work/dll.obj"
else
    emit_ir
    if [[ -n $tools ]]; then
        key=$( (cd "$work/ir" && printf '%s\0' "$tools" && sha256sum -- *.ll) | sha256sum) || key=
    fi
    if [[ -n $key && $key == "${cached[1]:-}" ]]; then
        cp build/dll.obj "$work/dll.obj"
    else
        llvm-link "$work"/ir/*.ll |
            opt -passes='internalize,globaldce,default<O3>' --internalize-public-api-list="$exports" -o "$work/dll.bc"
        "${windows[@]}" "$work/dll.bc" -o "$work/dll.obj"
    fi
fi

# Review new dependencies explicitly. Only Windows, libgcc's stack probe,
# UCRT and the compiler's diagnostics may be needed on a foreign thread.
llvm-nm --undefined-only --format=just-symbols "$work/dll.obj" > "$work/imports"
while read -r symbol; do
    case "$symbol" in
        AcquireSRWLockExclusive|CloseHandle|CreateFileA|CreateThread|CreateToolhelp32Snapshot|FlushInstructionCache|\
        FreeLibrary|GetCurrentProcess|GetCurrentProcessId|GetCurrentThreadId|GetEnvironmentVariableA|GetLastError|\
        GetModuleFileNameA|GetModuleHandleA|GetModuleHandleExA|GetProcAddress|GetProcessHeap|GetProcessIdOfThread|\
        GetStdHandle|GetSystemDirectoryA|GetThreadContext|GetThreadId|GetTickCount64|HeapAlloc|HeapFree|HeapReAlloc|InitOnceExecuteOnce|\
        LoadLibraryA|LoadLibraryExA|OpenThread|QueryPerformanceCounter|QueryPerformanceFrequency|ReleaseSRWLockExclusive|\
        ResumeThread|RtlCaptureStackBackTrace|RtlLookupFunctionEntry|SetLastError|SetFilePointerEx|SetEndOfFile|Sleep|SleepConditionVariableSRW|\
        SuspendThread|Thread32First|Thread32Next|TlsAlloc|TlsFree|TlsGetValue|TlsSetValue|VirtualAlloc|VirtualFree|\
        VirtualProtect|VirtualQuery|WakeConditionVariable|WriteFile|WSACleanup|WSAStartup|accept|bind|closesocket|\
        listen|recv|send|setsockopt|socket|___chkstk_ms|_InterlockedExchangeAdd64|_aligned_free|_exit|_tls_index|cos|hypot|memcmp|memcpy|\
        memset|remainderf|sin|snprintf|strlen|trunc) ;;
        *) echo "Unexpected dependency in Blood companion: $symbol" >&2; exit 1 ;;
    esac
done < "$work/imports"

if [[ ${1:-} == --check ]]; then
    # The runtime stubs only tail-jump. Every compiled phase callback
    # calls into the game and must have its own Windows unwind record.
    llvm-readobj --unwind "$work/dll.obj" > "$work/unwind"
    for callback in ndb_cpu_job ndb_cpu_join ndb_cpu_replay ndb_cpu_gc ndb_cpu_flush \
                   ndb_rt_setup ndb_rt_create ndb_rt_dds ndb_rt_copy; do
        if ! grep -Fq "StartAddress: $callback (" "$work/unwind"; then
            echo "Missing Win64 unwind record for $callback" >&2
            exit 1
        fi
    done

    # Compile the portable callbacks from the same shards for an independent
    # ABI consumer. No fixture or C++ code participates in the DLL link.
    api=ndb_camera,ndb_change_camera,ndb_pin,ndb_arrive,ndb_decode,ndb_reply
    fixture_ir=("$work"/ir/*-shard_*.ll "$work"/ir/*-const_shard_*.ll "$work"/ir/*-entry.ll)
    fixture_passes='internalize,globaldce,default<O3>'
    llvm-link "${fixture_ir[@]}" |
        opt -passes="$fixture_passes" --internalize-public-api-list="$api" -o "$work/control.bc"
    host_ir="$work/control.bc"
    if [[ $(uname -m) != x86_64 ]]; then
        # The portable ABI client runs on the host. Drop the Windows CPU
        # attributes only on its copy of the optimized callbacks.
        host_ir="$work/host.ll"
        llvm-dis "$work/control.bc" -o - | sed -E 's/ "(target-cpu|target-features|tune-cpu)"="[^"]*"//g' > "$host_ir"
    fi
    clang -c -O3 -Wno-override-module -ffp-contract=off "$host_ir" -o "$work/host.o"
    g++ -std=c++17 -O2 -Wall -Wextra -Werror tests/control.cpp "$work/host.o" -o "$work/check"
    "$work/check"
    if [[ -n ${DEVBENCH_TEST_WINE:-} ]]; then
        # Only the Windows client can run the real file writer and its worker.
        llvm-link "$work"/ir/*.ll |
            opt -passes="$fixture_passes" --internalize-public-api-list="$api,ndb_test_cpu_log,ndb_test_peers,ndb_variables,ndb_rt_setup,ndb_rt_create,ndb_rt_dds,ndb_rt_copy,ndb_test_rt_snapshot" -o "$work/windows.bc"
        "${windows[@]}" "$work/windows.bc" -o "$work/control.obj"
    fi
fi

DEV=${DEV:-$HOME/.cache/na-render.r0A5gU24/dev}
target="$DEV/usr/x86_64-w64-mingw32"
root=$PWD
(
    # A stable output basename keeps MinGW's preferred image base stable.
    cd "$work"
    mingw=(-static-libgcc -static '-Wl,--no-insert-timestamp')
    headers=()
    if [[ -x $DEV/usr/bin/x86_64-w64-mingw32-gcc ]]; then
        export PATH="$DEV/usr/bin:$PATH"
        export LD_LIBRARY_PATH="$DEV/usr/lib"
        mingw+=(-B"$target/bin" -L"$target/lib")
        headers=(-idirafter "$target/include")
    fi
    x86_64-w64-mingw32-gcc "${mingw[@]}" -shared dll.obj "$root/src/xinput1_4.def" \
        -o xinput1_4.dll -lws2_32 -lkernel32
    if [[ ${1:-} == --check && -n ${DEVBENCH_TEST_WINE:-} ]]; then
        x86_64-w64-mingw32-g++ "${mingw[@]}" -std=c++17 -O2 -Wall -Wextra -Werror \
            -static-libstdc++ "${headers[@]}" "$root/tests/control.cpp" "$root/tests/rt_abi.cpp" control.obj -o check.exe
        bash "$root/tests/windows.sh" "$DEVBENCH_TEST_WINE"
    fi
)
# Only publish after import validation, tests and a successful DLL link.
# A concurrent edit can invalidate the source shortcut but not the IR key.
if [[ ${DEVBENCH_FORCE_REBUILD:-} == 1 ]]; then
    # The next ordinary build verifies the old record against the new object.
    mv -f -- "$work/dll.obj" build/dll.obj
elif [[ -n $key ]]; then
    if [[ -n $inputs ]] && { ! current=$(source_inputs | sha256sum) || [[ $inputs != "$current" ]]; }; then
        inputs=
    fi
    digest=$(sha256sum < "$work/dll.obj")
    printf '%s\n' "$inputs" "$key" "$digest" > "$work/dll.key"
    if [[ $key != "${cached[1]:-}" ]]; then
        mv -f -- "$work/dll.obj" build/dll.obj
    fi
    mv -f -- "$work/dll.key" build/dll.key
fi
mv -f -- "$work/xinput1_4.dll" build/xinput1_4.dll
