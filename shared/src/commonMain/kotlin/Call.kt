package droidmony

/** A call that rings in HarmonyOS, as msh_calls (drivers/helpers/calls.cc) writes it into /dev/msh/calls. `who`: the caller's name, or the number. */
class Call(val app: String, val who: String, val video: Boolean) {
    companion object {
        /** null: not a whole one. */
        fun read(t: String): Call? { val m = t.lines().mapNotNull { l -> l.indexOf('=').takeIf { it > 0 }?.let { l.substring(0, it) to l.substring(it + 1) } }.toMap(); return Call(m["app"] ?: "", m["name"] ?: m["number"] ?: "", (m["video"] ?: return null) == "1") }
        /** The name of a file in that folder that is a call. */
        fun named(f: String) = f.length in 1..9 && f.all { it in '0'..'9' }
    }
}
