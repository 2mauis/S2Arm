package org.s2arm.android;

import java.util.Locale;

/**
 * 局内 FPS 浮层那一行（#528 第 15 项第二片）：「NN 帧 · X.X GB」，写法同 iOS / Mac 简版性能浮层（runtime/src/hud.c s2a_hud_brief）。
 * 帧数是游戏帧成功提交速率（FrameRateSample，四舍五入到整数）；内存默认是本进程 RSS（PssSampler 每 5 秒读 statm 的常驻页数）。
 * 同一 memfd 的客体视图和宿主别名会分别计入 RSS。对照 #528 的分摊口径时，显式 smaps 模式从 smaps_rollup 取 PSS。
 * 读不到的一段显示「—」，不显示 0。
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

    /** statm 的第二列是 resident 页数；Android 页大小由 sysconf(_SC_PAGESIZE) 给出。 */
    static long parseRssKb(String statm, long pageBytes) {
        if (statm == null || pageBytes < 1024 || pageBytes % 1024 != 0) return -1;
        String[] fields = statm.trim().split("\\s+", 3);
        if (fields.length < 2) return -1;
        try {
            long resident = Long.parseLong(fields[1]);
            return resident < 0 ? -1 : Math.multiplyExact(resident, pageBytes / 1024);
        } catch (NumberFormatException | ArithmeticException e) {
            return -1;
        }
    }

    /** 内存一段：GB 一位小数（1 GB = 1024³ 字节，同 hud.c 的 phys_footprint / 1073741824.0）；kb < 0（读不到）显示「—」。 */
    static String memText(long memoryKb) {
        return memoryKb < 0 ? NONE : String.format(Locale.ROOT, "%.1f GB", memoryKb / 1048576.0);
    }

    /** 帧数一段：四舍五入到整数（同 hud.c 的整数帧数）；没有读数（NaN、负数）显示「—」。 */
    static String fpsText(double fps) {
        return Double.isNaN(fps) || fps < 0 ? NONE : Long.toString(Math.round(fps));
    }

    /** 整行。format 是资源 fps_overlay_brief：中文「%1$s 帧 · %2$s」、英文「%1$s FPS · %2$s」，逐字对 s2a_ui_text.h 的 S2A_UI_HUD_BRIEF(_EN)。 */
    static String line(String format, double fps, long memoryKb) {
        return String.format(Locale.ROOT, format, fpsText(fps), memText(memoryKb));
    }
}
