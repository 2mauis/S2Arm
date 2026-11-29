using System;
using System.Threading;

namespace Ryujinx.Audio.Renderer.Dsp
{
    /// <summary>S2Arm (11-29 爆音根因): per-processor state of <see cref="S2AGcDepth"/>.</summary>
    public struct S2AGcDepthState
    {
        public long LastNs;           // 上一次 Step 的时刻（0 = 还没起账）
        public long LastPauseTicks;   // 上一次读到的 GC 累计暂停（TimeSpan 刻度，100 ns）
        public long TargetNs;         // 想要的额外预存
        public long CurNs;            // 现在给出的额外预存（向 TargetNs 爬升）
        public long LastBumpNs;       // 最近一次抬高 / 续期的时刻
        public long LastHintSeq;      // 上一次看到的长帧计数（见 S2AGcDepth.Hint）
    }

    /// <summary>
    /// S2Arm (11-29 爆音根因): the render loop's depth floor follows the GC pauses it has just lived through.
    /// The render thread is managed, so every GC pause freezes it; the output (native callback) keeps playing what is
    /// buffered, so the buffer must outlast the pause. A pause of P raises the target to P × 1.25 + 10 ms (capped,
    /// S2A_AUDIO_GC_DEPTH_MAX_MS, default 150 ms, 0 = off); the extra depth is built up at 1.25 × real time (no burst of
    /// renders), held 60 s after the last pause that came close to it, then let down by 2 ms per second.
    /// A long frame (≥ 200 ms, scene load / shader compile burst, <see cref="Hint"/>) raises the target to the cap before any pause:
    /// the first long GC pause of such a burst came right after it (11-29 round 2: 152.86 ms, the only gap of the run).
    /// Only outputs whose device callback does not enter managed code use it (<see cref="Integration.IS2AGcTolerantOutput"/>):
    /// for the others the buffer does not help and the latency would be wasted.
    /// 一款动作游戏 Mac 局：gen1 压缩 35–66 ms 每局都有，换出时 gen2 到 332 ms；配速水位 30 ms 的设备上每次都断音。
    /// </summary>
    public static class S2AGcDepth
    {
        public static readonly long CapMs = ParseCap(Environment.GetEnvironmentVariable("S2A_AUDIO_GC_DEPTH_MAX_MS"));
        public const long MarginMs = 10;
        public const long HoldMs = 60_000;
        public const long DecayMsPerSecond = 2;

        // 诊断读数（声音诊断 10 秒一行取走）：本窗口抬高次数、长帧预抬次数、最长一次停顿（µs）、当前额外预存（ms）
        public static long Bumps;
        public static long Hints;
        public static long MaxPauseUs;
        public static long CurrentMs;

        private static long ParseCap(string v) => long.TryParse(v, out long ms) && ms >= 0 ? Math.Min(ms, 1000) : 150;

        public static long CapFrames(int sampleRate) => CapMs * sampleRate / 1000;

        // 长帧计数：输出的送数线程看到原生的长帧计数变了就调一次（runtime/src/aout_pull.c s2a_audio_stall_hint）
        private static long _hintSeq;

        public static void Hint() => Interlocked.Increment(ref _hintSeq);

        /// <summary>One step per render: <paramref name="pauseTotalTicks"/> = GC.GetTotalPauseDuration().Ticks. Returns the extra depth in ns.</summary>
        public static long Step(ref S2AGcDepthState s, long nowNs, long pauseTotalTicks) => Step(ref s, nowNs, pauseTotalTicks, Volatile.Read(ref _hintSeq), CapMs);

        public static long Step(ref S2AGcDepthState s, long nowNs, long pauseTotalTicks, long hintSeq, long capMs)
        {
            if (capMs <= 0)
            {
                return 0;
            }

            if (s.LastNs == 0)
            {
                s.LastNs = nowNs;
                s.LastPauseTicks = pauseTotalTicks;
                s.LastHintSeq = hintSeq;   // 起账前的长帧（开局载入）不算

                return 0;
            }

            long dt = Math.Max(0, nowNs - s.LastNs);
            long pauseNs = Math.Max(0, pauseTotalTicks - s.LastPauseTicks) * 100;
            s.LastNs = nowNs;
            s.LastPauseTicks = pauseTotalTicks;

            long capNs = capMs * 1_000_000;
            long marginNs = MarginMs * 1_000_000;

            if (pauseNs > 0)
            {
                long us = pauseNs / 1000;

                if (us > Volatile.Read(ref MaxPauseUs))
                {
                    Volatile.Write(ref MaxPauseUs, us);
                }

                long want = Math.Min(capNs, pauseNs + pauseNs / 4 + marginNs);

                if (want > s.TargetNs)
                {
                    if (want - s.TargetNs >= 5_000_000)
                    {
                        Interlocked.Increment(ref Bumps);
                    }

                    s.TargetNs = want;
                    s.LastBumpNs = nowNs;
                }
                else if (want * 2 >= s.TargetNs)
                {
                    s.LastBumpNs = nowNs;   // 停顿到了目标的一半以上：续期，不往下放
                }
            }

            if (hintSeq != s.LastHintSeq)
            {
                s.LastHintSeq = hintSeq;
                Interlocked.Increment(ref Hints);
                s.TargetNs = Math.Max(s.TargetNs, capNs);   // 长帧之后的停顿多大不知道：直接给到上限，保持与下降同停顿
                s.LastBumpNs = nowNs;
            }

            if (s.TargetNs > 0 && nowNs - s.LastBumpNs > HoldMs * 1_000_000)
            {
                s.TargetNs = Math.Max(0, s.TargetNs - dt * DecayMsPerSecond / 1000);
            }

            s.CurNs = s.CurNs < s.TargetNs ? Math.Min(s.TargetNs, s.CurNs + dt / 4) : s.TargetNs;
            Volatile.Write(ref CurrentMs, s.CurNs / 1_000_000);

            return s.CurNs;
        }
    }
}
