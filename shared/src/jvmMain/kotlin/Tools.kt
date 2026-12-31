package droidmony

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.security.MessageDigest
import java.util.zip.CRC32
import java.util.zip.ZipEntry
import java.util.zip.ZipInputStream
import java.util.zip.ZipOutputStream

/** Droidmony Tools, the app for HarmonyOS, is not in the APK: what it consists of lies in the repository (tools/inside.zip). An APK knows which one belongs to it (assets/tools.json, written by tools/inside.py): `at` is the commit, `sum` the SHA-256. */
class Tools(json: String) {
    private val m = Json.parse(json) as Map<*, *>
    val at = m["at"] as String; val sum = m["sum"] as String; val size = "${m["size"]}".toLong()
    init { require(at.matches(Regex("[0-9a-f]{40}")) && sum.matches(Regex("[0-9a-f]{64}")) && size in 1..MOST) }
    val url get() = "https://raw.githubusercontent.com/NarYuki/Droidmony/$at/tools/inside.zip"
    fun good(parts: ByteArray) = parts.size.toLong() == size && MessageDigest.getInstance("SHA-256").digest(parts).joinToString("") { "%02x".format(it) } == sum

    companion object {
        const val MOST = 16L shl 20
        /** The package made of the parts, with Droidmony's own version. */
        fun hap(parts: ByteArray, name: String, code: Long): ByteArray { val o = ByteArrayOutputStream()
            ZipOutputStream(o).use { z -> z.setMethod(ZipOutputStream.STORED); ZipInputStream(ByteArrayInputStream(parts)).use { i -> while (true) { val e = i.nextEntry ?: break; val b = version(e.name, i.readBytes(), name, code)
                z.putNextEntry(ZipEntry(e.name).apply { size = b.size.toLong(); compressedSize = size; crc = CRC32().apply { update(b) }.value; time = e.time }); z.write(b); z.closeEntry() } } }
            return o.toByteArray() }
        private fun version(file: String, b: ByteArray, name: String, code: Long): ByteArray { if (file != "module.json" && file != "pack.info") return b
            val j = Json.parse(b.decodeToString()); fun into(m: Any?, k: String): MutableMap<String, Any?> { @Suppress("UNCHECKED_CAST") return (m as? Map<*, *>)?.get(k) as? MutableMap<String, Any?> ?: throw IOException("$file: $k") }
            if (file == "module.json") into(j, "app").let { it["versionName"] = name; it["versionCode"] = Num("$code") } else into(into(into(j, "summary"), "app"), "version").let { it["name"] = name; it["code"] = Num("$code") }
            return Json.write(j).encodeToByteArray() }
    }
}
