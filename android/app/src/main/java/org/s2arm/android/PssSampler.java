package org.s2arm.android;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/**
 * 本进程 PSS 的后台读数（#528 第 15 项第二片，维护方定的口径）：后台线程每 5 秒读一次 /proc/self/smaps_rollup，浮层取最近一次的值。
 * smaps_rollup 要遍历本进程全部映射段（客体地址窗口有几十 GB 预留），所以不放上屏路径、也不放主线程。
 * 只在浮层开着、游戏在前台时读（FrameRateOverlay 调 start / stop）。读失败记 -1，浮层显示「—」。不依赖 Android，宿主单测 PerfBriefTest 直接测。
 */
final class PssSampler {
    static final long PERIOD_MS = 5000;

    interface Reader { String read() throws IOException; }

    private final Reader reader;
    private final long periodMs;
    private volatile long latestKb = -1;
    private volatile long reads;
    private ScheduledExecutorService exec;

    PssSampler(Reader reader, long periodMs) { this.reader = reader; this.periodMs = periodMs; }

    static PssSampler forSelf() {
        return new PssSampler(() -> new String(Files.readAllBytes(Paths.get("/proc/self/smaps_rollup")), StandardCharsets.UTF_8), PERIOD_MS);
    }

    /** 开始读：马上读一次，之后每 periodMs 读一次；已在读时什么都不做。 */
    synchronized void start() {
        if (exec != null) return;
        exec = Executors.newSingleThreadScheduledExecutor(r -> {
            Thread t = new Thread(r, "s2a-pss");
            t.setDaemon(true);
            return t;
        });
        exec.scheduleWithFixedDelay(this::sampleOnce, 0, periodMs, TimeUnit.MILLISECONDS);
    }

    /** 停止读（浮层关掉 / 游戏退到后台）；最近一次的值保留。 */
    synchronized void stop() {
        if (exec == null) return;
        exec.shutdownNow();
        exec = null;
    }

    /** 最近一次读到的 PSS（kB）；还没读到或最近一次读失败时 -1。任意线程。 */
    long latestKb() { return latestKb; }

    /** 读过几次（单测核每 periodMs 一次、stop 之后不再读）。 */
    long reads() { return reads; }

    void sampleOnce() {
        long kb;
        try {
            kb = PerfBrief.parsePssKb(reader.read());
        } catch (IOException | RuntimeException e) {
            kb = -1;
        }
        latestKb = kb;
        reads++;
    }
}
