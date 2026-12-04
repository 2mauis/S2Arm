package org.s2arm.android;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.function.Consumer;
import java.util.function.Supplier;

/**
 * 浮层在前台时每 5 秒采样。每次启动在后台读一次模式属性，未设置时取 RSS。
 * smaps_rollup 遍历页表时会与游戏线程的 mprotect 争用 mmap_lock；rss 臂从 statm 取常驻页计数。
 */
final class PssSampler {
    static final long PERIOD_MS = 5000;

    interface Reader { String read(String path) throws IOException; }

    private final Supplier<String> modeProperty;
    private final Reader reader;
    private final long pageBytes;
    private final Consumer<String> log;
    private final long periodMs;
    private volatile long latestKb = -1;
    private volatile long reads;
    private ScheduledExecutorService exec;

    PssSampler(Supplier<String> modeProperty, Reader reader, long pageBytes, Consumer<String> log, long periodMs) {
        this.modeProperty = modeProperty;
        this.reader = reader;
        this.pageBytes = pageBytes;
        this.log = log;
        this.periodMs = periodMs;
    }

    static PssSampler forSelf(Supplier<String> modeProperty, long pageBytes, Consumer<String> log) {
        return new PssSampler(modeProperty, path -> new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8),
                pageBytes, log, PERIOD_MS);
    }

    synchronized void start() {
        if (exec != null) return;
        latestKb = -1;
        ScheduledExecutorService worker = Executors.newSingleThreadScheduledExecutor(r -> {
            Thread t = new Thread(r, "s2a-pss");
            t.setDaemon(true);
            return t;
        });
        exec = worker;
        worker.execute(() -> begin(worker));
    }

    private void begin(ScheduledExecutorService worker) {
        String mode = modeProperty.get();
        boolean rss = !"smaps".equals(mode);
        synchronized (this) {
            if (exec != worker) return;
            if ("off".equals(mode)) {
                log.accept("pss_mode=off");
                worker.shutdown();
                return;
            }
            log.accept(rss ? "pss_mode=rss" : "pss_mode=smaps");
        }

        long first = readKb(rss);
        // 仅显式 smaps 臂首采配对。rss 臂在整个采样期间都只读 statm。
        long resident = rss ? -1 : readKb(true);
        synchronized (this) {
            if (exec != worker) return;
            if (!rss) {
                log.accept("pss_mode=smaps pss_kb=" + first + " rss_kb=" + resident + " rss_minus_pss_kb="
                        + (first < 0 || resident < 0 ? "unavailable" : Long.toString(resident - first)));
            }
            publish(worker, first);
            worker.scheduleWithFixedDelay(() -> publish(worker, readKb(rss)), periodMs, periodMs, TimeUnit.MILLISECONDS);
        }
    }

    synchronized void stop() {
        if (exec == null) return;
        exec.shutdownNow();
        exec = null;
    }

    long latestKb() { return latestKb; }
    long reads() { return reads; }

    private long readKb(boolean rss) {
        try {
            if (rss) return PerfBrief.parseRssKb(reader.read("/proc/self/statm"), pageBytes);
            return PerfBrief.parsePssKb(reader.read("/proc/self/smaps_rollup"));
        } catch (IOException | RuntimeException e) {
            return -1;
        }
    }

    private synchronized void publish(ScheduledExecutorService worker, long kb) {
        if (exec != worker) return;
        latestKb = kb;
        reads++;
    }
}
