package org.s2arm.android;

import java.util.Locale;

/**
 * 局内 FPS 浮层那一行（#528 第 15 项第二片）：「NN 帧 · X.X GB」，写法同 iOS / Mac 简版性能浮层（runtime/src/hud.c s2a_hud_brief）。
 * 帧数是游戏帧成功提交速率（FrameRateSample，四舍五入到整数）；内存是本进程 PSS（/proc/self/smaps_rollup 的 Pss 行，PssSampler 每 5 秒读一次）。
 * 维护方定的口径（#528）：用 PSS 不用 RSS——游戏内存是同一份 memfd 背板在本进程里映射到多处（客体视图 + 宿主别名），RSS 按映射计会把同一页算两次，
 * PSS 只算一次，最接近 iOS 浮层用的 phys_footprint。读不到的一段显示「—」，不显示 0。
 * 不依赖 Android，宿主单测 PerfBriefTest 直接测；显示由 FrameRateOverlay 做。
 */
final class PerfBrief {
    static final String NONE = "—";
    private PerfBrief() {}

    /** smaps_rollup 文本里 Pss 行的 kB 数（只认「Pss:」，不认 Pss_Anon / Pss_File 等分项）；没有这一行、数字不对或单位不是 kB 时 -1。 */
    static long parsePssKb(String rollup) {
        if (rollup == null) return -1;
        for (String line : rollup.split("\n")) {
            if (!line.startsWith("Pss:")) continue;
            String[] f = line.substring(4).trim().split("\\s+");
            if (f.length != 2 || !"kB".equals(f[1])) return -1;
            try {
                long kb = Long.parseLong(f[0]);
                return kb >= 0 ? kb : -1;
            } catch (NumberFormatException e) {
                return -1;
            }
        }
        return -1;
    }

    /** 内存一段：GB 一位小数（1 GB = 1024³ 字节，同 hud.c 的 phys_footprint / 1073741824.0）；kb < 0（读不到）显示「—」。 */
    static String memText(long pssKb) {
        return pssKb < 0 ? NONE : String.format(Locale.ROOT, "%.1f GB", pssKb / 1048576.0);
    }

    /** 帧数一段：四舍五入到整数（同 hud.c 的整数帧数）；没有读数（NaN、负数）显示「—」。 */
    static String fpsText(double fps) {
        return Double.isNaN(fps) || fps < 0 ? NONE : Long.toString(Math.round(fps));
    }

    /** 整行。format 是资源 fps_overlay_brief：中文「%1$s 帧 · %2$s」、英文「%1$s FPS · %2$s」，逐字对 s2a_ui_text.h 的 S2A_UI_HUD_BRIEF(_EN)。 */
    static String line(String format, double fps, long pssKb) {
        return String.format(Locale.ROOT, format, fpsText(fps), memText(pssKb));
    }
}
