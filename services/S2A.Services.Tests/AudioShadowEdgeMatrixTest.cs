// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
using Ryujinx.Audio.Renderer.Common;
using System;

namespace S2A.Services.Tests
{
    // 影子快照 / 落账拷邻接矩阵（D-2BR5，0.6.11 回归）：老修订渲染器的 live 邻接矩阵没初始化（工作缓冲为空），影子那份初始化过。
    //   期望手算（2 个节点）：
    //   ① 没初始化的 → 初始化过的：不抛（修前读 null 的存储空引用）；目的端原有的边 0→1 不被改
    //   ② 初始化过的 → 没初始化的：不抛（落账方向）
    //   ③ 两边都初始化：源有边 1→0、目的端没有 → 拷后目的端 1→0 相连、0→1 不连（照常逐位拷）
    static class AudioShadowEdgeMatrixTest
    {
        static EdgeMatrix Made(int nodes)
        {
            var m = new EdgeMatrix();
            m.Initialize(new byte[EdgeMatrix.GetWorkBufferSize(nodes)], nodes);
            return m;
        }

        static Exception Try(Action a) { try { a(); return null; } catch (Exception e) { return e; } }

        [SoloTest("--audio-shadow-edge-matrix")]
        private static int Run()
        {
            int bad = 0;
            void Check(bool ok, string what) { if (!ok) bad++; Console.WriteLine($"{(ok ? "✓" : "✗")} {what}"); }

            var bare = new EdgeMatrix();
            var shadow = Made(2); shadow.Connect(0, 1);
            Exception e1 = Try(() => bare.S2ACopyTo(shadow));
            Check(e1 == null && shadow.Connected(0, 1), $"① 没初始化的 → 初始化过的：{e1?.GetType().Name ?? "不抛"}（期望不抛；修前 NullReferenceException）、目的端原有边 0→1 {(shadow.Connected(0, 1) ? "还在" : "没了")}");

            Exception e2 = Try(() => shadow.S2ACopyTo(bare));
            Check(e2 == null, $"② 初始化过的 → 没初始化的：{e2?.GetType().Name ?? "不抛"}（期望不抛）");

            var src = Made(2); src.Connect(1, 0);
            var dst = Made(2); dst.Connect(0, 1);
            src.S2ACopyTo(dst);
            Check(dst.Connected(1, 0) && !dst.Connected(0, 1), $"③ 两边都初始化：拷后 1→0 {(dst.Connected(1, 0) ? "相连" : "不连")}（期望相连）、0→1 {(dst.Connected(0, 1) ? "相连" : "不连")}（期望不连）");

            return bad == 0 ? 0 : 1;
        }
    }
}
