#!/bin/bash
# S2Arm 抽取（graphics/tools/shbake/nxsh_extract.py）最后那段普通文件按文件写进度（约 5 秒）：原先按份（8 × J 份）完成一份进一格，一份要几分钟，
#   一款大型赛车游戏 Windows 出包「抽取着色器 4/4」两小时以上进度不动、看着像卡住（12-02）。期望全部手写：
#   ① wait_progress（线程池 4 份 × 25 个文件、每个文件给共享计数加一，外加 2 个大文件分段）：进度行里出现不是 25 的倍数的计数（比按份细），
#      计数只增不减，最后一行 = 总数 102 / 102。反证：同一组任务按份报（原写法：完成一份 step 一格）只会出现 0 / 1 / … / 6 这 7 种计数
#   ② 端到端：真起 nxsh_extract.py（进程池 spawn，计数经初始化交进工作进程）扫 30 个小文件，J=2：退 0，进度文件里「抽取·S2Arm」最后一行 = 30 / 30
#      （原写法总数是 8 × J = 16 份 + 分段数，不等于文件数）
set -u; H=$(cd "$(dirname "$0")/.." && pwd); PY=${S2A_PY:-$HOME/.s2arm/venv/bin/python3}   # 钉版解释器（抽取经 unity_res 用到 lz4），同其它工具单测
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
exec "$PY" - "$H" "$T" <<'PY'
import os, subprocess, sys, time, threading, concurrent.futures as cf, multiprocessing as mp
H, T = sys.argv[1], sys.argv[2]
sys.path.insert(0, os.path.join(H, 'graphics', 'tools', 'shbake')); sys.path.insert(0, os.path.join(H, 'tools'))
bad = 0
def ck(msg, ok):
    global bad
    print(('通 ' if ok else '不通 ') + msg); bad += not ok
import progress, nxsh_extract as nx
def lines(path, stage):
    return [tuple(int(x) for x in l.rstrip('\n').split('\t')[2:4]) for l in open(path, encoding='utf-8') if l.split('\t')[1] == stage]
# ①
pf = os.path.join(T, 'p1.tsv'); os.environ['S2A_PROGRESS'] = pf
cnt = mp.Value('q', 0)
def part(n):
    for _ in range(n):
        time.sleep(0.02)
        with cnt.get_lock(): cnt.value += 1
    return n
if not hasattr(nx, 'wait_progress'): ck('① 按文件报：nxsh_extract 没有 wait_progress', False)
else:
    with cf.ThreadPoolExecutor(4) as ex:
        fw = [ex.submit(part, 25) for _ in range(4)]; fz = [ex.submit(time.sleep, 0.05) for _ in range(2)]
        nx.wait_progress(fw, fz, cnt, 100, progress.Ticker('测', 102, every=0), poll=0.05)
    got = lines(pf, '测'); done = [d for d, _ in got]
    ck(f'① 按文件报：出现非 25 倍数的计数（{sorted(set(done))[:8]}…）、只增不减、最后 102/102（真 {got[-1]}）',
       any(d % 25 and d < 100 for d in done) and done == sorted(done) and got[-1] == (102, 102))
# ② 端到端
R = os.path.join(T, 'rom'); os.makedirs(R)
for i in range(30): open(os.path.join(R, f'f{i:02d}.bin'), 'wb').write(os.urandom(64))
pf2 = os.path.join(T, 'p2.tsv'); open(pf2, 'w').close()
env = dict(os.environ, S2A_PROGRESS=pf2, J='2')
r = subprocess.run([sys.executable, os.path.join(H, 'graphics', 'tools', 'shbake', 'nxsh_extract.py'), os.path.join(T, 'out'), R], env=env, capture_output=True, text=True)
g2 = lines(pf2, '抽取·S2Arm')
ck(f'② 端到端：退 0（真 {r.returncode}）、「抽取·S2Arm」最后一行 = 30/30（真 {g2[-1] if g2 else "无"}）', r.returncode == 0 and g2 and g2[-1] == (30, 30))
if r.returncode: print(r.stderr[-1500:])
print('抽取按文件进度单测全过' if not bad else '抽取按文件进度单测有不通'); sys.exit(1 if bad else 0)
PY
