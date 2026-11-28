// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
// 逐帧 GPU 时间（#48 P8）lavapipe 夹具：真后端（backend_vulkan.c）每段首尾时间戳 → 完成回调 time_kind / gpu_dur_ns →
//   回放层按帧累计（graphics/nvn/replay/rp_gpu_time.h，nvn_be_gpu_ms 的账）。每帧交两段（各清屏 + 画一个全屏三角形），等完再读。
// 模式（argv[2]）：
//   on       设备支持时间戳：每段都报 DURATION 且时长 > 0；每帧读数 > 0、且不超过这一帧从交段到等完的墙钟；没交段的帧 -1
//   no-ts    假的设备能力：图形队列 timestampValidBits 报 0（包 vkGetPhysicalDeviceQueueFamilyProperties）→ 每段 NONE、每帧 -1
//   off      开关 nvk_gpu_time=0：同 no-ts
//   withdraw 负对照：开关关着却按 on 验收，必须报红退出 1
// argv: <shader_dir> <mode> <dq: 0|1>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "nvn_backend.h"
#include "nvn_plat.h"
#include "vk_device.h"
#include "rp_gpu_time.h"

extern void __real_vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice, uint32_t *, VkQueueFamilyProperties *);
static int g_no_ts, g_flag_off, g_dq_on;
void __wrap_vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice phys, uint32_t *n, VkQueueFamilyProperties *props) {
    __real_vkGetPhysicalDeviceQueueFamilyProperties(phys, n, props);
    if (g_no_ts && props) for (uint32_t i = 0; i < *n; i++) props[i].timestampValidBits = 0;
}
int nvn_plat_flag(const char *name, int dflt) {
    if (!name) return dflt;
    if (!strcmp(name, "nvk_gpu_time")) return g_flag_off ? 0 : dflt;
    if (!strcmp(name, "nvk_gputime")) return 0;   // 调试读数关着：走逐帧 GPU 时间自己的两槽池
    if (!strcmp(name, "nvk_dq")) return g_dq_on;
    return dflt;
}
void nvn_plat_log(int level, const char *cls, const char *text) {
    (void)level;
    if (cls && text && strstr(text, "GPU 时间")) printf("[%s] %s\n", cls, text);
}

#define REQUIRE(cond) do { \
    if (!(cond)) { fprintf(stderr, "【红】gpu-time fixture failed line %d: %s\n", __LINE__, #cond); return 1; } \
} while (0)
#define GPU(call) do { \
    nvn_gpu_rc rc_ = (call); \
    if (!nvn_gpu_ok(rc_)) { fprintf(stderr, "【红】gpu failed line %d: rc=%d why=%s\n", __LINE__, rc_.code, err.why); return 1; } \
} while (0)

static int load_spv(const char *path, void **buf, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return 0; }
    *buf = malloc((size_t)sz);
    if (!*buf || fread(*buf, 1, (size_t)sz, f) != (size_t)sz) { free(*buf); fclose(f); return 0; }
    fclose(f);
    *len = (size_t)sz;
    return 1;
}
static uint64_t mono_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

enum { W = 256, H = 256, FRAMES = 4, SEGS = 2 };
struct done_rec { uint32_t status, kind; uint64_t ns; int calls; };
static void on_done(void *user, const nvn_gpu_done *d) {
    struct done_rec *r = user;
    r->status = d->status; r->kind = d->time_kind; r->ns = d->gpu_dur_ns; r->calls++;
}

int main(int argc, char **argv) {
    if (argc != 4) { fprintf(stderr, "usage: %s <shader_dir> <on|no-ts|off|withdraw> <dq>\n", argv[0]); return 2; }
    const char *sdir = argv[1], *mode = argv[2];
    g_dq_on = atoi(argv[3]) != 0;
    const int withdraw = !strcmp(mode, "withdraw");
    if (!strcmp(mode, "no-ts")) g_no_ts = 1;
    else if (!strcmp(mode, "off") || withdraw) g_flag_off = 1;
    else if (strcmp(mode, "on") != 0) return 2;
    const int expect_time = !strcmp(mode, "on") || withdraw;

    char vp[512], fp[512];
    snprintf(vp, sizeof vp, "%s/fullscreen.vert.spv", sdir);
    snprintf(fp, sizeof fp, "%s/solid_green.frag.spv", sdir);
    void *vspv = NULL, *fspv = NULL; size_t vlen = 0, flen = 0;
    REQUIRE(load_spv(vp, &vspv, &vlen) && load_spv(fp, &fspv, &flen));

    struct s2a_vk_device dev = {0};
    char why[256] = "";
    REQUIRE(s2a_vk_device_create(&dev, why, sizeof why) == 0);
    nvn_gpu_open_desc od = {0};
    od.host_device = &dev;
    nvn_gpu_err err = {0};
    GPU(nvn_gpu_open(&od, &err));

    static const nvn_gpu_layout empty_layout = {0};
    nvn_gpu_shader vs = NULL, fs = NULL;
    nvn_gpu_shader_src vsd = {.stage = NVN_GPU_SH_VS, .kind = NVN_GPU_BLOB_SPIRV, .blob = vspv, .bytes = vlen, .entry = "main", .layout = &empty_layout};
    nvn_gpu_shader_src fsd = {.stage = NVN_GPU_SH_FS, .kind = NVN_GPU_BLOB_SPIRV, .blob = fspv, .bytes = flen, .entry = "main", .layout = &empty_layout};
    GPU(nvn_gpu_shader_load(&vsd, &vs, &err));
    GPU(nvn_gpu_shader_load(&fsd, &fs, &err));
    nvn_gpu_pipe_desc pd = {0};
    pd.st[NVN_GPU_SH_VS].sh = vs; pd.st[NVN_GPU_SH_FS].sh = fs;
    pd.prim = NVN_DRAW_PRIMITIVE_TRIANGLES; pd.cfmt[0] = NVN_FORMAT_RGBA8; pd.samples = 1; pd.origin_ll = 1;
    pd.poly.mode = NVN_POLYGON_MODE_FILL; pd.color.logic_op = 3; pd.chmask.mask = 0xFu;
    nvn_gpu_pipe pipe = NULL;
    GPU(nvn_gpu_pipe_get(&pd, NVN_GPU_PIPE_SYNC, &pipe, &err));
    nvn_gpu_tex_desc td = {0};
    td.d.width = W; td.d.height = H; td.d.depth = 1; td.d.levels = 1;
    td.d.target = NVN_TEXTURE_TARGET_2D; td.d.format = NVN_FORMAT_RGBA8; td.usage = NVN_GPU_TEX_RENDER;
    nvn_gpu_tex tex = NULL;
    GPU(nvn_gpu_tex_create(&td, &tex, &err));
    nvn_gpu_view view = NULL;
    GPU(nvn_gpu_view_create(tex, NULL, &view, &err));

    struct done_rec rec[FRAMES][SEGS];
    memset(rec, 0, sizeof rec);
    double ms[FRAMES], wall_ms[FRAMES];
    uint64_t signal = 0;
    for (int f = 0; f < FRAMES; f++) {
        const uint64_t frame = 100 + (uint64_t)f, t0 = mono_ns();
        for (int k = 0; k < SEGS; k++) {
            nvn_gpu_cmd_desc cd = {0};
            nvn_gpu_cmd cmd = NULL;
            GPU(nvn_gpu_cmd_begin(&cd, &cmd, &err));
            nvn_gpu_pass_desc pass = {.ncolor = 1, .color = {{.view = view, .load = NVN_GPU_LOAD_CLEAR, .store = NVN_GPU_STORE_STORE}}, .w = W, .h = H, .layers = 1};
            pass.color[0].clear.f[3] = 1.0f;
            nvn_gpu_pass_begin(cmd, &pass);
            nvn_gpu_set_pipe(cmd, pipe);
            nvn_gpu_dyn dyn = {.nvp = 1, .vp = {{0, 0, (float)W, (float)H, 0.0f, 1.0f}}, .has_sc = 1, .sc = {0, 0, W, H}, .origin_ll = 1};
            nvn_gpu_set_dyn(cmd, &dyn);
            nvn_gpu_draw_args draw = {.prim = NVN_DRAW_PRIMITIVE_TRIANGLES, .count = 3, .instances = 8};
            nvn_gpu_draw(cmd, &draw);
            nvn_gpu_pass_end(cmd);
            GPU(rp_gt_commit(cmd, ++signal, on_done, &rec[f][k], frame, &err));
        }
        GPU(nvn_gpu_fence_wait(signal, 5000000000ull, &err));   // done 先于已完成值发布：等到了，这一帧每段的回调都已调过
        wall_ms[f] = (double)(mono_ns() - t0) / 1e6;
        ms[f] = rp_gt_frame_ms(frame);
    }
    const double none_ms = rp_gt_frame_ms(99);   // 没交段的帧

    nvn_gpu_view_release(view);
    nvn_gpu_tex_release(tex);
    nvn_gpu_shader_release(vs);
    nvn_gpu_shader_release(fs);
    GPU(nvn_gpu_close(5000000000ull, &err));
    s2a_vk_device_destroy(&dev, 1);
    free(vspv); free(fspv);

    int ok = none_ms == -1, timed = 0;
    for (int f = 0; f < FRAMES; f++) {
        for (int k = 0; k < SEGS; k++) {
            const struct done_rec *r = &rec[f][k];
            const int seg_ok = r->calls == 1 && r->status == NVN_GPU_DONE_OK &&
                               (expect_time ? r->kind == NVN_GPU_TIME_DURATION && r->ns > 0 : r->kind == NVN_GPU_TIME_NONE);
            timed += r->kind == NVN_GPU_TIME_DURATION;
            if (!seg_ok) fprintf(stderr, "【红】帧 %d 段 %d：回调 %d 次、状态 %u、时间种类 %u、时长 %llu 纳秒（期望 %s）\n", f, k, r->calls, r->status, r->kind,
                                 (unsigned long long)r->ns, expect_time ? "DURATION 且 > 0" : "NONE");
            ok &= seg_ok;
        }
        const int frame_ok = expect_time ? ms[f] > 0 && ms[f] <= wall_ms[f] : ms[f] == -1;
        if (!frame_ok) fprintf(stderr, "【红】帧 %d 读数 %.4f 毫秒（这一帧墙钟 %.3f 毫秒；期望 %s）\n", f, ms[f], wall_ms[f], expect_time ? "> 0 且不超过墙钟" : "-1");
        ok &= frame_ok;
    }
    printf("gpu-time mode=%s dq=%d timed_segments=%d/%d frame_ms=%.4f,%.4f,%.4f,%.4f none=%.0f %s\n", mode, g_dq_on, timed, FRAMES * SEGS,
           ms[0], ms[1], ms[2], ms[3], none_ms, ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}
