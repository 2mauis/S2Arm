// 托管堆锁进物理内存（11-29 爆音根因，Mac）：整机内存吃紧时 macOS 先把久没碰的页压缩 / 换出，托管堆的老一代（gen2 / 大对象堆）正是这种页。
//   压缩式回收要把存活对象全走一遍，页得一页页从压缩区 / 盘读回来，回收停顿就从几 ms 拉到几十上百 ms：一款动作游戏 Mac 局 gen2 压缩 331.78 ms，
//   同段全进程缺页 3578 次、读盘换入 97 次；gen1 60.44 ms 同段缺页 2323、读盘 99（正常一拍缺页 0–60）。那一局进程有 7.3 GB 在压缩区 / 盘上。
//   GC 停顿期间声音渲染、游戏的服务调用全停，停多久就卡多久。
// 做法：托管堆整个保留区间 [g_lowest_address, g_highest_address)（NativeAOT 写屏障用的两个全局；本宿主带 GC 硬上限，开局一次保留、之后不变）
//   里，GC 已提交（可读写）的段每秒 mlock 一遍（已锁的跳过，按 vm_region 的 user_wired_count 看）。托管堆已提交一般 50–150 MB，
//   锁住的页不进压缩区，回收时不再缺页读盘。GC 归还内存（decommit：mmap 覆盖成不可访问）时锁自动解除，下次提交的新段下一秒再锁。
//   GC 对已提交但空闲的页做 reset（本运行时 VirtualReset = madvise(MADV_FREE)）：锁住的页 reset 后不会还给系统（实测仍常驻、仍锁，
//   t_gclock ⑥），要等 decommit；所以锁住的常驻 ≤ 已提交，上限 1024 MB。
//   上限 1024 MB（只锁到这么多）。锁失败（系统锁页上限等）照常玩、只打一行，不拦。
//   只在 Mac：iPhone 的锁页算进 jetsam 额度，那边不锁。
#include "native.h"
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && TARGET_OS_OSX
#include <errno.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define S2A_GC_LOCK_CAP_MB 1024   // 锁页上限：托管堆已提交一般 50–150 MB，留足余量

typedef struct s2a_gclock {
    uint64_t lo, hi, cap;   // 区间、锁的上限（字节）
    uint64_t locked;        // 这一遍结束时区间里已锁的可读写字节
    uint64_t skipped;       // 这一遍因为到上限没锁的字节
    int fails, err;         // 这一遍 mlock 失败次数、最后一次 errno
} s2a_gclock;

// 走一遍 [lo, hi)：可读写、还没锁的段 mlock（到上限为止）。返回已锁字节（单测直接调）
uint64_t s2a_gclock_pass(s2a_gclock *g) {
    g->locked = g->skipped = 0; g->fails = 0;
    vm_address_t a = (vm_address_t)g->lo;
    while (a < g->hi) {
        vm_size_t sz = 0; natural_t depth = 0; vm_region_submap_info_data_64_t info; mach_msg_type_number_t cnt = VM_REGION_SUBMAP_INFO_COUNT_64;
        vm_address_t r = a;
        if (vm_region_recurse_64(mach_task_self(), &r, &sz, &depth, (vm_region_recurse_info_t)&info, &cnt) != KERN_SUCCESS || r >= g->hi) break;
        uint64_t b = r < g->lo ? g->lo : r, e = r + sz > g->hi ? g->hi : r + sz;
        if ((info.protection & (VM_PROT_READ | VM_PROT_WRITE)) == (VM_PROT_READ | VM_PROT_WRITE) && e > b) {
            if (info.user_wired_count > 0) g->locked += e - b;
            else if (g->locked + (e - b) > g->cap) g->skipped += e - b;
            else if (mlock((void *)b, (size_t)(e - b)) == 0) g->locked += e - b;
            else { g->fails++; g->err = errno; }
        }
        a = (vm_address_t)(r + sz);
    }
    return g->locked;
}

#ifndef S2A_UNIT_TEST
// NativeAOT 运行时的全局（libRuntime.*GC.a 里的全局数据符号；宿主静态链进来）。替身宿主 / 只链原生层的测试里没有，弱引用读到空就不锁
// 弱链接[host,nvntest,autoplay,lab,touchtest,myhost]：g_lowest_address（NativeAOT 运行时的托管堆下界；链接行按这行放行未定义，runtime/build.mk 自动收）
// 弱链接[host,nvntest,autoplay,lab,touchtest,myhost]：g_highest_address（NativeAOT 运行时的托管堆上界；同上）
extern uint8_t *g_lowest_address __attribute__((weak_import));
extern uint8_t *g_highest_address __attribute__((weak_import));

static void *gclock_thread(void *arg) {
    s2a_thread_name("s2a-gc-lock");
    s2a_gclock g = *(s2a_gclock *)arg; free(arg);
    uint64_t shown = 0; int shown_err = 0, first = 1, pass = 0;
    for (;;) {
        uint8_t *lo = __atomic_load_n(&g_lowest_address, __ATOMIC_ACQUIRE), *hi = __atomic_load_n(&g_highest_address, __ATOMIC_ACQUIRE);
        if (lo && hi > lo) {
            g.lo = (uint64_t)lo; g.hi = (uint64_t)hi;
            s2a_gclock_pass(&g);
            uint64_t d = g.locked > shown ? g.locked - shown : shown - g.locked;
            // 每 30 秒一行（与 [S2A 内存] 的「已提交」同节拍，好对齐成两条曲线），中间变化 ≥ 64 MB 或锁失败也打
            if (first || ++pass % 30 == 0 || d >= (64ull << 20) || (g.fails && g.err != shown_err)) {
                LOG("托管堆锁页：区间 %#llx +%llu MB，已锁 %llu MB%s%s%s", (unsigned long long)g.lo, (unsigned long long)((g.hi - g.lo) >> 20), (unsigned long long)(g.locked >> 20),
                    g.skipped ? "（到上限，其余没锁）" : "", g.fails ? "；【黄】有段锁不上：" : "", g.fails ? strerror(g.err) : "");
                shown = g.locked; shown_err = g.fails ? g.err : shown_err; first = 0;
            }
        }
        sleep(1);
    }
    return NULL;
}

// 起局时 C# 运行时初始化之后调一次（host_main.c，GC 已保留好区间）
void s2a_gc_lock_start(void) {
    if (!&g_lowest_address || !&g_highest_address) { LOG("托管堆锁页：不锁（运行时没给托管堆区间）"); return; }
    s2a_gclock *g = calloc(1, sizeof *g); if (!g) return;
    g->cap = (uint64_t)S2A_GC_LOCK_CAP_MB << 20;
    pthread_t t; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &at, gclock_thread, g) != 0) { free(g); LOG("【黄】托管堆锁页：起不了线程，不锁"); }
    pthread_attr_destroy(&at);
}
#endif
#else
void s2a_gc_lock_start(void) {}
#endif
