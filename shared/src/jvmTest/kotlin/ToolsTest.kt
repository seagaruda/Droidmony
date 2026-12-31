package droidmony

import java.io.ByteArrayInputStream
import java.io.File
import java.security.MessageDigest
import java.util.zip.ZipInputStream
import kotlin.test.*

class ToolsTest {
    private val parts = File("../tools/inside.zip").readBytes()
    private fun read(b: ByteArray) = LinkedHashMap<String, ByteArray>().also { m -> ZipInputStream(ByteArrayInputStream(b)).use { z -> while (true) { val e = z.nextEntry ?: break; m[e.name] = z.readBytes() } } }
    @Test fun version() { val was = read(parts); val now = read(Tools.hap(parts, "1.2.3", 456)); assertEquals(was.keys.toList(), now.keys.toList())
        for ((n, b) in was) if (n != "module.json" && n != "pack.info") assertContentEquals(b, now[n], n)
        val app = (Json.parse(now["module.json"]!!.decodeToString()) as Map<*, *>)["app"] as Map<*, *>; assertEquals("1.2.3", app["versionName"]); assertEquals(Num("456"), app["versionCode"]); assertEquals("moe.n4tsu.ash.harmony", app["bundleName"])
        val pack = (((Json.parse(now["pack.info"]!!.decodeToString()) as Map<*, *>)["summary"] as Map<*, *>)["app"] as Map<*, *>)["version"] as Map<*, *>; assertEquals("1.2.3", pack["name"]); assertEquals(Num("456"), pack["code"]) }
    @Test fun sum() { val s = MessageDigest.getInstance("SHA-256").digest(parts).joinToString("") { "%02x".format(it) }; val t = Tools("""{"at": "${"a".repeat(40)}", "sum": "$s", "size": ${parts.size}}""")
        assertTrue(t.good(parts)); assertFalse(t.good(parts.copyOf().also { it[100] = (it[100] + 1).toByte() })); assertFalse(t.good(parts.copyOf(parts.size - 1)))
        assertFails { Tools("""{"at": "main", "sum": "$s", "size": 1}""") } }
}
