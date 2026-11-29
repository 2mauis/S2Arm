// Mac 手柄震动（macos/front_mac.m）：① 游戏振幅 → 播放强度的换算 s2a_hp_feel（ios/haptic_retry.h）；② 循环播放器建不了时退到普通播放器的接线。
// 现场（11-10 M1 Max / macOS 27.0.1 / DualSense / 程序号 0400486024DEC000）：createAdvancedPlayerWithPattern 报 NSCocoaErrorDomain 4097，连续 3 次后本局停用；
//   同一只手柄新引擎上 createPlayerWithPattern 能建能播。游戏振幅每秒 0.002–0.191，按原值播放没感觉。
// 期望值不跑被测实现即可算：公式 1.25·sqrt(a)·(3 − 2·a^0.15) 封顶 1，下面的数是手算 / Python 算的。
//   下限（11-29）：≤ S2A_HP_FLOOR 0.02 当 0、到 2 倍下限线性接回原曲线——一款平台动作游戏走动时一直给 0.001–0.02，原先抬成 0.10–0.33，一走就震。
// 用法：t_mac_rumble <front_mac.m 路径>
#include "haptic_retry.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int checks, failures;
static void check(int ok, const char *what) { checks++; if (!ok) { failures++; fprintf(stderr, "✗ %s\n", what); } }
static int count_in(const char *text, const char *needle) { int n = 0; for (const char *p = text; (p = strstr(p, needle)); p += strlen(needle)) n++; return n; }
static int after(const char *text, const char *key, const char *needle) { const char *p = strstr(text, key); return p && strstr(p, needle); }
static int near(float got, float want) { return fabsf(got - want) < 0.005f; }

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "用法：t_mac_rumble <front_mac.m 路径>\n"); return 2; }
    FILE *file = fopen(argv[1], "rb");
    if (!file) { perror(argv[1]); return 2; }
    static char source[1 << 20];
    size_t size = fread(source, 1, sizeof source - 1, file);
    fclose(file);
    source[size] = 0;

    // ---- 换算 ----
    check(s2a_hp_feel(0) == 0 && s2a_hp_feel(-1) == 0 && s2a_hp_feel(NAN) == 0, "0 / 负数 / NaN → 0（不震）");
    check(near(s2a_hp_feel(0.064f), 0.530f), "现场常见振幅 0.064 → 0.53（按原值 0.064 没感觉）");
    check(near(s2a_hp_feel(0.191f), 0.785f), "现场最大振幅 0.191 → 0.79");
    check(s2a_hp_feel(0.0012f) == 0 && s2a_hp_feel(0.0049f) == 0 && s2a_hp_feel(0.0199f) == 0 && s2a_hp_feel(0.002f) == 0, "下限以下不播：走动时的 0.0012 / 0.0049 / 0.0199（11-29：原先抬成 0.10–0.33，一走就震）、衰减尾 0.002");
    check(s2a_hp_feel(S2A_HP_FLOOR) == 0, "下限处 0（不是硬台阶）");
    check(near(s2a_hp_feel(0.03f), 0.197f), "下限到 2 倍下限之间线性接回：0.03 → 0.20");
    check(near(s2a_hp_feel(2 * S2A_HP_FLOOR), 0.441f) && near(s2a_hp_feel(0.05f), 0.482f), "2 倍下限起等于原曲线：0.04 → 0.44、0.05 → 0.48");
    float worst = 0; for (int i = -10; i < 2000; i++) { float a = S2A_HP_FLOOR + i * (S2A_HP_FLOOR / 2000); worst = fmaxf(worst, fabsf(s2a_hp_feel(a + S2A_HP_FLOOR / 2000) - s2a_hp_feel(a))); }
    check(worst < 0.002f, "下限前后到 2 倍下限之间连续（步长 0.00001 相邻采样差 < 0.002，没有台阶）");
    check(s2a_hp_feel(0.5f) == 1 && s2a_hp_feel(1) == 1 && s2a_hp_feel(4) == 1, "0.5 / 1 / 超界 → 封顶 1");
    int monotonic = 1; for (int i = 1; i < 10000; i++) if (s2a_hp_feel(i / 10000.0f) > s2a_hp_feel((i + 1) / 10000.0f) + 1e-6f) monotonic = 0;
    check(monotonic, "(0, 1] 上单调不减（游戏给得更大，播得不会更小）");
    int raised = 1; for (int i = 400; i <= 10000; i++) if (s2a_hp_feel(i / 10000.0f) < i / 10000.0f) raised = 0;
    check(raised, "[2 倍下限, 1] 上不低于原值（只抬不压）");

    // ---- 接线 ----
    check(after(source, "static void rumble_stats", "getenv(\"S2A_RUMBLE_STATS\")") && after(source, "static void rumble_stats", "if (!on) return;"), "振幅统计只在 S2A_RUMBLE_STATS=1 时记，缺省不刷日志");
    check(count_in(source, "s2a_hp_feel(") == 1, "front_mac.m 只在 rumbler_play 里换算一次（#520：每只手柄一个 S2ARumbler）");
    check(after(source, "static void rumbler_play", "s2a_hp_feel(amp[k]) * rumble_scale()"), "先换算、再乘玩家的强度档倍率（左右两路各自）");
    check(count_in(source, "createAdvancedPlayerWithPattern:") == 1 && count_in(source, "createPlayerWithPattern:") == 1, "循环播放器、普通播放器各建一处");
    check(after(source, "createAdvancedPlayerWithPattern:", "r->plainOnly = YES; *again = YES; return NO;") && after(source, "static void rumbler_play", "rumbler_reset(r); if (again) rumbler_play(r, pair); return;"),
          "循环播放器建失败：记下、丢掉引擎、从头再来（失败过的引擎上再建普通播放器报 Client not registred）");
    check(after(source, "static void rumble_select", "[S2ARumbler new]"), "换手柄后重新试循环播放器（新的 S2ARumbler，plainOnly 从零开始）");
    check(after(source, "!r->loops[k] && now - r->startedNs[k] > MAC_RUMBLE_RESTART_NS", "r->playing[k] = NO;"), "普通播放器不能循环：连着震到期限就重起一轮");
    check(count_in(source, "loopEnabled = YES") == 1, "循环只对循环播放器开");

    if (failures) { fprintf(stderr, "t_mac_rumble：%d/%d 项不符\n", failures, checks); return 1; }
    printf("✓ t_mac_rumble：%d 项（振幅换算 0.064→0.53 / 0.191→0.79 / 封顶 1 / 单调；循环播放器失败退普通播放器并重起）\n", checks);
    return 0;
}
