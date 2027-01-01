package droidmony

enum class Level(val sign: Char) { DEBUG('D'), INFO('I'), WARN('W'), ERROR('E'), FATAL('F') }

/** A line of a log, taken apart as far as it can be. */
data class LogLine(val text: String, val level: Level, val time: String = "", val tag: String = "", val body: String = text) {
    fun matches(least: Level, words: String) = level >= least && (words.isBlank() || words.trim().split(' ').all { text.contains(it, ignoreCase = true) })

    companion object {
        private val hilog = Regex("^(\\d\\d-\\d\\d \\d\\d:\\d\\d:\\d\\d\\.\\d+)\\s+(\\d+)\\s+(\\d+) ([DIWEF]) ([0-9A-Za-z]+/)?(.*?): (.*)$")
        private val android = Regex("^(\\d\\d-\\d\\d \\d\\d:\\d\\d:\\d\\d\\.\\d+)\\s+(\\d+)\\s+(\\d+) ([VDIWEF]) (.*?)\\s*: (.*)$")
        private val init = Regex("^(?:\\[\\s*([\\d.]+)])?.*?\\[(DEBUG|INFO|WARNING|ERROR|FATAL)](.*)$")
        private val signs = Level.entries.associateBy { it.sign }

        fun parse(l: String): LogLine {
            hilog.find(l)?.let { val g = it.groupValues; return LogLine(l, signs[g[4][0]] ?: Level.INFO, g[1].substring(6), g[6].trim(), g[7]) }
            android.find(l)?.let { val g = it.groupValues; return LogLine(l, signs[g[4][0]] ?: Level.DEBUG, g[1].substring(6), g[5], g[6]) }
            init.find(l)?.let { val g = it.groupValues; return LogLine(l, when (g[2]) { "DEBUG" -> Level.DEBUG; "INFO" -> Level.INFO; "WARNING" -> Level.WARN; "ERROR" -> Level.ERROR; else -> Level.FATAL }, g[1], "init", g[3].trim()) }
            val low = l.lowercase(); return LogLine(l, if ("error" in low || "failed" in low) Level.ERROR else if ("warn" in low) Level.WARN else Level.INFO)
        }
    }
}

/** Reads a log that others go on writing, piece by piece and nothing twice, and keeps the errors in it. `number`: tells one file of that name from the next. */
class Growing {
    private var at = 0L; private var number = 0L; private var rest = ""; private val found = LinkedHashSet<String>()
    /** What is there already is no concern. */
    fun skip(size: Long, number: Long) { at = size; this.number = number; rest = ""; found.clear() }
    /** Where to read on: behind the last piece, or at the beginning if the file was emptied or another has taken its place. */
    fun from(size: Long, number: Long): Long { if (size < at || number != this.number) { at = 0; this.number = number; rest = "" }; return at }
    /** The next piece, a character for each byte. Returns it from the beginning of its first line on; the last line may go on in the next piece. */
    fun feed(more: String): String { at += more.length; val t = rest + more; val end = t.lastIndexOf('\n') + 1; rest = t.substring(end).takeLast(4096)
        for (l in t.substring(0, end).lineSequence()) if (error(l) && found.add(l) && found.size > 16) found.remove(found.first()); return t }
    private fun error(l: String) = "error:" in l
    /** The last ones, each once, also one that is still being written. */
    val errors: List<String> get() = (found + listOf(rest).filter(::error)).toList()
}

/** HarmonyOS' own switches ("const.product.name=..."), as `param get` lists them and as files hold them. */
object Params {
    private val key = Regex("[A-Za-z0-9_-]+(\\.[A-Za-z0-9_-]+)+")
    fun valid(k: String, v: String) = k.length <= 96 && key.matches(k) && v.length <= 1024 && v.none { it < ' ' }
    fun parse(t: String): List<Pair<String, String>> = t.lineSequence().mapNotNull { l -> val i = l.indexOf('='); if (i < 1 || l.trimStart().startsWith("#")) null else l.substring(0, i).trim().let { k -> if (key.matches(k)) k to l.substring(i + 1).trim() else null } }.toList()
    /** The number HarmonyOS gave the shell of its own developer tool, out of nativetoken.json: with it bm, aa and the like do what they are asked. */
    fun token(json: String, name: String = "hdcd"): Long? { for (o in json.split('}')) if (Regex("\"processName\"\\s*:\\s*\"${Regex.escape(name)}\"").containsMatchIn(o)) return Regex("\"tokenId\"\\s*:\\s*(\\d+)").find(o)?.groupValues?.get(1)?.toLongOrNull(); return null }
}
