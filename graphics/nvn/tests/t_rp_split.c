// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
// 并行回放切 chunk 规划器宿主单测（rp_split.c 纯逻辑直链，无替身）。
// 红行带名字标记（mutation 负对照按标记判红在哪一项）：RED T2-hazard / T3-minpass / T4-max / T5-boundary / T6-cover / T7-classify / T8-cap。
#include <stdio.h>
#include <string.h>
#include "rp_split.h"
#include "nvn_obj.h"

static int g_checks, g_fail;
static void check(int ok, const char *red, const char *what) {
    g_checks++;
    if (ok) return;
    g_fail++;
    printf("RED %s：%s\n", red, what);
    fflush(stdout);
}

static void put(rp_split_cmd *c, unsigned *n, unsigned op, int top) {
    c[*n].op = (unsigned char)op;
    rp_split_classify(op, &c[*n].pass_close, &c[*n].hazard, &c[*n].defer);
    c[*n].toplevel = (unsigned char)top;
    c[*n].ptr = (uint64_t)(*n * 8u);
    (*n)++;
}
// 每 pass = 4 笔绘制 + 一个关通道命令（SET_RT）；npass 个 pass。
static unsigned mk_stream(rp_split_cmd *c, unsigned npass, int hazard_at_pass) {
    unsigned n = 0;
    for (unsigned p = 0; p < npass; p++) {
        for (int d = 0; d < 4; d++) put(c, &n, OP_DRAW, 1);
        if (hazard_at_pass >= 0 && (unsigned)hazard_at_pass == p) put(c, &n, OP_COPY_T2B, 1);
        put(c, &n, OP_SET_RT, 1);
    }
    put(c, &n, OP_END, 1);
    return n;
}

int main(void) {
    static rp_split_cmd cmds[RP_SPLIT_MAX_CMDS + 2];
    rp_split_plan pl;

    // T1：40 pass、无 hazard、min 8、上限 4 → 拆 4 块、每块 >=8 pass、合计 40（+END 那一个关通道记在第 41 个 pass_close 里：流里 pass_close 总数 = 41）
    unsigned n = mk_stream(cmds, 40, -1);
    unsigned k = rp_split_plan_make(cmds, n, 8, 4, &pl);
    check(k == 4 && pl.n == 4, "T1-chunks", "40 pass 应拆 4 块");
    {
        unsigned sum = 0, okmin = 1;
        for (unsigned i = 0; i < pl.n; i++) { sum += pl.passes[i]; if (pl.passes[i] < 8) okmin = 0; }
        check(okmin, "T1-minpass", "每块 pass 数 >= 下限");
        check(sum == pl.total_passes, "T1-passsum", "各块 pass 合计 = 总数");
    }
    // T2：中途一条回读 → 整条不拆
    n = mk_stream(cmds, 40, 20);
    k = rp_split_plan_make(cmds, n, 8, 4, &pl);
    check(k == 1 && pl.hazard_seen == 1, "T2-hazard", "含回读命令的提交必须不拆");
    // T3：pass 数不够两块下限 → 不拆
    n = mk_stream(cmds, 14, -1);
    k = rp_split_plan_make(cmds, n, 8, 4, &pl);
    check(k == 1, "T3-minpass", "pass 数 < 2*下限 必须不拆");
    // T4：上限 2 → 最多 2 块
    n = mk_stream(cmds, 40, -1);
    k = rp_split_plan_make(cmds, n, 4, 2, &pl);
    check(k == 2, "T4-max", "max_chunks=2 时只拆 2 块");
    // T5：切点必须落在关通道命令之后
    {
        int ok = 1;
        for (unsigned i = 1; i < pl.n; i++) if (!cmds[pl.start[i] - 1].pass_close) ok = 0;
        check(ok, "T5-boundary", "chunk 起点前一条必须是关通道命令");
    }
    // T6：覆盖分区：start 严格递增、首块从 0、末块起点 < n
    {
        int ok = pl.start[0] == 0 && pl.start[pl.n - 1] < n;
        for (unsigned i = 1; i < pl.n; i++) if (pl.start[i] <= pl.start[i - 1]) ok = 0;
        check(ok, "T6-cover", "chunk 起点构成 [0,n) 的有序分区");
    }
    // T7：分类表抽查
    {
        unsigned char pc, hz, df;
        rp_split_classify(OP_SET_RT, &pc, &hz, &df);   check(pc == 1 && hz == 0, "T7-classify", "SET_RT=关通道");
        rp_split_classify(OP_COPY_T2B, &pc, &hz, &df); check(pc == 0 && hz == 1, "T7-classify", "COPY_T2B=hazard");
        rp_split_classify(OP_DRAW, &pc, &hz, &df);     check(pc == 0 && hz == 0, "T7-classify", "DRAW=普通");
        rp_split_classify(OP_END, &pc, &hz, &df);      check(pc == 1 && hz == 0, "T7-classify", "END=关通道");
        rp_split_classify(OP_BARRIER, &pc, &hz, &df);  check(pc == 1 && hz == 0, "T7-classify", "BARRIER=关通道");
        rp_split_classify(OP_WAIT_SYNC, &pc, &hz, &df); check(pc == 0 && hz == 1, "T7-classify", "WAIT_SYNC=hazard");
        rp_split_classify(OP_DISPATCH, &pc, &hz, &df); check(pc == 0 && hz == 0, "T7-classify", "DISPATCH=GPU 写、非 hazard（登记提交末按 chunk 序合并）");
        rp_split_classify(OP_CLEAR_TEX, &pc, &hz, &df); check(pc == 0 && hz == 0, "T7-classify", "CLEAR_TEX=传输类、非 hazard");
        rp_split_classify(OP_CLEAR_COLOR, &pc, &hz, &df); check(pc == 1 && hz == 0, "T7-classify", "CLEAR_COLOR=关通道候选");
        rp_split_classify(OP_FENCE_SYNC, &pc, &hz, &df); check(pc == 0 && hz == 0 && df == 1, "T7-classify", "FENCE_SYNC=延迟位、可拆");
        rp_split_classify(OP_REPORT_COUNTER, &pc, &hz, &df); check(pc == 1 && hz == 0 && df == 1, "T7-classify", "REPORT_COUNTER=延迟位+关通道");
        rp_split_classify(OP_CALL, &pc, &hz, &df); check(pc == 0 && hz == 0 && df == 0, "T7-classify", "CALL=递归扁平化、非 hazard");
        rp_split_classify(OP_JUMP, &pc, &hz, &df); check(pc == 0 && hz == 0 && df == 0, "T7-classify", "JUMP=跳转链、非 hazard");
    }
    // T9：K 由 pass 下限算（P=20、min 8 → K=2），不是 max_chunks
    n = mk_stream(cmds, 19, -1);
    k = rp_split_plan_make(cmds, n, 8, 4, &pl);
    check(k == 2 && pl.passes[0] >= 8 && pl.passes[1] >= 8, "T9-kcalc", "K 应按 pass 下限算成 2 块");
    // T10：切点不落在嵌套列表内部（嵌套的关通道只计数不作切点）
    {
        rp_split_cmd nc[16];
        unsigned m = 0;
        put(nc, &m, OP_DRAW, 1); put(nc, &m, OP_SET_RT, 1);          // 顶层 pass1
        put(nc, &m, OP_CALL, 1);                                      // 顶层调用（自身不关通道）
        put(nc, &m, OP_DRAW, 0); put(nc, &m, OP_SET_RT, 0);           // 嵌套 pass2（不可切）
        put(nc, &m, OP_DRAW, 0); put(nc, &m, OP_SET_RT, 0);           // 嵌套 pass3（不可切）
        put(nc, &m, OP_DRAW, 1); put(nc, &m, OP_SET_RT, 1);           // 顶层 pass4
        put(nc, &m, OP_END, 1);
        rp_split_plan q;
        unsigned kk = rp_split_plan_make(nc, m, 1, 2, &q);
        check(kk == 2 && q.start[1] == 9 && q.passes[0] == 4 && q.passes[1] == 1, "T10-nested", "切点必须跳过嵌套关通道、落在顶层 pass 边界（下标 9）");
    }
    // T8：命令数超上限 → 不拆且记 capped
    {
        static rp_split_cmd big[RP_SPLIT_MAX_CMDS + 2];
        for (unsigned i = 0; i < RP_SPLIT_MAX_CMDS + 2; i++) { big[i].op = OP_DRAW; rp_split_classify(big[i].op, &big[i].pass_close, &big[i].hazard, &big[i].defer); }
        k = rp_split_plan_make(big, RP_SPLIT_MAX_CMDS + 2, 8, 4, &pl);
        check(k == 1 && pl.capped == 1, "T8-cap", "超命令上限必须不拆并记 capped");
    }
    printf("t_rp_split：%d 项检查，%d 项红\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
