// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
using Ryujinx.Audio.Renderer.Common;
using Ryujinx.Audio.Renderer.Server;
using Ryujinx.Audio.Renderer.Server.Mix;
using System;
using System.Reflection;

namespace S2A.Services.Tests
{
    // 影子混音的效果处理顺序表（D-82F6 / D-NN9N 的根因，0.6.11 回归）：MixInfo 存的是顺序表的裸指针。影子快照（MixContext.S2ASnapshotTo）
    //   原先整结构体拷贝，影子混音的指针指着 live 的表；锁外解析段改影子混音的表 = 直接改 live 的表，渲染拍同时在读。
    //   期望手算（1 个混音、每混音 4 格顺序表；live 表 [2, 0, -1, -1]）：
    //   ① 快照后影子表内容 = [2, 0, -1, -1]，且影子表不是 live 那块内存（指针不同）
    //   ② 「解析段」把影子表改成 [1, 3, 2, -1]：live 表逐字仍是 [2, 0, -1, -1]（修前跟着变成 [1, 3, 2, -1]）
    //   ③ 落账（S2ACommitFrom）后 live 表 = [1, 3, 2, -1]，且 live 仍用自己那块内存（指针没被影子的换走）
    static class AudioShadowMixOrderTest
    {
        const int OrderLength = 4;

        static MixContext Context(Memory<int> order, out int[] backing)
        {
            var behaviour = new BehaviourInfo();
            backing = GC.AllocateArray<int>(OrderLength, pinned: true);   // live 的表在固定的工作缓冲里（同 AudioRenderSystem.Initialize）
            Memory<int> table = order.IsEmpty ? backing.AsMemory() : order;
            var mixes = new MixInfo[1];
            mixes[0] = new MixInfo(table, ref behaviour) { MixId = 0, IsUsed = true };
            var ctx = new MixContext();
            ctx.Initialize(new int[1], mixes, GC.AllocateArray<byte>(NodeStates.GetWorkBufferSize(1), pinned: true), new byte[EdgeMatrix.GetWorkBufferSize(1)]);
            return ctx;
        }

        static string Show(Span<int> s) => "[" + string.Join(", ", s.ToArray()) + "]";

        [SoloTest("--audio-shadow-mix-order")]
        private static int Run()
        {
            int bad = 0;
            void Check(bool ok, string what) { if (!ok) bad++; Console.WriteLine($"{(ok ? "✓" : "✗")} {what}"); }

            MixContext live = Context(Memory<int>.Empty, out _);
            int[] want = [2, 0, -1, -1];
            want.AsSpan().CopyTo(live.GetState(0).EffectProcessingOrderArray);

            // 影子：同 S2AUpdateShadow 的构建（混音结构体数组新建、不带表），再绑自己的表；修前没有这一步（反射找不到就跳过 = 修前的行为）
            var shadow = new MixContext();
            shadow.Initialize(new int[1], new MixInfo[1], GC.AllocateArray<byte>(NodeStates.GetWorkBufferSize(1), pinned: true), new byte[EdgeMatrix.GetWorkBufferSize(1)]);
            typeof(MixContext).GetMethod("S2ABindOwnEffectOrders", BindingFlags.NonPublic | BindingFlags.Instance)?.Invoke(shadow, [live]);

            live.S2ASnapshotTo(shadow);
            Span<int> shadowOrder = shadow.GetState(0).EffectProcessingOrderArray;
            Span<int> liveOrder = live.GetState(0).EffectProcessingOrderArray;
            bool same = !shadowOrder.IsEmpty && !liveOrder.IsEmpty && System.Runtime.CompilerServices.Unsafe.AreSame(ref shadowOrder[0], ref liveOrder[0]);
            Check(shadowOrder.SequenceEqual(want) && !same, $"① 快照后影子表 {Show(shadowOrder)}（期望 [2, 0, -1, -1]）、不是 live 那块内存（{(same ? "是同一块" : "不同")}）");

            int[] parsed = [1, 3, 2, -1];
            parsed.AsSpan().CopyTo(shadow.GetState(0).EffectProcessingOrderArray);   // 解析段：MixInfo.Update 在影子上清表重填
            Check(live.GetState(0).EffectProcessingOrderArray.SequenceEqual(want),
                $"② 解析段改影子表后 live 表 {Show(live.GetState(0).EffectProcessingOrderArray)}（期望逐字不变 [2, 0, -1, -1]；修前跟着变成 [1, 3, 2, -1]）");

            live.S2ACommitFrom(shadow);
            Span<int> after = live.GetState(0).EffectProcessingOrderArray;
            bool liveOwn = !after.IsEmpty && System.Runtime.CompilerServices.Unsafe.AreSame(ref after[0], ref liveOrder[0]);
            Check(after.SequenceEqual(parsed) && liveOwn, $"③ 落账后 live 表 {Show(after)}（期望 [1, 3, 2, -1]）、仍用自己那块内存（{(liveOwn ? "是" : "否")}）");

            return bad == 0 ? 0 : 1;
        }
    }
}
