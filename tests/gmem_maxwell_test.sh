#!/bin/bash
# 门禁覆盖：compat/tree/src/Ryujinx.Graphics.Shader/Translation/Optimizations/GlobalToStorage.cs graphics/tools/direct/dsh/*.cs graphics/tools/direct/tests/dsh_cmp/* graphics/tools/direct/tests/dshfn.py graphics/tools/direct/tests/t_gmem_maxwell.py graphics/dsx/*
# Maxwell 着色器里追不到存储缓冲的全局访存走内存池表、不再整条删掉（#2320，compat 补丁 raw-gmem-maxwell）
# 翻译要进程内 SPIRV-Cross 与加固（libdsx.dylib）：同 ampere_isa_test.sh 先编它（门禁的树里没有现成的）
set -u
H=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d "${TMPDIR:-/tmp}/gmem_maxwell.XXXXXX"); trap 'rm -rf "$T"' EXIT
make -s -C "$H/graphics/dsx" -j"${S2A_CPU_GATE:-6}" "$H/build/dsx/libdsx.dylib" > "$T/make.log" 2>&1 || { echo "✗ t_gmem_maxwell：libdsx.dylib 编不过：$(grep -m1 error "$T/make.log" | cut -c1-200)"; exit 1; }
PY=${S2A_PY:-$HOME/.s2arm/venv/bin/python3}
DSX_LIB="$H/build/dsx/libdsx.dylib" PYTHONDONTWRITEBYTECODE=1 "$PY" "$H/graphics/tools/direct/tests/t_gmem_maxwell.py"
