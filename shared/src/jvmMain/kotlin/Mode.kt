package droidmony

import java.io.File

/** A tablet that turns into a computer and back while it runs, as the MatePad Edge does. */
object Mode {
    /** Whether the firmware is for one. */
    fun turns(firmware: String) = firmware.lineSequence().any { it.trim() == "const.window.support_window_pcmode_switch=true" }
    /** Whether it is a computer now: HarmonyOS keeps that among the parameters that outlast a restart. */
    fun desk(root: File) = try { File(root, "data/service/el1/startup/parameters/public_persist_parameters").useLines { l -> l.any { it.trim() == "persist.sceneboard.ispcmode=true" } } } catch (_: java.io.IOException) { false }
}
