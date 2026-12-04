#include <string.h>
// SPDX-License-Identifier: Apache-2.0
// 用真实回放、上传和拷贝验证无关传输保留清除与重叠区间的顺序。
#define main backend_fixture_main
#define nvn_plat_flag backend_fixture_flag
#include "t_backend_vk.c"
#include "vk_die.h"
#undef nvn_plat_flag
#undef main
#include "rp_exec.h"
#include "rp_res.h"
#include "rp_state.h"
#include "rp_shader.h"
#include "nvn_mtl.h"
#include "nvn_unimpl.h"
#include "nvn_refl.h"
#include <stdalign.h>

#define REQUIRE(expr) do { if (!(expr)) { fprintf(stderr,"failed line %d: %s\n", __LINE__, #expr); s2a_vk_die(1); } } while (0)
static struct rp_prog program;
static alignas(4096) uint8_t memory[256 * 1024];
static pool_t pool;
struct list { alignas(8) uint8_t bytes[8192]; size_t size; };
static struct list commands;
int g_s2a_logfd = 2, s2a_nvn_rast_flip;
static int hide_fold_cap, clear_delay_off;
int nvn_plat_flag(const char *name, int dflt) {
    if (clear_delay_off && !strcmp(name, "nvk_clear_tex_delay")) return 0;
    return backend_fixture_flag(name, dflt);
}
extern uint32_t __real_nvn_gpu_format_caps(uint32_t fmt);
uint32_t __wrap_nvn_gpu_format_caps(uint32_t fmt) {
    const uint32_t caps = __real_nvn_gpu_format_caps(fmt);
    return hide_fold_cap ? caps & ~NVN_GPU_FMT_CLEAR_FOLD : caps;
}
const char *nvn_plat_dir(int which) { (void)which; return NULL; }
int rp_shader_resolve(const struct rp_shader_req *q, const struct rp_prog **out) {
    if (q->prim != NVN_DRAW_PRIMITIVE_TRIANGLES || q->rt_count != 1 || q->rt_format[0] != NVN_FORMAT_RGBA8) return -1;
    *out = &program;
    return 0;
}
void rp_shader_reset(void) {}
int rp_shader_resolve_compute(const struct rp_prog **out) { *out = NULL; return -1; }
int rp_shader_lib_reject(const struct rp_prog *p) { (void)p; return 0; }
uint64_t nvn_ga2ca(uint64_t addr) { return addr; }
int nvn_dpool_base(const void *p, int tex) { (void)p; (void)tex; return 0; }
int nvn_ft_written(const tex_t *t) { (void)t; return 0; }
void nvn_hle_queue_enter(void *q) { (void)q; }
void nvn_hle_piece_begun(void) {}
int nvn_cmd_call_resolve(uint64_t h, uint64_t *to) { *to = h; return 0; }
int nvn_cmd_call_resolve_rec(const void *a, uint32_t size, uint64_t *to) { uint64_t h; (void)size; memcpy(&h, a, 8); return nvn_cmd_call_resolve(h, to); }   // 同上：整条 CALL 记录版（#1783），按句柄交给上面的桩
// Neither arm records counter reports. Reaching a guest counter provider is a fixture failure.
uint64_t s2a_guest_tick(void) { abort(); }
int s2a_guest_tick_from_host_ns(uint64_t host_ns, uint64_t *out) {
    (void)host_ns; (void)out;
    abort();
}
int s2a_nvn_render_cond(void) { abort(); }
static void *record(uint32_t op, size_t payload) {
    size_t n = (sizeof(op_hdr) + payload + 7) & ~(size_t)7;
    REQUIRE(n <= sizeof commands.bytes - commands.size);
    op_hdr *h = (void *)(commands.bytes + commands.size);
    commands.size += n;
    *h = (op_hdr){op, n};
    return h + 1;
}
static tex_t texture(uint64_t serial, size_t offset, uint32_t format, unsigned side) {
    tex_t t = {.magic = MAGIC('T','E','X','T'), .serial = serial, .pool = &pool,
               .off = offset, .mem = memory + offset};
    t.d = (nvn_texdesc){.target = NVN_TEXTURE_TARGET_2D, .format = format,
                         .width = side, .height = side, .depth = 1, .levels = 1};
    nvn_tex_layout(&t.d, &t.L);
    REQUIRE(t.L.size && t.L.size <= sizeof memory - offset);
    return t;
}
static void targets(const tex_t *color, const tex_t *depth) {
    p_set_rt r = {.n = 1, .color = {color}, .depth = depth};
    uint8_t *base = record(OP_SET_RT, set_rt_size(&r));
    p_set_rt_c *header = set_rt_put(base, &r);
    tex_t *snap = (void *)(base + set_rt_snap_off(header));
    const tex_t **ptr = (const tex_t **)(header + 1);
    snap[0] = *color; ptr[0] = &snap[0];
    if (depth) { snap[1] = *depth; ptr[1] = &snap[1]; }
}
static void copy_buffer_texture(uint32_t op, const tex_t *t, uint64_t addr, NVNcopyRegion region) {
    p_copy_b2t *copy = record(op, sizeof *copy);
    *copy = (p_copy_b2t){.tex = t, .src = addr, .r = region};
}

static void copy_texture(const tex_t *src, const tex_t *dst, NVNcopyRegion region) {
    p_copy_t2t *copy = record(OP_COPY_T2T, sizeof *copy);
    *copy = (p_copy_t2t){.src = src, .dst = dst, .sr = region, .dr = region};
}

static uint64_t submit_clear_xfer(queue_t *queue) {
    record(OP_END, 0);
    const uint64_t handle = (uintptr_t)commands.bytes;
    nvn_be_submit(queue, &handle, 1);
    const uint64_t signal = nvn_be_last_fence();
    REQUIRE(signal && nvn_be_wait(signal, 5000000000ull));
    memset(&commands, 0, sizeof commands);
    return signal;
}

static void clear_xfer_scene(const char *directory) {
    enum { WIDTH = 32, N = 12, BYTES = WIDTH * WIDTH * 4 };
    const uint8_t red[] = {255, 0, 0, 255}, green[] = {0, 255, 0, 255}, blue[] = {0, 0, 255, 255};
    const NVNcopyRegion full = {0, 0, 0, WIDTH, WIDTH, 1}, patch = {24, 0, 0, 2, 2, 1};
    const uint64_t upload = (uintptr_t)(memory + 0x39000), download = (uintptr_t)(memory + 0x3a000);
    const uint64_t vertices = (uintptr_t)(memory + 0x3c000);
    for (unsigned i = 0; i < BYTES; i += 4) memcpy((void *)(uintptr_t)(upload + i), blue, 4);
    const float triangle[][4] = {{-1, -1, 0, 1}, {3, -1, 0, 1}, {-1, 3, 0, 1}};
    memcpy((void *)(uintptr_t)vertices, triangle, sizeof triangle);
    program.attr_mask = 1;
    program.color_out_mask = 15;
    program.sh[0] = load_one_shader(directory, "tri3.vert", NVN_GPU_SH_VS, NULL);
    program.sh[1] = load_one_shader(directory, "solid_green.frag", NVN_GPU_SH_FS, NULL);
    REQUIRE(program.sh[0] && program.sh[1]);

    tex_t tex[N + 2];
    for (unsigned i = 0; i < N + 2; i++) {
        tex[i] = texture(100 + i, i * 0x4000, NVN_FORMAT_RGBA8, WIDTH);
        copy_buffer_texture(OP_COPY_B2T, &tex[i], upload, full);
    }
    queue_t queue = {0};
    submit_clear_xfer(&queue);
    for (unsigned i = 0; i < N; i++) {
        p_clear_tex *clear = record(OP_CLEAR_TEX, sizeof *clear);
        *clear = (p_clear_tex){.tex = &tex[i], .r = full, .mask = 15,
                               .value_type = CLEAR_TEX_FLOAT, .c.f = {1, 0, 0, 1}};
    }
    copy_buffer_texture(OP_COPY_B2T, &tex[N], upload, full);
    copy_texture(&tex[N], &tex[N + 1], full);
    copy_texture(&tex[0], &tex[N + 1], full);   // 消费旧清值。
    copy_buffer_texture(OP_COPY_B2T, &tex[1], upload, patch);  // 新写必须盖过旧清值。
    copy_buffer_texture(OP_COPY_T2B, &tex[N + 1], download, full);

    p_bind_vattr *attr = record(OP_BIND_VATTR, sizeof *attr);
    attr->n = 1;
    const va_st position = {.fmt = NVN_FORMAT_RGBA32F, .stream = 0};
    memcpy(attr->st, &position, sizeof position);
    p_bind_vstream *stream = record(OP_BIND_VSTREAM, sizeof *stream);
    stream->n = 1;
    stream->st[0].stride = 16;
    *(p_bind_vbuf_single *)record(OP_BIND_VBUF, sizeof(p_bind_vbuf_single)) =
        (p_bind_vbuf_single){.addr = vertices, .size = sizeof triangle};
    p_viewports *vp = record(OP_VIEWPORTS, sizeof *vp);
    vp->n = 1; vp->v[0][2] = WIDTH; vp->v[0][3] = WIDTH; vp->v[0][5] = 1;
    *(p_scissor *)record(OP_SCISSOR, sizeof(p_scissor)) = (p_scissor){0, 0, WIDTH / 2, WIDTH};
    for (unsigned i = 0; i < N; i++) {
        targets(&tex[i], NULL);
        *(p_draw *)record(OP_DRAW, sizeof(p_draw)) =
            (p_draw){.prim = NVN_DRAW_PRIMITIVE_TRIANGLES, .count = 3, .instances = 1};
    }
    const uint64_t signal = submit_clear_xfer(&queue);
    nvn_gpu_err err = {0};
    nvn_gpu_cmd cmd;
    nvn_gpu_buf rb;
    REQUIRE(OK(nvn_gpu_buf_create(N * BYTES, NVN_GPU_MEM_SHARED, NULL, &rb, &err)));
    REQUIRE(OK(nvn_gpu_cmd_begin(NULL, &cmd, &err)));
    for (unsigned i = 0; i < N; i++) {
        nvn_gpu_tex image = rp_tex_backend_by_serial(tex[i].serial);
        REQUIRE(image);
        nvn_gpu_copy_tex_buf(cmd, image, 0, 0, NULL, rb, i * BYTES, WIDTH * 4, BYTES);
    }
    REQUIRE(OK(nvn_gpu_cmd_commit(cmd, signal + 1, NULL, NULL, &err)));
    REQUIRE(OK(nvn_gpu_fence_wait(signal + 1, S2A_TEST_FENCE_NS, &err)));
    const uint8_t *pixels = nvn_gpu_buf_cpu(rb);
    REQUIRE(pixels);
    unsigned bad = 0;
    for (unsigned i = 0; i < N; i++) {
        for (unsigned p = 0; p < WIDTH * WIDTH; p++) {
            const unsigned x = p % WIDTH, y = p / WIDTH;
            const uint8_t *want = x < WIDTH / 2 ? green :
                i == 1 && x >= 24 && x < 26 && y < 2 ? blue : red;
            bad += memcmp(pixels + i * BYTES + p * 4, want, 4) != 0;
        }
    }
    for (unsigned i = 0; i < BYTES; i += 4)
        bad += memcmp((const void *)(uintptr_t)(download + i), red, 4) != 0;
    struct rp_tex_fold_stats stats = {0};
    const uint64_t *counts = stats.counts;
    rp_tex_fold_stats_take(&stats);
    printf("clear-xfer pixels=%u bad=%u hit=%llu transfer=%llu target=%llu area=%llu format=%llu open_pass_cuts=%llu unimpl=%d\n",
           (N + 1) * WIDTH * WIDTH, bad, (unsigned long long)counts[RP_TF_HIT],
           (unsigned long long)counts[RP_TF_FALL_TRANSFER], (unsigned long long)counts[RP_TF_FALL_TARGET],
           (unsigned long long)counts[RP_TF_FALL_AREA], (unsigned long long)counts[RP_TF_FORMAT_VALUE],
           (unsigned long long)(stats.read_cuts + stats.other_cuts), nvn_unimpl_kinds());
    REQUIRE(!bad && !nvn_unimpl_kinds() && !stats.read_cuts && !stats.other_cuts);
    const int expect_fold = !hide_fold_cap;
    // 两个重叠传输立即兑现。其余待清跨过无关目标，遇到各自的半幅渲染区时整图兑现。
    // 关闭跨遍挂起时，这 10 次在第一次目标不匹配时兑现。
    REQUIRE(!counts[RP_TF_HIT] &&
            counts[RP_TF_FORMAT_VALUE] == (expect_fold ? 0u : N) &&
            counts[RP_TF_FALL_TARGET] == (expect_fold && clear_delay_off ? N - 2u : 0u) &&
            counts[RP_TF_FALL_AREA] == (expect_fold && !clear_delay_off ? N - 2u : 0u) &&
            counts[RP_TF_FALL_TRANSFER] == (expect_fold ? 2u : 0u));
    nvn_gpu_buf_release(rb, NULL, NULL);
}

int main(int argc, char **argv) {
    REQUIRE(argc == 3);
    clear_delay_off = !strcmp(argv[2], "no-delay");
    hide_fold_cap = !strcmp(argv[2], "no-cap");
    REQUIRE(!strcmp(argv[2], "default") || clear_delay_off || hide_fold_cap);
    char why[256];
    REQUIRE(!s2a_vk_device_create(&g_dev, why, sizeof why));
    printf("device: %s\n", g_dev.properties.deviceName);
    nvn_gpu_err err = {0};
    nvn_gpu_open_desc open = {.host_device = &g_dev, .app_label = "replay-clear-transfer"};
    REQUIRE(OK(nvn_gpu_open(&open, &err)));
    pool.mem = memory; pool.size = sizeof memory;
    pool.flags = NVN_MEMORY_POOL_FLAGS_CPU_CACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED;
    nvn_be_pool_add(memory, sizeof memory);
    clear_xfer_scene(argv[1]);
    nvn_be_shutdown_session();
    nvn_gpu_shader_release(program.sh[0]);
    nvn_gpu_shader_release(program.sh[1]);
    REQUIRE(OK(nvn_gpu_close(5000000000ull, &err)));
    REQUIRE(!s2a_vk_device_destroy(&g_dev, 1));
    return 0;
}
