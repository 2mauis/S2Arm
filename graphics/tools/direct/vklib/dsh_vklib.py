#!/usr/bin/env python3
# 出包 Vulkan 库工具 dsh_vklib 的启动器（#783 接线，取法同 translator/dsh_batch.py）：从仓库源码按需编 S2A.DshVkLib 到 <仓库>/build/dsh_vklib（dotnet 增量编），
#   dotnet 用安卓构建同一份 SDK（android/cs/build.sh --print-dotnet：S2A_ANDROID_DOTNET → 私有固定 SDK，全新机器按它的校验先引导装好；#783 合入线 11-03 答 ③），不另抄查找顺序；
#   拿 dsh_batch 同一把锁 build/dsh_batch/.lock（两边都编 S2A.Dsh 工程、共用它的 obj/）。SPIRV-Cross 不另编命令行：dsh_vklib 经 libdsx 进程内调用（NxgalSpvCross）。
#   python3 dsh_vklib.py fp                       → 打印 Vulkan 侧指纹的源码部分 VkFp.V（dotnet msbuild -t:VkFpPrint，只求值不编；pack/stage_direct.sh 安卓目标进键）。
#                                                    完整指纹 VkLib.Fp 还带翻译器指纹 Xfp（dsh_vklib --fp），那部分的输入都在 direct.tsv「入」里、已由阶段键带进，键里不必再算
#   python3 dsh_vklib.py build <dsh_vklib 参数…>  → 编好再以这些参数执行（--pkg / --profile / --out / --dsx / [--work]）
# 本文件在 vklib/ 下，改它 VkFp 就变（VkFp.targets 收 vklib/ 全部文件）。
import fcntl, os, re, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..', '..'))
PROJ = os.path.join(HERE, 'S2A.DshVkLib.csproj'); OUT = os.path.join(ROOT, 'build', 'dsh_vklib')
LOCK = os.path.join(ROOT, 'build', 'dsh_batch', '.lock')


def red(msg):
    sys.exit('[RED] ' + msg)


def dotnet():
    r = subprocess.run(['bash', os.path.join(ROOT, 'android', 'cs', 'build.sh'), '--print-dotnet'], capture_output=True, text=True)
    out = r.stdout.strip().splitlines()
    if r.returncode or not out or not os.access(out[-1], os.X_OK):
        red('no .NET SDK from the Android build (android/cs/build.sh --print-dotnet): ' + (r.stdout + r.stderr).strip()[-400:])
    os.environ.update(DOTNET_CLI_TELEMETRY_OPTOUT='1', DOTNET_NOLOGO='1', DOTNET_SYSTEM_GLOBALIZATION_INVARIANT='1')   # 同 build.sh：安卓构建镜像没有 ICU
    return out[-1]


def fp():
    r = subprocess.run([dotnet(), 'msbuild', PROJ, '-t:VkFpPrint', '-nologo'], capture_output=True, text=True)
    m = re.search(r'^\s*VKFP=([0-9a-f]{16})\s*$', r.stdout, re.M)
    if r.returncode or not m: red('VkFpPrint gave no fingerprint: ' + (r.stdout + r.stderr).strip()[-400:])
    return m.group(1)


def build():
    dn = dotnet(); os.makedirs(os.path.dirname(LOCK), exist_ok=True)
    with open(LOCK, 'w') as lf:
        fcntl.flock(lf, fcntl.LOCK_EX)
        r = subprocess.run([dn, 'build', PROJ, '-c', 'Release', '-o', OUT, '-nodeReuse:false', '-v', 'q', '-p:UseSharedCompilation=false'], capture_output=True, text=True)
    if r.returncode: red('dsh_vklib does not build: ' + (r.stdout + r.stderr).strip()[-800:])
    return [dn, os.path.join(OUT, 'dsh_vklib.dll')]


if __name__ == '__main__':
    if sys.argv[1:] == ['fp']:
        print(fp())
    elif sys.argv[1:2] == ['build']:
        cmd = build() + sys.argv[2:]
        os.execv(cmd[0], cmd)
    else:
        sys.exit('usage: dsh_vklib.py fp | build <dsh_vklib args…>')
