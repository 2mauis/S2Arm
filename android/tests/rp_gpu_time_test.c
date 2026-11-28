// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
// 回放层逐帧 GPU 时间（graphics/nvn/replay/rp_gpu_time.h，nvn_be_gpu_ms 的账；#48 P8）宿主单测：假后端只把交来的段排队，
//   用例自己按顺序调完成回调（给定状态 / 时长），看每帧的读数。期望手算：
//   ① 没交过段的帧：-1
//   ② 第 10 帧两段：都没完成 -1；第一段完成（3 ms）后仍 -1（还有段在途）；第二段完成（2 ms）后 5.0；原回调各调一次、user 原样
//   ③ 第 11 帧一段 4 ms、一段没给时长（设备不支持时间戳）：-1，不拿 4 ms 的部分和冒充读数
//   ④ 第 12 帧一段失败（带了时长也不算）：-1
//   ⑤ 第 13 帧只有空段（时长 0）：0.0，是读数
//   ⑥ 帧环转回同一格：第 30 帧的段还在途时第 286 帧（30 + 256）开交，之后第 30 帧那段才完成（7 ms）：
//      第 30 帧已作废（-1），第 286 帧只算自己的段（2 ms → 2.0），不混进 7 ms
//   ⑦ 在途段超过标签环（4096）：多出来的那段照常交、原回调与 user 原样直达后端；它那一帧（第 41 帧）没有读数（-1）；前面那批完成后标签回收，第 42 帧照常有读数
// 反证（rp_gpu_time_test.sh 的变异）：去掉「有段没给时长」那道判断 → ③ 红；去掉「还有段在途」→ ② 红；没有读数改回报 0（修前 rp_entry.c）→ ① 红；
//   完成时不核帧号 → ⑥ 红
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rp_gpu_time.h"

static int n, bad;
#define CHECK(c, ...) do { n++; if (!(c)) { bad++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

// 假后端：交来的段排队，用例按下标完成
enum { QN = 8192 };
static struct { nvn_gpu_done_fn fn; void *user; uint64_t signal; } g_q[QN];
static int g_nq;
nvn_gpu_rc nvn_gpu_cmd_commit(nvn_gpu_cmd c, uint64_t signal, nvn_gpu_done_fn done, void *user, nvn_gpu_err *err) {
    (void)c; (void)err;
    if (g_nq < QN) { g_q[g_nq].fn = done; g_q[g_nq].user = user; g_q[g_nq].signal = signal; g_nq++; }
    return (nvn_gpu_rc){NVN_GPU_OK};
}
static void fire(int i, uint32_t status, uint32_t kind, uint64_t ns) {
    nvn_gpu_done d; memset(&d, 0, sizeof d);
    d.signal = g_q[i].signal; d.status = status; d.time_kind = kind; d.gpu_dur_ns = ns;
    g_q[i].fn(g_q[i].user, &d);
}
// 交段处的原回调：记被调了几次、拿到的 user
static int g_calls[QN]; static void *g_last_user;
static void user_done(void *user, const nvn_gpu_done *d) { (void)d; int k = (int)(intptr_t)user; if (k >= 0 && k < QN) g_calls[k]++; g_last_user = user; }
static uint64_t g_sig;
static int commit(uint64_t frame, int user) {   // 返回这一段在假后端队列里的下标
    rp_gt_commit(NULL, ++g_sig, user_done, (void *)(intptr_t)user, frame, NULL);
    return g_nq - 1;
}
#define MS(f) rp_gt_frame_ms(f)

int main(void) {
    CHECK(MS(5) == -1, "① 没交过段的第 5 帧 %.3f，期望 -1", MS(5));

    int a = commit(10, 1), b = commit(10, 2);
    CHECK(MS(10) == -1, "② 两段都在途 %.3f，期望 -1", MS(10));
    fire(a, NVN_GPU_DONE_OK, NVN_GPU_TIME_DURATION, 3000000);
    CHECK(MS(10) == -1, "② 还有一段在途 %.3f，期望 -1", MS(10));
    fire(b, NVN_GPU_DONE_OK, NVN_GPU_TIME_DURATION, 2000000);
    CHECK(MS(10) == 5.0, "② 两段都完成 %.3f，期望 5.000", MS(10));
    CHECK(g_calls[1] == 1 && g_calls[2] == 1 && g_last_user == (void *)(intptr_t)2, "② 原回调各一次、user 原样：%d %d", g_calls[1], g_calls[2]);

    int c = commit(11, 3), d = commit(11, 4);
    fire(c, NVN_GPU_DONE_OK, NVN_GPU_TIME_DURATION, 4000000);
    fire(d, NVN_GPU_DONE_OK, NVN_GPU_TIME_NONE, 0);
    CHECK(MS(11) == -1, "③ 有一段没给时长 %.3f，期望 -1（不拿部分和）", MS(11));

    int e = commit(12, 5);
    fire(e, NVN_GPU_DONE_FAILED, NVN_GPU_TIME_DURATION, 1000000);
    CHECK(MS(12) == -1, "④ 段失败 %.3f，期望 -1", MS(12));
    CHECK(g_calls[5] == 1, "④ 失败段的原回调也调一次：%d", g_calls[5]);

    int f = commit(13, 6);
    fire(f, NVN_GPU_DONE_OK, NVN_GPU_TIME_DURATION, 0);
    CHECK(MS(13) == 0.0, "⑤ 只有空段 %.3f，期望 0.000", MS(13));

    int old = commit(30, 7), cur = commit(30 + RP_GT_FRAMES, 8);
    CHECK(MS(30) == -1, "⑥ 第 30 帧的格已改归第 %d 帧：%.3f，期望 -1", 30 + RP_GT_FRAMES, MS(30));
    fire(old, NVN_GPU_DONE_OK, NVN_GPU_TIME_DURATION, 7000000);
    CHECK(MS(30 + RP_GT_FRAMES) == -1, "⑥ 第 286 帧自己的段还在途 %.3f，期望 -1", MS(30 + RP_GT_FRAMES));
    fire(cur, NVN_GPU_DONE_OK, NVN_GPU_TIME_DURATION, 2000000);
    CHECK(MS(30 + RP_GT_FRAMES) == 2.0, "⑥ 第 286 帧 %.3f，期望 2.000（不混进第 30 帧的 7 ms）", MS(30 + RP_GT_FRAMES));

    int first = g_nq;
    for (int i = 0; i < RP_GT_TAGS; i++) commit(40, 100);
    int over = commit(41, 9);
    CHECK(g_q[over].fn == user_done && g_q[over].user == (void *)(intptr_t)9, "⑦ 标签用完：这一段的原回调与 user 原样交给后端");
    for (int i = first; i < over; i++) fire(i, NVN_GPU_DONE_OK, NVN_GPU_TIME_DURATION, 1000);
    fire(over, NVN_GPU_DONE_OK, NVN_GPU_TIME_DURATION, 1000000);
    CHECK(g_calls[9] == 1, "⑦ 原回调照常调一次：%d", g_calls[9]);
    CHECK(MS(41) == -1, "⑦ 没记上时间的那一帧 %.3f，期望 -1", MS(41));
    CHECK(MS(40) > 4.095 && MS(40) < 4.097, "⑦ 第 40 帧 4096 段各 1 微秒 %.3f，期望 4.096", MS(40));
    int g = commit(42, 10);
    fire(g, NVN_GPU_DONE_OK, NVN_GPU_TIME_DURATION, 1500000);
    CHECK(MS(42) == 1.5, "⑦ 标签回收后第 42 帧 %.3f，期望 1.500", MS(42));

    printf("%s rp_gpu_time：%d 项，%d 项没过\n", bad ? "FAIL" : "PASS", n, bad);
    return bad != 0;
}
