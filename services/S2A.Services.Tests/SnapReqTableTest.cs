using System;
using System.Collections.Generic;

namespace S2A.Services.Tests
{
    public static partial class Program
    {
        private sealed class DomainProbe : Ryujinx.HLE.HOS.Services.IpcService, IDisposable { internal bool Closed; public void Dispose() => Closed = true; }
        // 即时存档请求日志按活对象有界（ReqTable，维护者 11-19 判据）：固定一批活对象 + 大量「开对象 → 发几条请求 → 关对象」，
        //   条目数 / 字节只随活对象数变，不随循环次数变。期望值按活对象数手算（每个活对象：建它 1 条 + 发给它 R 条），不跑被测实现推。
        //   负对照：关掉收集（Collecting = false），同样的序列条目数随循环次数涨 → 判据确实分得开
        [SoloTest("--snap-reqtable")]
        private static int SnapReqTable()
        {
            const int Live = 5, PerLive = 3, Cycles = 10000, PerCycle = 4, Bytes = 100;
            (int count, long bytes) Run(bool collecting, int cycles, Func<int, bool> live)
            {
                var t = new ReqTable { Collecting = collecting, HasLiveHandles = live };
                int seq = 0; var root = new ReqTable.Key(1, 0); t.Add(seq++, new byte[Bytes], root);   // sm 会话的建立（根，一直活着）
                for (int i = 0; i < Live; i++)
                {   // 活对象：根上一条建它的请求 + 发给它的 PerLive 条
                    int c = seq++; t.Add(c, new byte[Bytes], root); var k = new ReqTable.Key(100 + (ulong)i, 0); t.Created(c, k);
                    for (int r = 0; r < PerLive; r++) t.Add(seq++, new byte[Bytes], k);
                }
                for (int n = 0; n < cycles; n++)
                {   // 开文件：活对象 0 上一条建域对象的请求 → 发 PerCycle 条 → 关它（关的那条也发给它）
                    var owner = new ReqTable.Key(100, 0); int c = seq++; t.Add(c, new byte[Bytes], owner); var f = new ReqTable.Key(100, 1000 + n); t.Created(c, f);
                    for (int r = 0; r < PerCycle; r++) t.Add(seq++, new byte[Bytes], f);
                    t.Add(seq++, new byte[Bytes], f); t.Close(f);
                }
                return (t.Count, t.Bytes);
            }
            int want = 1 + Live * (1 + PerLive);
            var rows = new List<(string N, string E, string A)>();
            var a = Run(true, Cycles, _ => false); var b = Run(true, 10, _ => false);
            rows.Add(("① 1 万次开关后：条目 / 字节（期望按活对象手算）", $"{want} / {want * Bytes}", $"{a.count} / {a.bytes}"));
            rows.Add(("② 循环 10 次与 1 万次条目相同（不随次数涨）", $"{b.count}", $"{a.count}"));
            var c = Run(false, Cycles, _ => false);
            rows.Add(("③ 负对照：关掉收集，条目随次数涨（> 1 万）", "是", c.count > Cycles ? "是" : $"否（{c.count}）"));
            // ④ 建过还活着的句柄的请求不能删：开关循环里每次的建对象请求都建了活句柄 → 这些建的请求留着（对象收了、建它的留着）
            int first = 1 + Live * (1 + PerLive), step = 1 + PerCycle + 1;   // 每轮 = 建 1 + 发 PerCycle + 关 1，建的那条序号 = first + 轮数 × step
            var d = Run(true, 100, s => s >= first && (s - first) % step == 0);
            rows.Add(("④ 建对象那条建了还活着的句柄：留下（100 次留 100 条 + 活对象那些）", $"{want + 100}", $"{d.count}"));
            // ⑤ 会话句柄关了：它和它的域对象一起收（父对象等子对象收完再收）
            {
                var t = new ReqTable(); var root = new ReqTable.Key(1, 0); t.Add(0, new byte[Bytes], root);
                t.Add(1, new byte[Bytes], root); var s = new ReqTable.Key(7, 0); t.Created(1, s);   // 取服务建会话 7
                t.Add(2, new byte[Bytes], s); var dom = new ReqTable.Key(7, 3); t.Created(2, dom);   // 会话 7 上建域对象 3
                t.Add(3, new byte[Bytes], dom);
                t.CloseSession(7);
                rows.Add(("⑤ 会话句柄关：会话与其域对象的请求、建会话那条全收（剩根 1 条）", "1", $"{t.Count}"));
            }
            // ⑥ 句柄依赖：会话 1 上第 1 条建了句柄（日志编号 7），会话 2 上第 3 条递了它。关会话 1 → 第 1 条被钉住，4 条都在；
            //   关会话 2 → 第 3 条删掉、解钉 → 第 1 条、会话 1、建会话 1 的第 0 条一起收，0 条；解钉调用 1 次、编号 7。负对照（不登记依赖）关会话 1 后剩 2 条
            foreach (bool dep in new[] { true, false })
            {
                var unused = new List<uint>(); var t = new ReqTable { Unuse = u => unused.Add(u) }; var root = new ReqTable.Key(0, 0);
                var s1 = new ReqTable.Key(1, 0); var s2 = new ReqTable.Key(2, 0);
                t.Add(0, new byte[Bytes], root); t.Created(0, s1); t.Add(1, new byte[Bytes], s1);
                t.Add(2, new byte[Bytes], root); t.Created(2, s2); t.Add(3, new byte[Bytes], s2);
                if (dep) t.Use(3, 7, 1);
                t.CloseSession(1); int afterS1 = t.Count;
                t.CloseSession(2); int afterS2 = t.Count;
                if (dep) rows.Add(("⑥ 句柄依赖：关会话 1 后 / 关会话 2 后条数、解钉调用", "4 / 0 / 7", $"{afterS1} / {afterS2} / {string.Join(",", unused)}"));
                else rows.Add(("⑥ 负对照：不登记依赖，关会话 1 后条数", "2", $"{afterS1}"));
            }
            // ⑦ 克隆会话共用一个域：会话 7 上建的域对象 3 从克隆出来的会话 8 关 → 建它的、发给它的、关它的全收（剩根、建会话 7、克隆会话 8 三条）；
            //   两个会话都关了才收域里剩下的对象。没登记克隆关系时收不掉建它的那条：恢复时重放它，多出一个没人关的对象（写模式文件 → 提交被拒 2002-6457）
            {
                var t = new ReqTable(); var root = new ReqTable.Key(1, 0); t.Add(0, new byte[Bytes], root);
                t.Add(1, new byte[Bytes], root); var s7 = new ReqTable.Key(7, 0); t.Created(1, s7);
                t.Add(2, new byte[Bytes], s7); t.Created(2, new ReqTable.Key(8, 0)); t.Cloned(8, 7);
                var dom = new ReqTable.Key(7, 3); t.Add(3, new byte[Bytes], new ReqTable.Key(7, 1)); t.Created(3, dom);
                var viaClone = new ReqTable.Key(8, 3); t.Add(4, new byte[Bytes], viaClone); t.Add(5, new byte[Bytes], viaClone); t.Close(viaClone, 5);
                rows.Add(("⑦ 克隆会话关掉另一会话建的域对象：剩根 + 建会话 + 克隆", "3", $"{t.Count}"));
                t.Add(6, new byte[Bytes], new ReqTable.Key(8, 1)); t.Created(6, new ReqTable.Key(8, 4));
                t.CloseSession(7); rows.Add(("⑦ 原会话先关、克隆还在：域对象 4 的建立不收", "是", t.Has(6) ? "是" : "否"));
                t.CloseSession(8); rows.Add(("⑦ 两个会话都关了：只剩根", "1", $"{t.Count}"));
            }
            // ⑧ 关闭与同号重建交错：线程甲关对象 3（处理完、还没记账）→ 线程乙建出新的对象 3 并先记账 → 甲的关闭后到。
            //   期望 旧的建立（2）和那条关闭（3）收掉，新的建立（4）留着；新对象正常关掉后全收
            {
                var t = new ReqTable(); var s7 = new ReqTable.Key(7, 0); t.Add(0, new byte[Bytes], new ReqTable.Key(1, 0)); t.Created(0, s7);
                var r = new ReqTable.Key(7, 1); var dom = new ReqTable.Key(7, 3);
                t.Add(2, new byte[Bytes], r); t.Created(2, dom);
                t.Add(4, new byte[Bytes], r); t.Created(4, dom);      // 乙先记账
                t.Add(3, new byte[Bytes], dom); t.Close(dom, 3);      // 甲的关闭后到
                rows.Add(("⑧ 迟到的关闭：旧建立 / 那条关闭 / 新建立 还在不在", "否 / 否 / 是", $"{(t.Has(2) ? "是" : "否")} / {(t.Has(3) ? "是" : "否")} / {(t.Has(4) ? "是" : "否")}"));
                t.Add(5, new byte[Bytes], dom); t.Close(dom, 5);
                rows.Add(("⑧ 新对象正常关掉：只剩建会话那条", "1", $"{t.Count}"));
            }
            // ⑨ 旧快照接回：同一个号两条建立（2 是旧版漏收的、4 才是存档时开着的）→ 只留后一条
            {
                var t = new ReqTable(); var r = new ReqTable.Key(7, 1); var dom = new ReqTable.Key(7, 3);
                t.Add(2, new byte[Bytes], r); t.Add(4, new byte[Bytes], r); t.Created(2, dom, true); t.Created(4, dom, true);
                rows.Add(("⑨ 旧快照同号两条建立：先建 / 后建 还在不在", "否 / 是", $"{(t.Has(2) ? "是" : "否")} / {(t.Has(4) ? "是" : "否")}"));
                t.Add(5, new byte[Bytes], dom); t.Close(dom, 5); rows.Add(("⑨ 关掉后全收", "0", $"{t.Count}"));
            }
            // ⑩ 恢复重放时域里原号被占（IpcService.Add）：关掉占着的、号给该得的；占着的是会话根就不动，改分别的号
            {
                var add = typeof(Ryujinx.HLE.HOS.Services.IpcService).GetMethod("Add", System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic);
                var root = new DomainProbe(); int rootId = root.ConvertToDomain(); var old = new DomainProbe(); var next = new DomainProbe(); var last = new DomainProbe();
                int id = (int)add.Invoke(root, new object[] { old });
                try
                {
                    Ryujinx.HLE.S2AHooks.SnapForceDomainIds = new Queue<int>(new[] { id, rootId });
                    int got = (int)add.Invoke(root, new object[] { next }), got2 = (int)add.Invoke(root, new object[] { last });
                    rows.Add(("⑩ 原号被占：后一个用回原号 / 占着的关了 / 后一个没关", "是 / 是 / 否", $"{(got == id ? "是" : "否")} / {(old.Closed ? "是" : "否")} / {(next.Closed ? "是" : "否")}"));
                    rows.Add(("⑩ 占着的是会话根：根没关 / 没抢到根的号", "是 / 是", $"{(root.Closed ? "否" : "是")} / {(got2 != rootId ? "是" : "否")}"));
                }
                finally { Ryujinx.HLE.S2AHooks.SnapForceDomainIds = null; }
            }
            int failures = 0;
            foreach ((string n, string e, string ac) in rows) { bool ok = e == ac; if (!ok) failures++; Console.WriteLine($"{(ok ? "✓" : "✗")} {n}：{e} → {ac}"); }
            return failures == 0 ? 0 : 1;
        }
    }
}
