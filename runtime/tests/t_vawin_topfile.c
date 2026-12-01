// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
// t_vawin_topfile：窗口收尾留着尾部（有远端段）、窗口上又盖着整段文件映射时，s2a_vm_top 要走得完（D-PAYE：起局停在「窗口外映射」那行，帧 0、满载一个核）。
//   摆法同 t_vawin_trimfar：窗口 32 GB、有远端段、收到 28 GB；再用一块 32 GB 的稀疏文件 MAP_SHARED 盖住原来整个窗口（文件后备整段模式的样子），
//   这块映射跨过窗口末。期望手写：子进程 10 秒内走完退出 0；没盖文件时也走得完（对照）。
//   反证：窗口那支改回 a = whi → 盖文件那条超时红
#include "../src/native.h"
#include <signal.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
__attribute__((constructor(100))) static void need(void) { setenv("S2A_WIN_NEED_MB", "30720", 1); setenv("S2A_IPHONE_VA", "0", 1); }   // 先于 vawin.c 的构造函数（101）
void s2a_vm_top(const char *);
static int done_in_time(void) {   // 1 = 子进程 10 秒内走完
    pid_t c = fork(); if (c < 0) return 0;
    if (!c) { alarm(10); s2a_vm_top("单测"); _exit(0); }
    int st = 0; waitpid(c, &st, 0); return WIFEXITED(st) && !WEXITSTATUS(st);
}
int main(void) {
    int bad = 0; uint64_t b, n; s2a_window_get(&b, &n);
    if (!s2a_window_ok() || n != (32ull << 30)) { printf("✗ 窗口应占 32 GB，得 ok=%d %llu MB\n", s2a_window_ok(), (unsigned long long)(n >> 20)); return 1; }
    s2a_window_snap_late(0); s2a_window_trim(28ull << 30);
    if (!done_in_time()) { puts("✗ ① 没盖文件：10 秒没走完"); bad++; }
    char t[] = "/tmp/t_vawin_topfile_XXXXXX"; int fd = mkstemp(t); unlink(t);
    if (fd < 0 || ftruncate(fd, 32ll << 30) || mmap((void *)b, 32ull << 30, PROT_NONE, MAP_SHARED | MAP_FIXED, fd, 0) != (void *)b) { puts("✗ 稀疏文件盖窗口失败"); return 1; }
    if (!done_in_time()) { puts("✗ ② 整段文件映射跨过窗口末：10 秒没走完（打转）"); bad++; }
    printf("%s t_vawin_topfile：%d 处不符\n", bad ? "✗" : "✓", bad); return bad != 0;
}
