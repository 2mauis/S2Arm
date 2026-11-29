// 声音拉取回调放原生（11-29 爆音根因）：CoreAudio 的实时 IO 线程原先回调进 C#（ApplePullHardwareDeviceSession.RenderCallback）。
//   托管入口要等 GC 结束才放行，一次 GC 停顿多久，设备就断供多久：一款动作游戏 Mac 局 GC 331.78 ms ↔ 回调最长间隔 340.9 ms ↔ 真缺口 310.8 ms，
//   4 局 15 次 ≥30 ms 的 GC 后面都跟着断音。环里存着的声音（配速水位 128 ms）在回调被挡住时一帧也送不出去。
// 做法：回调本身改成这里的 C 函数，只读共享结构里的环（C# 分配的原生内存），从不进托管。GC 停顿只挡住送数方（pace 线程、渲染器），
//   环里已有的声音照常播完；水位够深就听不出来。
// 共享结构的字段与 C# 端 S2APullShared（compat/tree/src/Ryujinx.Audio.Backends.Apple/S2APullShared.cs）逐字段对齐，改一边要改另一边；
//   单测 runtime/tests/t_aout_pull.c 核对偏移。内存序同 C# 原实现：写者先写字节、再 release 发布写指针；读者 acquire 读写指针、读完 release 发布读指针
//   （C# Volatile.Read / Write = acquire / release，Interlocked = 全屏障）。
// 回调里不加锁、不分配、不打日志（实时线程）；唯一的系统调用是叫醒 pace 线程的 dispatch_semaphore_signal（实时线程安全）。
#if defined(__APPLE__)   // 只有苹果后端用（安卓走自己的 AAudio 输出）
#include <dispatch/dispatch.h>
#include <sys/mman.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct s2a_aout_shared {
    uint8_t *ring;              //  0 环字节（帧域寻址：下标 = 帧偏移 & ring_mask，字节落点 = 下标 × bytes_per_frame）
    int64_t ring_read;          //  8 单调递增帧偏移；唯一写者 = 回调
    int64_t ring_write;         // 16 单调递增帧偏移；唯一写者 = pace 线程
    int64_t rendered_frames;    // 24 回调消费的环帧数（欠载补的零不进账）
    int64_t last_render_ns;     // 32 最近一次回调进入的时刻（停播看门狗）
    int64_t render_max_ns;      // 40 单次回调耗时最大值（近似值：先读后写、不是原子取大，只作诊断；看门狗取走清零）
    int64_t callback_depth;     // 48 在飞回调数（停器件后等它归零）
    int64_t test_stall_at_ns;   // 56 测试钩子 S2A_AUDIO_TEST_ENQ_STALL_AT：到这个时刻一次回调睡 test_stall_ms（0 = 关）
    int32_t ring_mask;          // 64
    int32_t ring_frames;        // 68
    int32_t bytes_per_frame;    // 72
    int32_t underruns;          // 76 环里不够一拍、补零的次数
    int32_t test_stall_ms;      // 80
    int32_t test_stall_done;    // 84 钩子已触发（C# 侧见到后打一行）
    uint8_t suspended;          // 88 静默：置位后回调不读环、整拍填零
    uint8_t pad_[7];            // 89
    void *wake;                 // 96 dispatch_semaphore_t：叫醒 pace 线程（替代 C# 的 AutoResetEvent）
} s2a_aout_shared;              // 104

_Static_assert(offsetof(s2a_aout_shared, ring_mask) == 64, "S2APullShared 布局");
_Static_assert(offsetof(s2a_aout_shared, suspended) == 88, "S2APullShared 布局");
_Static_assert(offsetof(s2a_aout_shared, wake) == 96 && sizeof(s2a_aout_shared) == 104, "S2APullShared 布局");

// CoreAudio 的 AudioBufferList（只用第一块：拉取档交错 PCM，一块）；不引 AudioToolbox 头，布局与系统一致（mBuffers 在 8 字节处）
typedef struct { uint32_t channels, bytes; void *data; } s2a_abuf;
typedef struct { uint32_t n; s2a_abuf b[1]; } s2a_ablist;

// 时钟：与 .NET Stopwatch 在苹果系统上同源（System.Native 的 GetTimestamp = clock_gettime_nsec_np(CLOCK_UPTIME_RAW)，频率 1e9）；
//   C# 侧起会话时比对一次，对不上就不用原生回调
int64_t s2a_aout_now_ns(void) { return (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

// AURenderCallback：refcon = 共享结构
static int32_t aout_render(void *refcon, void *flags, const void *ts, uint32_t bus, uint32_t frames, void *io) {
    (void)flags; (void)ts; (void)bus;
    s2a_aout_shared *s = refcon;
    __atomic_fetch_add(&s->callback_depth, 1, __ATOMIC_SEQ_CST);
    int64_t t0 = s2a_aout_now_ns();
    __atomic_store_n(&s->last_render_ns, t0, __ATOMIC_RELEASE);
    if (io) {
        s2a_abuf *b = &((s2a_ablist *)io)->b[0];
        int bpf = s->bytes_per_frame;
        int64_t want = (int64_t)frames * bpf;
        int need = (int)(want < (int64_t)b->bytes ? want : (int64_t)b->bytes);
        int take = 0; int64_t read = 0;
        if (!__atomic_load_n(&s->suspended, __ATOMIC_ACQUIRE) && bpf > 0) {
            int64_t write = __atomic_load_n(&s->ring_write, __ATOMIC_ACQUIRE);
            read = s->ring_read;   // 唯一写者是本回调
            int64_t avail = write - read, fit = need / bpf;
            int take_frames = (int)(avail < fit ? avail : fit);
            if (take_frames < 0) take_frames = 0;
            take = take_frames * bpf;
            const uint8_t *ring = s->ring; int mask = s->ring_mask, rf = s->ring_frames;
            for (int off = 0; off < take;) {   // 环回绕：整帧两段拷贝
                int idx = (int)((read + off / bpf) & mask);
                int n = (rf - idx) * bpf; if (n > take - off) n = take - off;
                memcpy((uint8_t *)b->data + off, ring + (size_t)idx * (size_t)bpf, (size_t)n);
                off += n;
            }
        }
        if (need > take) { memset((uint8_t *)b->data + take, 0, (size_t)(need - take)); __atomic_fetch_add(&s->underruns, 1, __ATOMIC_SEQ_CST); }
        if (b->bytes > (uint32_t)need) memset((uint8_t *)b->data + need, 0, (size_t)(b->bytes - (uint32_t)need));   // 设备给的槽比本拍大：余量清零
        int64_t at = s->test_stall_at_ns;
        if (at > 0 && !s->test_stall_done && t0 >= at) { s->test_stall_done = 1; usleep((useconds_t)s->test_stall_ms * 1000u); }
        if (take > 0) {
            __atomic_store_n(&s->ring_read, read + take / bpf, __ATOMIC_RELEASE);   // 读完才发布读指针
            __atomic_fetch_add(&s->rendered_frames, take / bpf, __ATOMIC_SEQ_CST);
            if (s->wake) dispatch_semaphore_signal((dispatch_semaphore_t)s->wake);   // 记账、补环在 pace 线程
        }
    }
    int64_t dt = s2a_aout_now_ns() - t0;
    if (dt > __atomic_load_n(&s->render_max_ns, __ATOMIC_ACQUIRE)) __atomic_store_n(&s->render_max_ns, dt, __ATOMIC_RELEASE);
    __atomic_fetch_sub(&s->callback_depth, 1, __ATOMIC_SEQ_CST);
    return 0;
}

void *s2a_aout_render_proc(void) { return (void *)aout_render; }

// 建 / 拆叫醒信号量（C# 在会话建立 / 释放时调；拆之前器件已停、回调已静止）
int s2a_aout_shared_open(s2a_aout_shared *s) {
    if (!s) return 0;
    if (!s->wake) s->wake = (void *)dispatch_semaphore_create(0);
    return s->wake != NULL;
}
void s2a_aout_shared_close(s2a_aout_shared *s) {
    if (s && s->wake) { dispatch_release((dispatch_semaphore_t)s->wake); s->wake = NULL; }
}

// pace 线程的等待 / 叫醒：语义同 AutoResetEvent（多次叫醒并成一次——醒来后把攒下的计数清掉，免得空转好几轮）。
//   ms < 0 = 一直等。返回 1 = 被叫醒，0 = 超时。等待时线程在原生里，不拖 GC
int s2a_aout_wait(s2a_aout_shared *s, int ms) {
    if (!s || !s->wake) { if (ms > 0) usleep((useconds_t)ms * 1000u); return 0; }
    dispatch_semaphore_t sem = (dispatch_semaphore_t)s->wake;
    dispatch_time_t until = ms < 0 ? DISPATCH_TIME_FOREVER : dispatch_time(DISPATCH_TIME_NOW, (int64_t)ms * 1000000);
    if (dispatch_semaphore_wait(sem, until) != 0) return 0;
    while (dispatch_semaphore_wait(sem, DISPATCH_TIME_NOW) == 0) {}
    return 1;
}
void s2a_aout_wake(s2a_aout_shared *s) { if (s && s->wake) dispatch_semaphore_signal((dispatch_semaphore_t)s->wake); }

// 长帧预抬（11-29 第二轮）：渲染一帧 ≥ 200 ms（多是进新场景、着色器现编爆发）时，紧接着常有长 GC 停顿（一款动作游戏 Mac 局：
//   1551 ms 的一帧编了 101 条管线，下一帧里 gen0 只晋升 19 KB 却停了 152.86 ms，送数线程停 179 ms，比环里约 120 ms 的预存长）。
//   GC 加深是停过才抬，第一次长停顿挡不住；图形每帧末把整帧耗时交到这里（hle_nvn.c），够长就记一笔，送数线程看到计数变了就让渲染器先抬预存
static uint32_t g_stall_seq;
void s2a_audio_stall_hint(double frame_ms) { if (frame_ms >= 200.0) __atomic_fetch_add(&g_stall_seq, 1, __ATOMIC_RELAXED); }
uint32_t s2a_aout_stall_seq(void) { return __atomic_load_n(&g_stall_seq, __ATOMIC_RELAXED); }

// 环页锁进物理内存（回调每 10 ms 都读，换出后回调里缺页 = 断音）。失败照用、不报
void s2a_aout_mlock(void *p, size_t n) { if (p && n) (void)mlock(p, n); }
void s2a_aout_munlock(void *p, size_t n) { if (p && n) (void)munlock(p, n); }
#endif
