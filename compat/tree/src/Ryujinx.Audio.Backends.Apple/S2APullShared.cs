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
        [FieldOffset(32)] public long LastRenderNs;      // 原生时钟 s2a_aout_now_ns（CLOCK_UPTIME_RAW 纳秒）：两边都用它，不跟 Stopwatch 比
        [FieldOffset(40)] public long RenderMaxNs;
        [FieldOffset(48)] public long CallbackDepth;
        [FieldOffset(56)] public long TestStallAtNs;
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

        // 原生回调入口 + 本会话的叫醒信号量（已建过的照用）。原生回调是唯一实现：导出取不到属于构建错误（宿主 DirectPInvoke 静态链，
        //   缺符号链接期就报），这里不退路；信号量建不起来抛异常，驱动照常按建会话失败处理
        public static nint RenderProc(S2APullShared* s)
        {
            nint proc = s2a_aout_render_proc();

            if (proc == 0 || s2a_aout_shared_open(s) == 0)
            {
                throw new InvalidOperationException("原生拉取回调：取不到回调入口或叫醒信号量");
            }

            return proc;
        }

        // 写进共享结构的时刻一律用原生时钟（与回调同一个 CLOCK_UPTIME_RAW），不跟 Stopwatch 比
        public static long NowNs() => s2a_aout_now_ns();

        public static void Close(S2APullShared* s) => s2a_aout_shared_close(s);

        public static bool Wait(S2APullShared* s, int ms) => s2a_aout_wait(s, ms) != 0;

        public static void Wake(S2APullShared* s) => s2a_aout_wake(s);

        // 环页锁 / 解锁（runtime/src/aout_pull.c；锁失败照用）
        public static void Lock(byte* p, long bytes) => s2a_aout_mlock(p, (nuint)bytes);

        public static void Unlock(byte* p, long bytes) => s2a_aout_munlock(p, (nuint)bytes);

        // 长帧计数（runtime/src/aout_pull.c：一帧 ≥ 200 ms 记一笔）
        public static uint StallSeq() => s2a_aout_stall_seq();
    }
}
