// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
using Ryujinx.Audio.Backends.Apple;   // 平台例外：苹果音频后端的环容量派生（纯函数，不碰设备，各平台都能跑）
using Ryujinx.Audio.Renderer.Dsp;
using Ryujinx.Audio.Backends.Common;
using Ryujinx.Audio.Common;
using Ryujinx.Audio.Integration;
using Ryujinx.Memory;
using System;
using System.Threading;

namespace S2A.Services.Tests
{
    // GC 停顿加深预存（S2AGcDepth，11-29 爆音根因：设备取数放原生后，GC 停顿只挡渲染，环里的声音照播，预存要比刚经历过的停顿深）。
    //   纯函数：按时刻与 GC 累计暂停（100 ns 刻度）一步步喂，上限显式给 150 ms（不读环境变量）。一步 = 5 ms（一个渲染拍）。期望按规则手算：
    // ① 没有停顿：额外预存 0
    // ② 停顿 40 ms：目标 40 × 1.25 + 10 = 60 ms；按 1.25 倍实时往上爬（每 5 ms 一拍 +1.25 ms）——第一拍 1.25 ms，48 拍后到 60 ms 不再涨
    // ③ 停顿 300 ms：截在上限 150 ms
    // ④ 之后 59 秒没有停顿：仍 60 ms；过了 60 秒每秒降 2 ms：再 10 秒 → 40 ms，再 20 秒 → 0
    // ⑤ 续期：第 59 秒来一次 30 ms 停顿（目标 47.5 ms ≥ 现目标一半）→ 不往下放，从这次起再保持 60 秒
    // ⑥ 太小的停顿不续期：5 ms（16.25 ms < 60 的一半）→ 到点照降
    // ⑦ 上限 0（S2A_AUDIO_GC_DEPTH_MAX_MS=0 = 关）：停顿多大都 0
    // ⑧ 环留出加深余量（加深叠在水位上）：环 ≥ 水位（IO + IO/4 + 1024，至少 2048）+ 上限 7200 帧 + 一个 IO 周期（至少 512），取 2 的幂：
//    IO 0 / 512 → 9760 → 16384，IO 4096 → 17440 → 32768，IO 5120 → 19744 → 32768；且不小于原派生
// ⑩ 长帧预抬（第二轮）：没有停顿、长帧计数变一次 → 目标直接到上限 150 ms，照 1.25 倍实时往上爬（120 拍 = 600 ms 到顶）；
//    保持 60 秒（从长帧那一刻起算）后照降；起账前的计数变化不算（开局载入）
// ⑨ 包装链透传（游戏实际走的链：兼容层 → 声音峰值 → 失败改无声 → 平台会话）：真实会话报 IO 水位 6144 帧、GC 停顿不挡取数，
//    渲染器那头（HardwareDeviceImpl）读到的要一样（11-29 Mac 局：原先只透传在途深度，水位读 -1、GC 加深从没生效）；不报的会话 → -1 / 否
    static class AudioGcDepthTest
    {
        private const long Ms = 1_000_000, Beat = 5 * Ms;
        private const long Tick100ns = 10_000;   // 1 ms 的 TimeSpan 刻度

        [SoloTest("--audio-gc-depth")]
        private static int Check()
        {
            int bad = 0;
            void Row(string name, string expect, string actual, bool ok)
            {
                bad += ok ? 0 : 1;
                Console.WriteLine($"{(ok ? "✓" : "✗")} GC 加深预存 {name}：{expect} → {actual}");
            }

            long now = 1_000 * Ms, pause = 0, hint = 0;
            S2AGcDepthState s = default;
            long Step(long capMs = 150) { now += Beat; return S2AGcDepth.Step(ref s, now, pause, hint, capMs) / Ms; }
            long StepF(long capMs = 150) { now += Beat; return S2AGcDepth.Step(ref s, now, pause, hint, capMs); }

            Step();
            long r = 0;
            for (int i = 0; i < 100; i++) r = Step();
            Row("① 没有停顿", "0 ms", $"{r} ms", r == 0);

            pause += 40 * Tick100ns;
            long first = StepF();
            Row("② 第一拍", "1.25 ms", $"{first / 1e6:F2} ms", first == 1_250_000);
            for (int i = 0; i < 47; i++) r = Step();
            long at48 = r;
            for (int i = 0; i < 20; i++) r = Step();
            Row("② 爬到目标", "48 拍后 60 ms、之后不涨", $"{at48} / {r} ms", at48 == 60 && r == 60);

            S2AGcDepthState keep = s; long keepNow = now, keepPause = pause;

            // ④ 保持与下降（每拍 5 ms：1 秒 = 200 拍）
            void Seconds(int sec) { for (int i = 0; i < sec * 200; i++) r = Step(); }
            Seconds(59);
            Row("④ 59 秒没停顿", "仍 60 ms", $"{r} ms", r == 60);
            Seconds(1 + 10);
            Row("④ 过 60 秒后再 10 秒", "约 40 ms（每秒 2 ms）", $"{r} ms", r >= 39 && r <= 41);
            Seconds(20);
            Row("④ 再 20 秒", "0 ms", $"{r} ms", r == 0);

            // ⑤ 续期
            s = keep; now = keepNow; pause = keepPause;
            Seconds(59);
            pause += 30 * Tick100ns;
            Step();
            Seconds(59);
            Row("⑤ 30 ms 停顿续期后 59 秒", "仍 60 ms", $"{r} ms", r == 60);

            // ⑥ 小停顿不续期
            s = keep; now = keepNow; pause = keepPause;
            Seconds(59);
            pause += 5 * Tick100ns;
            Step();
            Seconds(11);
            Row("⑥ 5 ms 停顿不续期，过 60 秒后约 10 秒", "约 40 ms", $"{r} ms", r >= 39 && r <= 41);

            // ③ 上限
            s = default; now = 5_000 * Ms; pause = 0;
            Step();
            pause += 300 * Tick100ns;
            for (int i = 0; i < 200; i++) r = Step();
            Row("③ 停顿 300 ms", "截在 150 ms", $"{r} ms", r == 150);

            // ⑦ 关
            s = default; now = 9_000 * Ms; pause = 0;
            Step(0);
            pause += 300 * Tick100ns;
            for (int i = 0; i < 200; i++) r = Step(0);
            Row("⑦ 上限 0", "0 ms", $"{r} ms", r == 0);

            // ⑧ 环余量（缺省上限 150 ms = 7200 帧；本测试进程不设 S2A_AUDIO_GC_DEPTH_MAX_MS）
            if (S2AGcDepth.CapMs == 150)
            {
                foreach ((int io, int want) in new[] { (0, 16384), (512, 16384), (4096, 32768), (5120, 32768) })
                {
                    int ring = ApplePullHardwareDeviceSession.S2ARingFramesWithGcHeadroom(io);
                    Row($"⑧ IO {io}", $"环 {want} 帧（≥ 原派生 {ApplePullHardwareDeviceSession.S2ADeriveRingFrames(io)}）", $"{ring} 帧",
                        ring == want && ring >= ApplePullHardwareDeviceSession.S2ADeriveRingFrames(io));
                }
            }
            else
            {
                Row("⑧ 环余量", "缺省上限 150 ms", $"本进程上限 {S2AGcDepth.CapMs} ms（设了环境变量，跳过）", true);
            }

            // ⑩ 长帧预抬
            s = default; now = 20_000 * Ms; pause = 0; hint = 7;
            Step();
            for (int i = 0; i < 100; i++) r = Step();
            Row("⑩ 起账前的长帧不算", "0 ms", $"{r} ms", r == 0);
            hint++;
            for (int i = 0; i < 119; i++) r = Step();
            long at119 = r;
            r = Step();
            Row("⑩ 长帧后爬到上限", "119 拍 148 ms、120 拍 150 ms", $"{at119} / {r} ms", at119 == 148 && r == 150);
            Seconds(59);
            Row("⑩ 59 秒后", "仍 150 ms", $"{r} ms", r == 150);
            Seconds(1 + 10);
            Row("⑩ 过 60 秒后再 10 秒", "约 129 ms（保持从长帧那一刻起算：再降 10.6 秒）", $"{r} ms", r >= 128 && r <= 130);

            // ⑨ 包装链透传
            foreach ((bool reports, long io, bool tol) in new[] { (true, 6144L, true), (false, -1L, false) })
            {
                IHardwareDeviceDriver chain = new Ryujinx.Audio.Backends.CompatLayer.CompatLayerHardwareDeviceDriver(
                    new S2A.Services.AudioPeakDriver(new S2A.Services.AudioFallbackDriver(new ChainDriver(reports))));
                var dev = new HardwareDeviceImpl(chain, 2, 48000);
                Row($"⑨ 包装链（真实会话{(reports ? "报" : "不报")}）", $"IO 水位 {io}、GC 不挡 {(tol ? "是" : "否")}",
                    $"{dev.S2AIODepthFrames}、{(dev.S2AGcTolerant ? "是" : "否")}", dev.S2AIODepthFrames == io && dev.S2AGcTolerant == tol);
                dev.Dispose();
                chain.Dispose();   // 声音峰值驱动一次只许一个
            }

            Console.WriteLine(bad == 0 ? "GC 加深预存全部符合" : $"GC 加深预存有 {bad} 行不符");
            return bad == 0 ? 0 : 1;
        }

        private sealed class ChainSession() : HardwareDeviceSessionOutputBase(null, SampleFormat.PcmInt16, 48000, 2), IS2AOutputDepth
        {
            public long S2ABufferedFrames => 0;
            public override void QueueBuffer(AudioBuffer buffer) { }
            public override void Dispose() { }
            public override void PrepareToClose() { }
            public override void SetVolume(float volume) { }
            public override float GetVolume() => 1f;
            public override void Start() { }
            public override void Stop() { }
            public override ulong GetPlayedSampleCount() => 0;
            public override bool WasBufferFullyConsumed(AudioBuffer buffer) => true;
        }

        private sealed class ReportingSession() : HardwareDeviceSessionOutputBase(null, SampleFormat.PcmInt16, 48000, 2), IS2AOutputDepth, IS2AIOAwareDepth, IS2AGcTolerantOutput
        {
            public long S2ABufferedFrames => 0;
            public long S2AIODepthFrames => 6144;
            public bool S2AGcTolerant => true;
            public override void QueueBuffer(AudioBuffer buffer) { }
            public override void Dispose() { }
            public override void PrepareToClose() { }
            public override void SetVolume(float volume) { }
            public override float GetVolume() => 1f;
            public override void Start() { }
            public override void Stop() { }
            public override ulong GetPlayedSampleCount() => 0;
            public override bool WasBufferFullyConsumed(AudioBuffer buffer) => true;
        }

        private sealed class ChainDriver(bool reports) : IHardwareDeviceDriver
        {
            private readonly ManualResetEvent _update = new(false), _pause = new(true);
            public float Volume { get; set; } = 1f;
            public static bool IsSupported => true;

            public IHardwareDeviceSession OpenDeviceSession(IHardwareDeviceDriver.Direction direction, IVirtualMemoryManager memoryManager, SampleFormat sampleFormat, uint sampleRate, uint channelCount) =>
                reports ? new ReportingSession() : new ChainSession();

            public ManualResetEvent GetUpdateRequiredEvent() => _update;
            public ManualResetEvent GetPauseEvent() => _pause;
            public bool SupportsDirection(IHardwareDeviceDriver.Direction direction) => true;
            public bool SupportsSampleRate(uint sampleRate) => true;
            public bool SupportsSampleFormat(SampleFormat sampleFormat) => true;
            public bool SupportsChannelCount(uint channelCount) => channelCount == 2;
            public void Dispose() { }
        }
    }
}
