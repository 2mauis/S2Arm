// 托管堆锁页单测（runtime/src/gclock.c，11-29 爆音根因）。用一块自己保留的区间仿 GC：开局整块不可访问，提交 = mprotect 成可读写，归还 = mmap 覆盖成不可访问。期望按规则手写：
//   ① 只锁可读写的段，不可访问的不锁（不替 GC 提交内存）；② 已锁的再走一遍不重复锁、读数不变；③ 归还（mmap 覆盖）后锁自动没了、读数跟着降；
//   ④ 到上限的段跳过不锁、记进「没锁」；⑤ 区间外的可读写映射不碰；⑥ GC 的 reset（MADV_FREE）对锁住的页：仍常驻、仍锁
#include <mach/mach.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

typedef struct s2a_gclock { uint64_t lo, hi, cap, locked, skipped; int fails, err; } s2a_gclock;
uint64_t s2a_gclock_pass(s2a_gclock *g);

static int bad;
#define CHECK(c, ...) do { if (!(c)) { printf("✗ "); printf(__VA_ARGS__); printf("\n"); bad++; } } while (0)
#define MB (1ull << 20)

static unsigned wired(void *p) {   // 这一页所在映射的锁计数
    vm_address_t a = (vm_address_t)p; vm_size_t sz = 0; natural_t depth = 0; vm_region_submap_info_data_64_t info; mach_msg_type_number_t cnt = VM_REGION_SUBMAP_INFO_COUNT_64;
    if (vm_region_recurse_64(mach_task_self(), &a, &sz, &depth, (vm_region_recurse_info_t)&info, &cnt) != KERN_SUCCESS || a > (vm_address_t)p) return 0;
    return info.user_wired_count;
}

int main(void) {
    uint8_t *outside = mmap(NULL, 4 * MB, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    uint8_t *base = mmap(NULL, 64 * MB, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0);
    CHECK(base != MAP_FAILED && outside != MAP_FAILED, "保留区间");
    mprotect(base + 4 * MB, 8 * MB, PROT_READ | PROT_WRITE);    // 提交两段：[4,12) 与 [20,22)
    mprotect(base + 20 * MB, 2 * MB, PROT_READ | PROT_WRITE);
    base[4 * MB] = 1; base[20 * MB] = 1;

    s2a_gclock g = {(uint64_t)base, (uint64_t)base + 64 * MB, 1024 * MB, 0, 0, 0, 0};
    uint64_t got = s2a_gclock_pass(&g);
    CHECK(got == 10 * MB && g.fails == 0, "① 锁可读写的 10 MB：得 %llu MB、失败 %d", (unsigned long long)(got / MB), g.fails);
    CHECK(wired(base + 4 * MB) > 0 && wired(base + 21 * MB) > 0, "① 两段都锁上");
    CHECK(wired(base + 30 * MB) == 0, "① 不可访问的不锁");
    CHECK(wired(outside) == 0, "⑤ 区间外不碰");

    got = s2a_gclock_pass(&g);
    CHECK(got == 10 * MB && wired(base + 4 * MB) == 1, "② 再走一遍：%llu MB、锁计数 %u（不重复锁）", (unsigned long long)(got / MB), wired(base + 4 * MB));

    mmap(base + 4 * MB, 8 * MB, PROT_NONE, MAP_FIXED | MAP_ANON | MAP_PRIVATE, -1, 0);   // GC 归还的做法
    got = s2a_gclock_pass(&g);
    CHECK(got == 2 * MB && wired(base + 4 * MB) == 0, "③ 归还后：%llu MB", (unsigned long long)(got / MB));

    mprotect(base + 40 * MB, 6 * MB, PROT_READ | PROT_WRITE);
    g.cap = 4 * MB;
    got = s2a_gclock_pass(&g);
    CHECK(got == 2 * MB && g.skipped == 6 * MB && wired(base + 40 * MB) == 0, "④ 上限 4 MB：已锁 %llu MB、没锁 %llu MB", (unsigned long long)(got / MB), (unsigned long long)(g.skipped / MB));

    // ⑥ GC 的 reset（madvise MADV_FREE）对锁住的页：调用成功，但页仍常驻、仍锁（不还给系统；要等 decommit 解锁）
    {
        size_t n = 4 * MB; uint8_t *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        memset(p, 1, n); mlock(p, n);
        int rc = madvise(p, n, MADV_FREE);
        char v[512]; int res = 0; mincore(p, n, v); for (size_t k = 0; k < n / 16384; k++) res += (v[k] & MINCORE_INCORE) != 0;
        CHECK(rc == 0 && wired(p) > 0 && res == (int)(n / 16384), "⑥ reset 后：rc %d、锁计数 %u、常驻 %d / %d 页", rc, wired(p), res, (int)(n / 16384));
        munmap(p, n);
    }

    printf("%s t_gclock：%d 处不符\n", bad ? "✗" : "✓", bad);
    return bad != 0;
}
