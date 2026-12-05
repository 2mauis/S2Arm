package org.s2arm.android;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.widget.TextView;

/**
 * One lightweight UI refresh per second, independent of the diagnostic panel.
 * 一行「NN 帧 · X.X GB」（#528 第 15 项第二片，写法同 iOS / Mac 简版性能浮层，PerfBrief）：帧数每秒算一次，
 * 内存是 PssSampler 后台每 5 秒读的匿名常驻量和客体背板分配量之和，取最近一次的值；浮层关着或游戏在后台时不读。
 */
final class FrameRateOverlay extends TextView {
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final FrameRateSample sample = new FrameRateSample();
    private final PssSampler memory = PssSampler.forSelf(NativeBridge::guestBackingBytes);
    private final String format;
    private boolean resumed, enabled;
    private final Runnable tick = new Runnable() {
        @Override public void run() {
            if (!resumed || !enabled) return;
            double fps = sample.sample(NativeBridge.gamePresentCount(), SystemClock.elapsedRealtimeNanos());
            setText(PerfBrief.line(format, fps, memory.latestKb()));
            handler.postDelayed(this, 1000);
        }
    };

    FrameRateOverlay(Context context) {
        super(context);
        format = context.getString(R.string.fps_overlay_brief);
        setTextColor(0xFFFFFFFF);
        setTextSize(14);
        setTypeface(android.graphics.Typeface.MONOSPACE);
        setBackgroundColor(0xB0000000);
        int pad = Math.round(6 * getResources().getDisplayMetrics().density);
        setPadding(pad * 2, pad, pad * 2, pad);
        setClickable(false);
        setFocusable(false);
        setContentDescription(context.getString(R.string.fps_overlay_description));
        setVisibility(GONE);
    }

    void setEnabledForGame(boolean value) {
        enabled = value;
        setVisibility(value ? VISIBLE : GONE);
        refresh();
    }

    void setResumed(boolean value) { resumed = value; refresh(); }

    private void refresh() {
        handler.removeCallbacks(tick);
        sample.reset();
        setText(PerfBrief.line(format, Double.NaN, -1));
        if (enabled && resumed) { memory.start(); handler.post(tick); }
        else memory.stop();
    }
}
