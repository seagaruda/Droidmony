package moe.n4tsu.ash

/** Settings for the driver HarmonyOS draws with, determined on Android's side. */
object Gpu {
    @JvmStatic private external fun hint(): Int
    val mali get() = java.io.File("/dev/mali0").exists()
    /** A Mali on which each subqueue does not get its own group anyway. */
    val choice get() = mali && !droidmony.Graphics.separate(android.os.Build.SOC_MODEL)
    @JvmStatic fun environment(conf: droidmony.Settings): Map<String, String> = try {
        droidmony.Graphics.environment(android.os.Build.SOC_MODEL, mali, conf.on(droidmony.Settings.MALI_APART)) {
            System.loadLibrary("gpu"); val h = hint()
            if (h >= 0) android.util.Log.i("msh", "Adreno 740: Android's driver ${if (h == 1) "sets" else "does not set"} the hint for compressed pictures")
            h
        }
    } catch (e: Throwable) { android.util.Log.w("msh", "gpu", e); emptyMap() }
}
