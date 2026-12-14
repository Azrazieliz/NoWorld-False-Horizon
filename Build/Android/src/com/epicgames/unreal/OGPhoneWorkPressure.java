package com.epicgames.unreal;

import android.app.ActivityManager;
import android.content.ComponentCallbacks2;
import android.content.Context;
import android.content.res.Configuration;
import android.os.Build;
import android.os.PowerManager;
import android.os.SystemClock;

/** Process-only pressure observations. Never owns an Activity or game state. */
@SuppressWarnings("deprecation")
final class OGPhoneWorkPressure implements ComponentCallbacks2 {
    private static final OGPhoneWorkPressure watcher = new OGPhoneWorkPressure();
    private static boolean registered;
    private static volatile long lastWarning;
    private static volatile Context application;

    static void attach(Context context) {
        // Only the process Application survives Activity rotation/recreation.
        if (context instanceof android.app.Application) application = context;
    }

    private static synchronized void observe(Context context) {
        if (!registered) {
            context.registerComponentCallbacks(watcher);
            registered = true;
        }
    }

    static long[] read() {
        Context app = application;
        if (app == null) return null;
        try {
            observe(app);
            ActivityManager activity = (ActivityManager) app.getSystemService(Context.ACTIVITY_SERVICE);
            PowerManager power = (PowerManager) app.getSystemService(Context.POWER_SERVICE);
            if (activity == null || power == null) return null;
            ActivityManager.MemoryInfo info = new ActivityManager.MemoryInfo();
            activity.getMemoryInfo(info);
            long warning = lastWarning;
            boolean trimming = warning > 0 && SystemClock.elapsedRealtime() - warning < 5000L;
            int heat = Build.VERSION.SDK_INT >= 29 ? power.getCurrentThermalStatus() : -1;
            return new long[]{ info.availMem, info.threshold, (info.lowMemory || trimming) ? 1 : 0,
                    heat, power.isPowerSaveMode() ? 1 : 0 };
        } catch (RuntimeException | LinkageError failure) {
            return null;
        }
    }

    @Override public void onConfigurationChanged(Configuration configuration) { }
    @Override public void onLowMemory() { lastWarning = SystemClock.elapsedRealtime(); }

    @Override public void onTrimMemory(int level) {
        // UI_HIDDEN is a lifecycle notification, not memory pressure.
        if (level != ComponentCallbacks2.TRIM_MEMORY_UI_HIDDEN &&
                level >= ComponentCallbacks2.TRIM_MEMORY_RUNNING_LOW) onLowMemory();
    }
}
