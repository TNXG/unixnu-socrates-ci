#!/usr/bin/env bash
# Run in a fresh pinned UniXNU checkout, before building the native plugin.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
metal=drivers/NativeMetal
objc=$metal/objc/NativeAdrenoMetalV2
shader=drivers/AdrenoMetal/shaders/scanout_convert.ll
echo "a7d2660ec3b3e0f88db02e1942f9b30f2df710020188d6f03d7b5cb0fb0df446  $shader" | shasum -a 256 -c -
# Reuse just the board's upstream display kernels, not its legacy runtime.
llvm_as=${LLVM_AS:-llvm-as}
if ! command -v "$llvm_as" >/dev/null; then llvm_as="$(brew --prefix llvm)/bin/llvm-as"; fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"$llvm_as" < "$shader" -o "$work/scanout.bc"
# Apple Clang may predate Homebrew's bitcode reader. Compile the same IR text.
clang -Wno-override-module -x ir -c "$shader" -o "$work/scanout.o"
clang++ -std=c++20 -Wall -Wextra -Werror -Idrivers/GopFramebuffer "$here/check.cpp" "$work/scanout.o" -o "$work/check"
"$work/check"
git -C "$metal" apply --whitespace=error "$here/native-metal.patch"
cp "$here/SocratesScanout.inc" "$here/Frame.h" "$objc/"
cp "$here/socrates.rs" "$metal/rust/native-metal-v2-ffi/src/"
python3 - "$work/scanout.bc" "$objc/ScanoutAir.h" <<'PY'
from pathlib import Path
import sys
bc = Path(sys.argv[1]).read_bytes()
Path(sys.argv[2]).write_text('static constexpr unsigned char scanoutAir[] = {' + ','.join(map(str, bc)) + '};\n')
PY
