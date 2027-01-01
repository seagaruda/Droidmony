package droidmony

import java.io.File
import java.io.FileNotFoundException
import java.nio.file.Files

/**
 * The folder in which HarmonyOS keeps the user's files (Download, Documents, Desktop), for other apps of Android. Paths are words joined with '/', "" is the folder itself.
 * Links are not shown and not followed: their targets are paths of HarmonyOS, and one could lead out of the folder.
 */
class Docs(folder: File) {
    private val top = folder.canonicalFile

    /** The file or folder; what is hidden, reached through a link or outside is not there. */
    fun file(path: String): File {
        val w = path.split('/'); val f = if (path.isEmpty()) top else File(top, path)
        if (path.isNotEmpty() && (w.any { it.isEmpty() || it.startsWith(".") } || w[0] in INTERNAL) || f.canonicalPath != f.path) throw FileNotFoundException(path)
        return f
    }
    /** The paths of what is in a folder. */
    fun list(path: String): List<String> = (file(path).list() ?: throw FileNotFoundException(path)).map { if (path.isEmpty()) it else "$path/$it" }.filter { p -> try { file(p).let { it.isFile || it.isDirectory } } catch (e: FileNotFoundException) { false } }.sorted()
    /** HarmonyOS counts on these being there. */
    fun fixed(path: String) = path.isEmpty() || path in STANDARD
    /** A path in `folder` under which there is nothing yet: "a (1).txt" if "a.txt" is taken. */
    fun free(folder: String, name: String): String {
        if (!file(folder).isDirectory) throw FileNotFoundException(folder)
        val n = clean(name); val dot = n.lastIndexOf('.').takeIf { it > 0 } ?: n.length; var i = 0
        while (true) { val p = (if (folder.isEmpty()) "" else "$folder/") + if (i == 0) n else "${n.substring(0, dot)} ($i)${n.substring(dot)}"; i++
            val f = File(top, p); if (!f.exists() && !Files.isSymbolicLink(f.toPath())) { file(p); return p } }
    }

    companion object {
        const val PATH = "data/service/el2/100/hmdfs/account/files/Docs"
        private val STANDARD = setOf("Download", "Documents", "Desktop"); private val INTERNAL = setOf("appdata", "HO_DATA_EXT_MISC")
        /** A name that stays in its folder and can be seen there. */
        fun clean(name: String): String { val n = name.map { if (it == '/' || it < ' ' || it == '\u007f') '_' else it }.joinToString("").trim(); return if (n.isEmpty() || n.startsWith(".")) "_" + n.drop(1) else n }
    }
}
