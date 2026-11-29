// 原生拉取回调单测（runtime/src/aout_pull.c，11-29 爆音根因）。期望按规则手写：
//   ① 环里够一拍：整拍照搬，读指针 / 已渲染帧前进，不记欠载；② 环回绕：跨环尾的一拍分两段拷，字节顺序不乱；
//   ③ 环里不够：有多少拷多少、其余补零、欠载 +1、只按拷走的帧记账；④ 静默（suspended）：整拍填零、不动读指针（不算欠载以外的账）；
//   ⑤ 设备槽比本拍大：槽尾也清零；⑥ 叫醒语义同 AutoResetEvent：叫醒多次只醒一次、之后超时；没人叫 = 超时；
//   ⑦ 回调后在飞计数归零、写了进入时刻；⑧ 共享结构偏移与 C# S2APullShared 一致（编译期断言之外再核一遍跑出来的值）
//   ⑨ 长帧计数：一帧不到 200 ms 不记，≥ 200 ms 每帧 +1（渲染器据此先抬预存）
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>

typedef struct s2a_aout_shared {
    uint8_t *ring; int64_t ring_read, ring_write, rendered_frames, last_render_ns, render_max_ns, callback_depth, test_stall_at_ns;
    int32_t ring_mask, ring_frames, bytes_per_frame, underruns, test_stall_ms, test_stall_done; uint8_t suspended, pad_[7]; void *wake;
} s2a_aout_shared;
typedef int32_t (*render_fn)(void *, void *, const void *, uint32_t, uint32_t, void *);
void *s2a_aout_render_proc(void);
int s2a_aout_shared_open(s2a_aout_shared *s);
void s2a_aout_shared_close(s2a_aout_shared *s);
int s2a_aout_wait(s2a_aout_shared *s, int ms);
void s2a_aout_wake(s2a_aout_shared *s);
int64_t s2a_aout_now_ns(void);

typedef struct { uint32_t channels, bytes; void *data; } abuf;
typedef struct { uint32_t n; abuf b[1]; } ablist;

static int bad;
#define CHECK(c, ...) do { if (!(c)) { printf("✗ "); printf(__VA_ARGS__); printf("\n"); bad++; } } while (0)

enum { BPF = 4, FRAMES = 16 };   // 2ch PCM16、环 16 帧
static uint8_t ring[FRAMES * BPF], out[64 * BPF];
static void put(s2a_aout_shared *s, int frames) {   // 写者：按帧序号填字节（帧 k 的 4 字节都是 k & 0xff）
    for (int i = 0; i < frames; i++) { int64_t f = s->ring_write + i; memset(ring + (f & (FRAMES - 1)) * BPF, (int)(f & 0xff), BPF); }
    s->ring_write += frames;
}
static int call(render_fn fn, s2a_aout_shared *s, uint32_t frames, uint32_t slot_bytes) {
    memset(out, 0xEE, sizeof out);
    ablist l = {1, {{2, slot_bytes, out}}};
    return fn(s, NULL, NULL, 0, frames, &l);
}
static int frame_is(int at, int v) { for (int b = 0; b < BPF; b++) if (out[at * BPF + b] != (uint8_t)v) return 0; return 1; }

int main(void) {
    CHECK(offsetof(s2a_aout_shared, ring_mask) == 64 && offsetof(s2a_aout_shared, suspended) == 88 && offsetof(s2a_aout_shared, wake) == 96 && sizeof(s2a_aout_shared) == 104,
          "⑧ 偏移：ring_mask %zu suspended %zu wake %zu size %zu", offsetof(s2a_aout_shared, ring_mask), offsetof(s2a_aout_shared, suspended), offsetof(s2a_aout_shared, wake), sizeof(s2a_aout_shared));
    render_fn fn = (render_fn)s2a_aout_render_proc();
    s2a_aout_shared s = {0};
    s.ring = ring; s.ring_frames = FRAMES; s.ring_mask = FRAMES - 1; s.bytes_per_frame = BPF;
    CHECK(s2a_aout_shared_open(&s) == 1 && s.wake, "建信号量");

    put(&s, 8);
    int64_t t0 = s2a_aout_now_ns();
    call(fn, &s, 6, 6 * BPF);
    int ok = 1; for (int i = 0; i < 6; i++) ok &= frame_is(i, i);
    CHECK(ok && s.ring_read == 6 && s.rendered_frames == 6 && s.underruns == 0, "① 整拍：读 %lld 已渲染 %lld 欠载 %d", (long long)s.ring_read, (long long)s.rendered_frames, s.underruns);
    CHECK(s.callback_depth == 0 && s.last_render_ns >= t0, "⑦ 在飞 %lld、进入时刻已写", (long long)s.callback_depth);

    put(&s, 12);   // 写到 20，读在 6：可读 14，跨环尾（下标 6..15 再 0..3）
    call(fn, &s, 14, 14 * BPF);
    ok = 1; for (int i = 0; i < 14; i++) ok &= frame_is(i, 6 + i);
    CHECK(ok && s.ring_read == 20, "② 回绕：读 %lld", (long long)s.ring_read);

    put(&s, 3);
    call(fn, &s, 8, 8 * BPF);
    ok = frame_is(0, 20) && frame_is(1, 21) && frame_is(2, 22); for (int i = 3; i < 8; i++) ok &= frame_is(i, 0);
    CHECK(ok && s.ring_read == 23 && s.rendered_frames == 23 && s.underruns == 1, "③ 不够：读 %lld 已渲染 %lld 欠载 %d", (long long)s.ring_read, (long long)s.rendered_frames, s.underruns);

    put(&s, 4); s.suspended = 1;
    call(fn, &s, 4, 4 * BPF);
    ok = 1; for (int i = 0; i < 4; i++) ok &= frame_is(i, 0);
    CHECK(ok && s.ring_read == 23 && s.underruns == 2, "④ 静默：填零、读不动（%lld）", (long long)s.ring_read);
    s.suspended = 0;

    call(fn, &s, 2, 8 * BPF);
    ok = frame_is(0, 23) && frame_is(1, 24); for (int i = 2; i < 8; i++) ok &= frame_is(i, 0);
    CHECK(ok && s.ring_read == 25, "⑤ 槽尾清零、只拿本拍 2 帧（读 %lld）", (long long)s.ring_read);

    while (s2a_aout_wait(&s, 0)) {}   // 清掉上面回调攒的叫醒
    CHECK(s2a_aout_wait(&s, 20) == 0, "⑥ 没人叫：超时");
    s2a_aout_wake(&s); s2a_aout_wake(&s); s2a_aout_wake(&s);
    CHECK(s2a_aout_wait(&s, 20) == 1, "⑥ 叫醒三次：醒");
    CHECK(s2a_aout_wait(&s, 20) == 0, "⑥ 三次并成一次：第二次等超时");

    s2a_aout_shared_close(&s);
    CHECK(s.wake == NULL, "拆信号量");

    // ⑨ 长帧计数：199 ms 不记，200 ms 起每帧记一笔
    {
        void s2a_audio_stall_hint(double frame_ms); uint32_t s2a_aout_stall_seq(void);
        uint32_t a = s2a_aout_stall_seq();
        s2a_audio_stall_hint(16.7); s2a_audio_stall_hint(199.9);
        uint32_t b = s2a_aout_stall_seq();
        s2a_audio_stall_hint(200.0); s2a_audio_stall_hint(1551.5);
        uint32_t c = s2a_aout_stall_seq();
        CHECK(b == a && c == a + 2, "⑨ 长帧计数：%u → %u → %u（要 +0、+2）", a, b, c);
    }
    printf("%s t_aout_pull：%d 处不符\n", bad ? "✗" : "✓", bad);
    return bad != 0;
}
