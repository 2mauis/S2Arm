// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
#pragma once
// 并行回放的切 chunk 规划器（纯逻辑）：把一次提交（submit）的命令流按「通道关闭」边界切成若干 chunk，
// 供后续轮次把各 chunk 录进各自的主命令缓冲并行回放；含 hazard 命令（回读 / 同步对象 / 嵌套列表 /
// 计算写回等 CPU 侧顺序语义）的提交整条不拆。只认命令号与两个分类位，不碰回放状态与平台件，
// 宿主单测直接链（graphics/nvn/tests/t_rp_split.c）。
// 分类语义与回放执行同源：pass_close 取「该命令后当前开着的通道保证已关」的命令集（换目标 / 中途整屏清除 /
// 屏障 / 收尾），与 rp_pass.c 的通道结束原因对照；多记的候选点只是多一个切点，通道开闭状态随 chunk 起点快照带走。
#include <stdint.h>

enum { RP_SPLIT_MAX_CHUNKS = 4, RP_SPLIT_MAX_CMDS = 8192, RP_SPLIT_MIN_PASSES = 8 };

typedef struct rp_split_cmd {
    unsigned char op;          // OP_* 命令号（nvn_obj.h）
    unsigned char pass_close;  // 1 = 该命令后当前通道保证已关（切点候选：切在该命令之后）
    unsigned char hazard;      // 1 = CPU 侧顺序语义命令，整条提交不拆
    unsigned char defer;       // 1 = 可拆，但该命令的 CPU 侧效果要推迟到提交末由主线程按序补做（段栅栏发布 / 计数器回写表）
    unsigned char toplevel;    // 1 = 顶层命令流的命令（切点只许落在这里；OP_CALL 递归进来的记 0）
    uint64_t ptr;              // 顶层命令的地址（chunk 执行区间用：执行器沿 JUMP 链走到该地址即 chunk 边界；嵌套项无意义）
} rp_split_cmd;

typedef struct rp_split_plan {
    unsigned n;                           // chunk 数；1 = 串行（不拆）
    unsigned start[RP_SPLIT_MAX_CHUNKS];  // 各 chunk 起始命令下标，start[0] 恒 0
    unsigned passes[RP_SPLIT_MAX_CHUNKS]; // 各 chunk 内 pass_close 个数
    unsigned total_passes;                // 全提交 pass_close 总数
    unsigned hazard_seen;                 // 扫描见过 hazard（n=1 的原因之一）
    unsigned capped;                      // 命令数超 RP_SPLIT_MAX_CMDS（n=1 的原因之一）
} rp_split_plan;

// 分类：命令号 → pass_close / hazard 两位。表与回放语义同源，改 OP 语义要同改这里与单测。
void rp_split_classify(unsigned op, unsigned char *pass_close, unsigned char *hazard, unsigned char *defer);

// 规划：cmds[0..n) 一次提交的分类序列；min_passes = 每 chunk 通道数下限；max_chunks = chunk 数上限（<= RP_SPLIT_MAX_CHUNKS）。
// 返回 chunk 数并填 *out；不拆时 n=1、start[0]=0、passes[0]=total_passes。贪心：按通道数均分、只在 pass_close 后切。
unsigned rp_split_plan_make(const rp_split_cmd *cmds, unsigned n, unsigned min_passes, unsigned max_chunks, rp_split_plan *out);
