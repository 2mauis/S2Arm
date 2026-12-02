// SPDX-License-Identifier: Apache-2.0
// 不链接 rp_pass.c 的图形夹具使用同语义的游戏屏障账；合并后取走清零，不伪造已发屏障。
#pragma once
#include "rp_exec.h"
static uint32_t fixture_pending_barriers;
void rp_pass_barrier(uint32_t bits) { fixture_pending_barriers |= bits; }
// 前光栅写同址的通道账（rp_pass.c rp_pass_sb_hit）：这些夹具不测它，一律「不相交、不拆」
int rp_pass_sb_hit(uint64_t lo, uint64_t hi) { (void)lo; (void)hi; return 0; } void rp_pass_sb_note(uint64_t lo, uint64_t hi) { (void)lo; (void)hi; } int rp_pass_has_draws(void) { return 0; } void rp_pass_order_split(nvn_gpu_cmd c) { (void)c; }
uint32_t rp_pass_take_barrier(void) {
    uint32_t bits = fixture_pending_barriers; fixture_pending_barriers = 0; return bits;
}
