package org.s2arm.android;

import java.util.Locale;

/**
 * 局内 FPS 浮层那一行（#528 第 15 项第二片）：「NN 帧 · X.X GB」，写法同 iOS / Mac 简版性能浮层（runtime/src/hud.c s2a_hud_brief）。
 * 帧数是游戏帧成功提交速率。内存取匿名常驻量与客体背板已分配空间之和。
 * 读不到的一段显示「—」，不显示 0。
 * 不依赖 Android，宿主单测 PerfBriefTest 直接测；显示由 FrameRateOverlay 做。
 */
final class PerfBrief {
    static final String NONE = "—";
    private PerfBrief() {}

    /** Linux status reports RssAnon in KiB, independently of the host page size. */
    static long anonKb(String status) {
        if (status == null) return -1;
        for (String line : status.split("\n")) {
            if (!line.startsWith("RssAnon:")) continue;
            String[] fields = line.substring("RssAnon:".length()).trim().split("\\s+");
            if (fields.length != 2 || !fields[1].equals("kB") || !fields[0].matches("[0-9]+")) return -1;
            try {
                return Long.parseLong(fields[0]);
            } catch (NumberFormatException e) {
                return -1;
            }
        }
        return -1;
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
