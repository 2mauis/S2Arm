package org.s2arm.android;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.atomic.AtomicReference;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Host checks for the overlay estimate, refresh lifecycle, and localized display. */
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

    private static void checkSampling() throws Exception {
        String status = "VmRSS: 2097152 kB\nRssShmem: 1048576 kB\nRssAnon:\t1048576 kB\n";
        AtomicReference<String> input = new AtomicReference<>(status);
        AtomicLong backing = new AtomicLong(512L * 1024 * 1024);
        PssSampler sampler = new PssSampler(path -> {
            if (!path.equals("/proc/self/status")) throw new AssertionError("wrong proc source " + path);
            String data = input.get();
            if (data == null) throw new IOException("unreadable");
            return data;
        }, backing::get, 25);
        eq(sampler.latestKb(), -1L, "before start");
        try {
            sampler.start();
            demand(waitFor(() -> sampler.latestKb() == 1572864L, 2000), "aliased guest memory counted once");
            backing.set(-1);
            demand(waitFor(() -> sampler.latestKb() == -1, 2000), "failed JNI read replaces previous result");
            backing.set(0);
            demand(waitFor(() -> sampler.latestKb() == 1048576L, 2000), "empty guest backing is valid");
            input.set(null);
            demand(waitFor(() -> sampler.latestKb() == -1, 2000), "failed proc read replaces previous result");
            input.set("RssAnon: " + Long.MAX_VALUE + " kB\n");
            backing.set(1024);
            sampler.stop();
            long count = sampler.reads();
            Thread.sleep(100);
            eq(sampler.reads(), count, "stopped sampler stays stopped");
            sampler.start();
            demand(waitFor(() -> sampler.reads() > count, 2000), "resume takes a fresh sample");
            eq(sampler.latestKb(), -1L, "overflow");
        } finally {
            sampler.stop();
        }
        eq(PssSampler.PERIOD_MS, 5000L, "production cadence");
    }

    public static void main(String[] args) throws Exception {
        Path res = Path.of(args[0]);
        String header = new String(Files.readAllBytes(Path.of(args[1])), StandardCharsets.UTF_8);
        eq(PerfBrief.anonKb("RssFile: 7 kB\nRssShmem: 9 kB\nRssAnon:\t0 kB\n"), 0L, "anonymous zero");
        for (String invalid : new String[]{null, "", "VmRSS: 4 kB", "RssAnon: -2 kB", "RssAnon: 12 MB",
                "RssAnon: 8", "RssAnon: kB", "RssAnon: 4 kB extra", "RssAnon: 9223372036854775808 kB"}) {
            eq(PerfBrief.anonKb(invalid), -1L, "invalid anonymous reading " + invalid);
        }
        checkSampling();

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

        System.out.println("PASS PerfBriefTest: " + checks + " checks");
    }
}
