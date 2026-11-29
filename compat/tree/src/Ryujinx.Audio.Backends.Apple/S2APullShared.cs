using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Runtime.Versioning;
using System.Threading;

namespace Ryujinx.Audio.Backends.Apple   // 平台例外：Apple 后端平台实现（原生拉取回调的共享结构，与 runtime/src/aout_pull.c 对齐）
{
    // S2Arm (11-29 爆音根因): 拉取环的共享状态放原生内存，CoreAudio 回调由原生函数（runtime/src/aout_pull.c）读它，不进托管。
    //   原先回调进 C#：GC 停顿多久，实时 IO 线程就被挡多久，环里存着的声音一帧也送不出去（一款动作游戏 Mac 局 GC 331.78 ms ↔
    //   回调最长间隔 340.9 ms ↔ 真缺口 310.8 ms）。字段与 aout_pull.c 的 s2a_aout_shared 逐字段对齐（偏移写死，那边有 _Static_assert）。
    //   原生层不在（只链托管的单测、旧宿主）时 Native = false：会话照旧用托管回调读同一份结构，行为与原先一样
    [StructLayout(LayoutKind.Explicit, Size = 104)]
    internal unsafe struct S2APullShared
    {
        [FieldOffset(0)] public byte* Ring;
        [FieldOffset(8)] public long RingRead;
        [FieldOffset(16)] public long RingWrite;
        [FieldOffset(24)] public long RenderedFrames;
        [FieldOffset(32)] public long LastRenderTicks;   // Stopwatch 刻度（苹果系统上 = CLOCK_UPTIME_RAW 纳秒，见 ClockMatches）
        [FieldOffset(40)] public long RenderMaxTicks;
        [FieldOffset(48)] public long CallbackDepth;
        [FieldOffset(56)] public long TestStallAtTicks;
        [FieldOffset(64)] public int RingMask;
        [FieldOffset(68)] public int RingFrames;
        [FieldOffset(72)] public int BytesPerFrame;
        [FieldOffset(76)] public int Underruns;
        [FieldOffset(80)] public int TestStallMs;
        [FieldOffset(84)] public int TestStallDone;
        [FieldOffset(88)] public bool Suspended;
        [FieldOffset(96)] public nint Wake;
    }

    [SupportedOSPlatform("macos")]
    [SupportedOSPlatform("ios")]
    internal static unsafe class S2APullNative
    {
        [DllImport("s2a_native")] private static extern nint s2a_aout_render_proc();
        [DllImport("s2a_native")] private static extern int s2a_aout_shared_open(S2APullShared* s);
        [DllImport("s2a_native")] private static extern void s2a_aout_shared_close(S2APullShared* s);
        [DllImport("s2a_native")] private static extern int s2a_aout_wait(S2APullShared* s, int ms);
        [DllImport("s2a_native")] private static extern void s2a_aout_wake(S2APullShared* s);
        [DllImport("s2a_native")] private static extern long s2a_aout_now_ns();
        [DllImport("s2a_native")] private static extern uint s2a_aout_stall_seq();
        [DllImport("s2a_native")] private static extern void s2a_aout_mlock(void* p, nuint n);
        [DllImport("s2a_native")] private static extern void s2a_aout_munlock(void* p, nuint n);

        // S2A_AUDIO_NATIVE_CB=0：退回托管回调（A/B 诊断用；缺省开）
        private static readonly bool _wanted = Environment.GetEnvironmentVariable("S2A_AUDIO_NATIVE_CB") != "0";
        private static int _state;   // 0 没试过、1 可用、-1 不可用
        private static string _why = "";

        public static string Why => _why;

        // 原生回调可用：导出在、两边时钟同源（只查一次，全进程共用）；本会话的叫醒信号量每次都建（已建过的照用）
        public static nint RenderProc(S2APullShared* probe)
        {
            if (Volatile.Read(ref _state) < 0)
            {
                return 0;
            }

            try
            {
                if (Volatile.Read(ref _state) == 0)
                {
                    if (!_wanted)
                    {
                        Fail("S2A_AUDIO_NATIVE_CB=0");

                        return 0;
                    }

                    if (!ClockMatches())
                    {
                        Fail($"时钟不同源（Stopwatch 频率 {Stopwatch.Frequency}）");

                        return 0;
                    }
                }

                nint proc = s2a_aout_render_proc();

                if (proc == 0 || s2a_aout_shared_open(probe) == 0)
                {
                    Fail("原生层没给回调 / 信号量");

                    return 0;
                }

                Volatile.Write(ref _state, 1);

                return proc;
            }
            catch (Exception e) when (e is DllNotFoundException || e is EntryPointNotFoundException)
            {
                Fail($"原生层没有这些导出（{e.GetType().Name}）");

                return 0;
            }
        }

        private static void Fail(string why)
        {
            _why = why;
            Volatile.Write(ref _state, -1);
        }

        // Stopwatch 与原生 CLOCK_UPTIME_RAW 纳秒同源（停播看门狗拿回调写的时刻跟托管的 now 相减）
        private static bool ClockMatches()
        {
            if (Stopwatch.Frequency != 1_000_000_000)
            {
                return false;
            }

            long a = Stopwatch.GetTimestamp(), n = s2a_aout_now_ns(), b = Stopwatch.GetTimestamp();

            return n >= a - 1_000_000 && n <= b + 1_000_000;
        }

        public static void Close(S2APullShared* s)
        {
            if (Volatile.Read(ref _state) > 0)
            {
                s2a_aout_shared_close(s);
            }
        }

        public static bool Wait(S2APullShared* s, int ms) => s2a_aout_wait(s, ms) != 0;

        public static void Wake(S2APullShared* s) => s2a_aout_wake(s);

        // 环页锁 / 解锁（runtime/src/aout_pull.c）：原生层没有导出就不锁
        private static bool _noLock;

        public static void Lock(byte* p, long bytes)
        {
            if (_noLock) return;
            try { s2a_aout_mlock(p, (nuint)bytes); }
            catch (Exception e) when (e is DllNotFoundException || e is EntryPointNotFoundException) { _noLock = true; }
        }

        public static void Unlock(byte* p, long bytes)
        {
            if (_noLock) return;
            try { s2a_aout_munlock(p, (nuint)bytes); }
            catch (Exception e) when (e is DllNotFoundException || e is EntryPointNotFoundException) { _noLock = true; }
        }

        // 长帧计数（runtime/src/aout_pull.c）：原生层旧、没有这个导出就一直 0（不预抬，别的照常）
        private static bool _noStallSeq;

        public static uint StallSeq()
        {
            if (_noStallSeq)
            {
                return 0;
            }

            try
            {
                return s2a_aout_stall_seq();
            }
            catch (EntryPointNotFoundException)
            {
                _noStallSeq = true;

                return 0;
            }
        }
    }
}
