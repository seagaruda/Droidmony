#!/bin/sh
# pack.sh OUT: Droidmony's own files for the app (tar, packed): root/ for both kinds of HarmonyOS, phone/ and pc/ for one, recovery/, and the numbers the C library's patch needs. Read by Firmware.kt
set -e; cd "$(dirname "$0")/.."; . tools/env.sh; command -v xz >/dev/null || { echo "missing: xz (xz-utils)" >&2; exit 1; }
X=$(mktemp -d); trap 'rm -rf "$X"' EXIT; for k in phone pc; do sh tools/stage.sh $X/s$k $k; mv $X/s$k/root $X/$k; done; mkdir -p $X/root $X/recovery/lib64 $X/numbers
(cd $X/phone; find . -type f -o -type l) | while read -r f; do if [ -L "$X/phone/$f" ]; then [ "$(readlink "$X/phone/$f")" = "$(readlink "$X/pc/$f" 2>/dev/null)" ] || continue; else cmp -s "$X/phone/$f" "$X/pc/$f" || continue; fi; mkdir -p "$X/root/$(dirname "$f")"; mv "$X/phone/$f" "$X/root/$f"; rm "$X/pc/$f"; done
cp build/libmsh_recovery.so $X/recovery/lib64/; cp build/msh.entry $X/numbers/entry; cp runtime/calls.h $X/numbers/calls
# strip local symbol tables from ELF binaries (including cached Mesa/chip builds) while keeping dynamic symbols and build-id
STRIP=$(command -v llvm-strip || true); [ -n "$STRIP" ] || [ ! -x "$NDKBIN/llvm-strip" ] || STRIP=$NDKBIN/llvm-strip
if [ -n "$STRIP" ]; then find "$X" -type f | while read -r f; do [ "$(head -c 4 "$f" | od -An -tx1 | tr -d ' \n')" = 7f454c46 ] || continue; chmod u+w "$f"; "$STRIP" --strip-unneeded "$f"; done; fi
XZ_ARGS="-T1 --lzma2=preset=6,dict=48MiB"; printf '' | XZ_OPT= xz -T1 --arm64 --lzma2=preset=6,dict=48MiB >/dev/null 2>&1 && XZ_ARGS="-T1 --arm64 --lzma2=preset=6,dict=48MiB"
# the same files give the same archive: a container is upgraded when it differs. Ordering regular files by size groups the Mesa/PanVK drivers adjacent within the LZMA2 window
(cd $X && find . -name .DS_Store -delete; find . -exec touch -h -t 202001010000 {} +; find root phone pc recovery numbers | python3 -c 'import os,sys; p=[l.rstrip("\n") for l in sys.stdin if l.strip()]; p.sort(key=lambda x:(0 if os.path.isdir(x) and not os.path.islink(x) else 1, 0 if os.path.islink(x) or not os.path.isfile(x) else os.path.getsize(x), x)); print("\n".join(p))' | COPYFILE_DISABLE=1 "$(command -v bsdtar || echo tar)" -cf - --format ustar --uid 0 --gid 0 --uname '' --gname '' -n -T - | XZ_OPT= xz $XZ_ARGS) > "$1"; ls -la "$1"
