package org.s2arm.android;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * 局内 FPS 浮层「NN 帧 · X.X GB」（PerfBrief / PssSampler，#528 第 15 项第二片）的宿主回归，期望按维护方定的口径手算：
 * - PSS 解析用固定样例 fixtures/smaps-rollup/game-process.txt：Pss 1572864 kB = 1572864 / 1048576 = 1.5 GB；
 *   同一份样例里 Rss 是 2621440 kB = 2.5 GB（共享背板映射两处、按映射计），读错行就会显示 2.5；
 * - 只认「Pss:」，Pss_Anon / Pss_File / SwapPss 在前也不认；没有 Pss 行、数字或单位不对 → 读不到（-1），显示「—」不显示 0；
 * - 帧数四舍五入到整数，没有读数显示「—」；
 * - 后台读数：马上读一次、之后按周期读，停下后不再读，读失败记 -1；生产周期 5 秒；宿主有 /proc/self/smaps_rollup 时读到正数；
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

        // 后台读数
        eq(PssSampler.PERIOD_MS, 5000L, "production period is 5 s");
        PssSampler s = new PssSampler(() -> sample, 40);
        eq(s.latestKb(), -1L, "nothing read before start");
        s.start();
        demand(waitFor(() -> s.latestKb() == 1572864L, 2000), "start reads right away");
        demand(waitFor(() -> s.reads() >= 3, 2000), "keeps reading every period");
        s.stop();
        long after = s.reads();
        Thread.sleep(200);
        eq(s.reads(), after, "no reads after stop");
        eq(s.latestKb(), 1572864L, "last value kept after stop");
        PssSampler bad = new PssSampler(() -> { throw new IOException("no smaps_rollup"); }, 40);
        bad.start();
        demand(waitFor(() -> bad.reads() >= 1, 2000), "failing reader still counts a read");
        bad.stop();
        eq(bad.latestKb(), -1L, "failed read is unreadable, not 0");
        final int[] calls = {0};
        PssSampler flaky = new PssSampler(() -> { if (calls[0]++ == 0) return sample; throw new IOException("gone"); }, 40);
        flaky.start();
        demand(waitFor(() -> flaky.reads() >= 2, 2000), "flaky reader read twice");
        flaky.stop();
        eq(flaky.latestKb(), -1L, "a failed read after a good one goes back to unreadable, no stale value");
        PssSampler self = PssSampler.forSelf();
        self.sampleOnce();
        if (Files.isReadable(Path.of("/proc/self/smaps_rollup"))) demand(self.latestKb() > 0, "host smaps_rollup gives a positive PSS");
        else eq(self.latestKb(), -1L, "no smaps_rollup on this host: unreadable");

        System.out.println("PASS PerfBriefTest: " + checks + " checks");
    }
}
