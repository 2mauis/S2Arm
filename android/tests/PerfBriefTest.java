package org.s2arm.android;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.atomic.AtomicReference;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * 局内 FPS 浮层「NN 帧 · X.X GB」（PerfBrief / PssSampler，#528 第 15 项第二片）的宿主回归，期望按维护方定的口径手算：
 * - PSS 解析用固定样例 fixtures/smaps-rollup/game-process.txt：Pss 1572864 kB = 1572864 / 1048576 = 1.5 GB；
 *   同一份样例里 Rss 是 2621440 kB = 2.5 GB（共享背板映射两处、按映射计），读错行就会显示 2.5；
 * - 只认「Pss:」，Pss_Anon / Pss_File / SwapPss 在前也不认；没有 Pss 行、数字或单位不对 → 读不到（-1），显示「—」不显示 0；
 * - 帧数四舍五入到整数，没有读数显示「—」；
 * - 后台读数：马上读一次、之后按周期读，停下后不再读，读失败记 -1；生产周期 5 秒；宿主有 /proc/self/statm 时读到正数；
 * - 三档逐次核对实际读取的文件；RSS 按 4 / 16 KiB 页手算，显式 smaps 首采比较，off 在恢复后清掉旧读数。
 * - 文案：fps_overlay_brief 中英逐字等于 runtime/include/s2a_ui_text.h 的 S2A_UI_HUD_BRIEF(_EN)（%llu / %s 写成 %1$s / %2$s）。
 * 参数：res 目录、s2a_ui_text.h、smaps_rollup 样例。
 */
public final class PerfBriefTest {
    private static int checks;
    private static void eq(Object got, Object want, String what) { checks++; if (!want.equals(got)) throw new AssertionError(what + ": got " + got + " want " + want); }
    private static void demand(boolean ok, String what) { checks++; if (!ok) throw new AssertionError(what); }

    private static String xml(Path res, String dir, String name) throws Exception {
        String s = new String(Files.readAllBytes(res.resolve(dir).resolve("strings.xml")), StandardCharsets.UTF_8);
        Matcher m = Pattern.compile("<string name=\"" + name + "\">([^<]*)</string>").matcher(s);
        if (!m.find()) throw new AssertionError(dir + " has no " + name);
        return m.group(1);
    }
    private static String macro(String header, String name) {
        Matcher m = Pattern.compile("#define " + name + "\\s+\"((?:[^\"\\\\]|\\\\.)*)\"").matcher(header);
        if (!m.find()) throw new AssertionError("s2a_ui_text.h has no " + name);
        return m.group(1);
    }
    private static boolean waitFor(java.util.function.BooleanSupplier ok, long ms) throws InterruptedException {
        long end = System.nanoTime() + ms * 1_000_000L;
        while (System.nanoTime() < end) { if (ok.getAsBoolean()) return true; Thread.sleep(10); }
        return ok.getAsBoolean();
    }

    private static void checkMode(String mode, long pageBytes, String statm, long expected) throws Exception {
        List<String> paths = new CopyOnWriteArrayList<>();
        List<String> logs = new CopyOnWriteArrayList<>();
        PssSampler sampler = new PssSampler(() -> mode, path -> {
            paths.add(path);
            if (path.equals("/proc/self/statm")) return statm;
            if (path.equals("/proc/self/smaps_rollup")) return "Pss:  20 kB\n";
            throw new AssertionError("unexpected source " + path);
        }, pageBytes, logs::add, 25);
        sampler.start();
        try {
            if (mode.equals("off")) {
                demand(waitFor(() -> logs.contains("pss_mode=off"), 2000), "off selected");
                Thread.sleep(100);
                eq(sampler.reads(), 0L, "off skips all samples");
            } else {
                demand(waitFor(() -> sampler.reads() >= 3, 2000), "repeated samples in " + mode);
            }
        } finally {
            sampler.stop();
        }
        long smapsReads = paths.stream().filter("/proc/self/smaps_rollup"::equals).count();
        long statmReads = paths.stream().filter("/proc/self/statm"::equals).count();
        boolean rss = !mode.equals("smaps") && !mode.equals("off");
        if (rss || mode.equals("off")) eq(smapsReads, 0L, mode + " never reads smaps");
        else demand(smapsReads >= 3, "PSS modes read smaps every period");
        if (rss) demand(statmReads >= 3, "rss reads statm every period");
        else eq(statmReads, mode.equals("smaps") ? 1L : 0L, "only explicit smaps compares once");
        eq(sampler.latestKb(), expected, mode + " selected memory metric");
        if (mode.equals("smaps")) eq(Collections.frequency(logs,
                "pss_mode=smaps pss_kb=20 rss_kb=48 rss_minus_pss_kb=28"), 1, "paired first sample");
    }

    private static void checkResumeInOffMode() throws Exception {
        AtomicReference<String> mode = new AtomicReference<>("rss");
        List<String> logs = new CopyOnWriteArrayList<>();
        PssSampler sampler = new PssSampler(mode::get, path -> "99 3 1 0 0 0 0", 4096, logs::add, 25);
        try {
            sampler.start();
            demand(waitFor(() -> sampler.latestKb() == 12, 2000), "RSS before pause");
            sampler.stop();
            long before = sampler.reads();
            mode.set("off");
            sampler.start();
            demand(waitFor(() -> logs.contains("pss_mode=off"), 2000), "new mode after resume");
            eq(sampler.latestKb(), -1L, "off clears previous RSS");
            eq(sampler.reads(), before, "off adds no samples on resume");
        } finally {
            sampler.stop();
        }
    }

    public static void main(String[] args) throws Exception {
        Path res = Path.of(args[0]);
        String header = new String(Files.readAllBytes(Path.of(args[1])), StandardCharsets.UTF_8);
        String sample = new String(Files.readAllBytes(Path.of(args[2])), StandardCharsets.UTF_8);

        // PSS 解析
        eq(PerfBrief.parsePssKb(sample), 1572864L, "Pss line of the fixed sample");
        eq(PerfBrief.memText(PerfBrief.parsePssKb(sample)), "1.5 GB", "fixed sample shows 1.5 GB (Rss would be 2.5 GB)");
        eq(PerfBrief.parsePssKb("Pss_Anon:  786432 kB\nPss_File:  262144 kB\nSwapPss:  4 kB\nPss:  524288 kB\n"), 524288L, "only Pss:, not Pss_Anon / Pss_File / SwapPss before it");
        eq(PerfBrief.parsePssKb("Rss:  2621440 kB\nPss_Anon:  786432 kB\n"), -1L, "no Pss line is unreadable");
        eq(PerfBrief.parsePssKb(""), -1L, "empty file is unreadable");
        eq(PerfBrief.parsePssKb(null), -1L, "no file is unreadable");
        eq(PerfBrief.parsePssKb("Pss:  12x kB\n"), -1L, "bad number is unreadable");
        eq(PerfBrief.parsePssKb("Pss:  1572864 MB\n"), -1L, "unit other than kB is unreadable");
        eq(PerfBrief.parsePssKb("Pss:  1572864\n"), -1L, "missing unit is unreadable");

        // 两段写法
        eq(PerfBrief.memText(-1), "—", "unreadable memory shows a dash, not 0");
        eq(PerfBrief.memText(0), "0.0 GB", "a real zero reading is a reading");
        eq(PerfBrief.memText(3355443), "3.2 GB", "3355443 kB = 3.19999 GB rounds to 3.2");
        eq(PerfBrief.fpsText(59.6), "60", "fps rounds to a whole number");
        eq(PerfBrief.fpsText(29.4), "29", "fps rounds down below .5");
        eq(PerfBrief.fpsText(0), "0", "a stopped producer is 0, not a dash");
        eq(PerfBrief.fpsText(Double.NaN), "—", "no fps sample shows a dash");

        // 文案与整行
        String zh = xml(res, "values-zh", "fps_overlay_brief"), en = xml(res, "values", "fps_overlay_brief");
        eq(zh, macro(header, "S2A_UI_HUD_BRIEF").replace("%llu", "%1$s").replace("%s", "%2$s"), "zh line = S2A_UI_HUD_BRIEF");
        eq(en, macro(header, "S2A_UI_HUD_BRIEF_EN").replace("%llu", "%1$s").replace("%s", "%2$s"), "en line = S2A_UI_HUD_BRIEF_EN");
        eq(PerfBrief.line(zh, 59.6, 1572864), "60 帧 · 1.5 GB", "zh full line");
        eq(PerfBrief.line(en, 59.6, 1572864), "60 FPS · 1.5 GB", "en full line");
        eq(PerfBrief.line(en, Double.NaN, -1), "— FPS · —", "en line with nothing read yet");

        // 未设属性时，每轮都从 statm 读取。
        checkMode("", 16384, "99999 3 1 0 0 0 0", 48);

        // 后台读数
        eq(PssSampler.PERIOD_MS, 5000L, "production period is 5 s");
        PssSampler s = new PssSampler(() -> "", path -> "99 3 0 0 0 0 0", 4096, msg -> {}, 40);
        eq(s.latestKb(), -1L, "nothing read before start");
        s.start();
        demand(waitFor(() -> s.latestKb() == 12L, 2000), "start reads right away");
        demand(waitFor(() -> s.reads() >= 3, 2000), "keeps reading every period");
        s.stop();
        long after = s.reads();
        Thread.sleep(200);
        eq(s.reads(), after, "no reads after stop");
        eq(s.latestKb(), 12L, "last value kept after stop");
        PssSampler bad = new PssSampler(() -> "", path -> { throw new IOException("unreadable proc file"); }, 4096, msg -> {}, 40);
        bad.start();
        demand(waitFor(() -> bad.reads() >= 1, 2000), "failing reader still counts a read");
        bad.stop();
        eq(bad.latestKb(), -1L, "failed read is unreadable, not 0");
        final int[] calls = {0};
        PssSampler flaky = new PssSampler(() -> "", path -> { if (calls[0]++ == 0) return "99 3 0 0 0 0 0"; throw new IOException("gone"); }, 4096, msg -> {}, 40);
        flaky.start();
        demand(waitFor(() -> flaky.reads() >= 2, 2000), "flaky reader read twice");
        flaky.stop();
        eq(flaky.latestKb(), -1L, "a failed read after a good one goes back to unreadable, no stale value");
        PssSampler self = PssSampler.forSelf(() -> "", 4096, msg -> {});
        self.start();
        demand(waitFor(() -> self.reads() > 0, 2000), "self sampled");
        self.stop();
        if (Files.isReadable(Path.of("/proc/self/statm"))) demand(self.latestKb() > 0, "host statm gives a positive RSS");
        else eq(self.latestKb(), -1L, "no statm on this host: unreadable");

        String statm = "99999  3  1  0  0  0  0\n";
        checkMode("rss", 16384, statm, 48);
        checkMode("rss", 4096, statm, 12);
        checkMode("rss", 4096, "1 -3", -1);
        checkMode("rss", 4096, "99", -1);
        checkMode("rss", 4096, "99 9223372036854775807", -1);
        checkMode("rss", -1, statm, -1);
        checkMode("rss", 4096, "99 0 0 0 0 0 0", 0);
        checkResumeInOffMode();
        checkMode("off", 16384, statm, -1);
        checkMode("smaps", 16384, statm, 20);
        checkMode("unknown", 16384, statm, 48);

        System.out.println("PASS PerfBriefTest: " + checks + " checks");
    }
}
