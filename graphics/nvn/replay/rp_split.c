// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
// 并行回放切 chunk 规划器：见 rp_split.h。纯逻辑、无平台依赖，宿主单测 t_rp_split.c 直链。
#include "rp_split.h"
#include "nvn_obj.h"

void rp_split_classify(unsigned op, unsigned char *pass_close, unsigned char *hazard, unsigned char *defer) {
    unsigned char pc = 0, hz = 0, df = 0;
    switch (op) {
    // 通道关闭候选点（与 rp_pass.c 的通道结束原因对照：换目标 / 中途整屏清除 / 屏障 / 收尾）。
    // 中途清除若并没真关通道，这里只是多给一个切点：通道开闭状态随 chunk 起点快照带走，语义不变。
    case OP_SET_RT: case OP_CLEAR_COLOR: case OP_CLEAR_DS: case OP_BARRIER: case OP_END:
        pc = 1;
        break;
    // CPU 侧顺序语义才是不拆的理由：回读（CPU 读 GPU 结果）、同步对象发布时间、嵌套命令列表（扁平化序）、
    // 条件渲染状态——任一出现整条提交不拆。计算派发 / 清贴图的 GPU 写登记按 chunk 序在提交末合并（后续轮），
    // 提交内 GPU 顺序由同队列顺序提交保证，不构成 hazard。
    case OP_COPY_T2B: case OP_RESET_COUNTER:
    case OP_WAIT_SYNC: case OP_SIGNAL_EVENT:
    case OP_RENDER_COND:
        hz = 1;
        break;
    // OP_CALL 不是 hazard：预扫递归扁平化数通道，切点只落顶层；执行器在 chunk 区间内照旧递归执行被调列表。
    // OP_JUMP 不是 hazard：命令流是跳转链块（游戏环不连续），预扫与执行器同样沿链走，块内顺序即流顺序。
    // 段栅栏发布：串行回放在走到处发布，平行录制时推迟到提交末（vkQueueSubmit 前）由主线程按序补发；
    // 消费方（游戏线程等栅栏）只会在提交返回后才看到新值，比串行时机更晚，方向安全。
    // 计数器报告：CPU 可见效果本就在提交末回写段按序做（post_report 的回写表），walk 时只发时间戳查询命令
    // 与关通道——两者都是 chunk 局部 / 通道边界语义，故同为延迟位而非 hazard。
    case OP_FENCE_SYNC: case OP_REPORT_COUNTER:
        df = 1;
        pc = (op == OP_REPORT_COUNTER);
        break;
    default:
        break;
    }
    *pass_close = pc;
    *hazard = hz;
    *defer = df;
}

unsigned rp_split_plan_make(const rp_split_cmd *cmds, unsigned n, unsigned min_passes, unsigned max_chunks, rp_split_plan *out) {
    out->n = 1;
    out->start[0] = 0;
    out->passes[0] = 0;
    out->total_passes = 0;
    out->hazard_seen = 0;
    out->capped = 0;
    if (!cmds || !out || n == 0) return 1;
    if (n > RP_SPLIT_MAX_CMDS) { out->capped = 1; return 1; }
    unsigned P = 0, H = 0;
    for (unsigned i = 0; i < n; i++) {
        P += cmds[i].pass_close ? 1u : 0u;
        H |= cmds[i].hazard ? 1u : 0u;
    }
    out->total_passes = P;
    out->hazard_seen = H;
    out->passes[0] = P;
    if (max_chunks > RP_SPLIT_MAX_CHUNKS) max_chunks = RP_SPLIT_MAX_CHUNKS;
    if (H || min_passes == 0 || max_chunks < 2 || P < 2 * min_passes) return 1;
    unsigned K = P / min_passes;
    if (K > max_chunks) K = max_chunks;
    const unsigned target = P / K;
    unsigned c = 0, cum = 0, cur = 0;
    out->passes[0] = 0;
    for (unsigned i = 0; i < n; i++) {
        if (!cmds[i].pass_close) continue;
        cum++;
        cur++;
        out->passes[c]++;
        // 切点：只许落在顶层命令的通道关闭后（嵌套列表内部不切），本块已攒够均分目标、且剩下的通道还够后面每 chunk 的下限。
        if (!cmds[i].toplevel) continue;
        if (c + 1 < K && cur >= target && (P - cum) >= (K - c - 1) * min_passes) {
            c++;
            out->start[c] = i + 1;
            out->passes[c] = 0;
            cur = 0;
        }
    }
    out->n = c + 1;
    return out->n;
}
