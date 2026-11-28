#!/bin/bash
# 门禁覆盖：compat/tree/src/Ryujinx.Graphics.Shader/Translation/Optimizations/GlobalToStorage.cs graphics/tools/direct/dsh/*.cs graphics/tools/direct/tests/dsh_cmp/* graphics/tools/direct/tests/dshfn.py graphics/tools/direct/tests/t_gmem_maxwell.py
# Maxwell 着色器里追不到存储缓冲的全局访存走内存池表、不再整条删掉（#2320，compat 补丁 raw-gmem-maxwell）
set -eu
H=$(cd "$(dirname "$0")/.." && pwd)
PY=${S2A_PY:-$HOME/.s2arm/venv/bin/python3}
PYTHONDONTWRITEBYTECODE=1 "$PY" "$H/graphics/tools/direct/tests/t_gmem_maxwell.py"
