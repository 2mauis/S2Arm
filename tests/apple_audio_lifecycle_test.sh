#!/bin/bash
# 门禁覆盖：services/*
# Apple 音频会话重复释放与事件句柄复用（AppleAudio.Lifecycle.Tests）：要 NativeAOT 产物才覆盖 GCHandle 槽复用（JIT 跑测试自己抛「本回归必须运行NativeAOT产物」），
#   按 services/README.md 发布后跑产物。Apple 音频后端只在 macOS 上有：别的系统退 75（环境未就绪），门禁只派 Mac。原在 services_lifecycle_test.sh 里，11-18 拆出
# 用时几乎全在 NativeAOT 发布：句柄槽复用只在 NativeAOT 产物上成立（见上），每次在新临时目录里从头编 Ryujinx.Audio / Ryujinx.Cpu 再走 ILC，
#   用例本身 10 轮约 1 秒。Apple M1 Pro 单跑 3 局：发布 10 / 12 / 16 秒、用例 0–1 秒；Debug 发布同为 10–15 秒（中位都是 12 秒），不省时间，
#   所以照旧 Release。门禁负载下变长的是发布这一步：输出分步计时（发布 / 编原生库 / 用例），慢在哪一步日志里直接看得到
set -u; H=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
DN=${DOTNET:-$HOME/.dotnet/dotnet}; [ -x "$DN" ] || DN=$(command -v dotnet || true)
[ -n "$DN" ] || { echo "apple_audio_lifecycle：没有 .NET SDK，没跑（环境未就绪）" >&2; exit 75; }
case "$(uname -s)/$(uname -m)" in
  Darwin/arm64) RID=osx-arm64 ;;
  Darwin/x86_64) RID=osx-x64 ;;
  *) echo "apple_audio_lifecycle：Apple 音频后端要 macOS，本机 $(uname -s) 没跑（环境未就绪）"; exit 75 ;;
esac
P=$H/services/AppleAudio.Lifecycle.Tests/AppleAudio.Lifecycle.Tests.csproj
# 拉取输出的原生回调（runtime/src/aout_pull.c，宿主里静态链）：产物按名 s2a_native 运行期找，编成动态库放在产物旁（同 services/test.sh）
t0=$SECONDS; tp=; tc=; tr=
o=$(MSBUILDDISABLENODEREUSE=1 timeout 600 "$DN" publish "$P" -c Release -r $RID --artifacts-path "$T/a" -o "$T/pub" 2>&1 < /dev/null) && tp=$((SECONDS - t0)) \
  && o=$(${CC:-clang} -dynamiclib -O2 -Wall -o "$T/pub/libs2a_native.dylib" "$H/runtime/src/aout_pull.c" 2>&1) && tc=$((SECONDS - t0 - tp)) \
  && o=$(timeout 60 "$T/pub/Ryujinx.Audio.Backends.Apple" 2>&1 < /dev/null); r=$?; [ -n "$tc" ] && tr=$((SECONDS - t0 - tp - tc))
when="发布 ${tp:-?} 秒、编原生库 ${tc:-?} 秒、用例 ${tr:-?} 秒"
if [ $r = 0 ]; then echo "通 ${P#$H/}（NativeAOT；${when}）：$(tail -1 <<< "$o" | cut -c1-120)"; echo "apple_audio_lifecycle 单测全过"; exit 0; fi
echo "不通 ${P#$H/}（NativeAOT，rc=${r}；${when}）：$(tail -3 <<< "$o" | tr '\n' ' ' | cut -c1-300)"; echo "apple_audio_lifecycle 单测有不通"; exit 1
