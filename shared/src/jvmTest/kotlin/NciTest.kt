import droidmony.*
import java.io.ByteArrayInputStream
import kotlin.test.*

/** The made-up NFC chip, asked as HarmonyOS asks it. */
class NciTest {
    private fun hex(s: String) = s.filter { it != ' ' }.chunked(2).map { it.toInt(16).toByte() }.toByteArray()
    private fun ByteArray.hex() = joinToString("") { "%02x".format(it) }
    private val did = ArrayList<String>(); private val sent = ArrayList<String>()
    private val nci = Nci(object : Tags { override fun look(kinds: Int) { did += "look $kinds" } override fun send(b: ByteArray) { did += "send ${b.hex()}" } override fun ask() { did += "ask" } }) { sent += it.hex() }
    private inner class Talk : java.io.InputStream() { private val parts = ArrayDeque<Any>(); private var now = ByteArrayInputStream(ByteArray(0))
        override fun read(): Int { while (true) { val b = now.read(); if (b >= 0) return b; when (val n = parts.removeFirstOrNull() ?: return -1) { is ByteArray -> now = ByteArrayInputStream(n); else -> @Suppress("UNCHECKED_CAST") (n as () -> Unit)() } } }
        override fun read(b: ByteArray, off: Int, len: Int): Int { if (len == 0) return 0; val v = read(); if (v < 0) return -1; b[off] = v.toByte(); return 1 }
        fun say(s: String, vararg answers: String) = apply { parts += hex(s); parts += { assertEquals(answers.map { it.replace(" ", "") }, sent.toList(), s); sent.clear() } }; fun then(vararg answers: String, f: () -> Unit) = apply { parts += { f(); assertEquals(answers.map { it.replace(" ", "") }, sent.toList()); sent.clear() } }; fun go() = nci.run(this) }
    private val credit = "600603010001"
    private fun looking() = Talk().say("210307 03 0001 0101 0201", "410301 00").then { assertEquals(listOf("look 7"), did); did.clear() }

    @Test fun start() = Talk().say("20000101", "40000100", "600009 02 01 20 00 04 00000000").say("2001020000", "400112 00 08000000 01 0000 ff ff 01 0001 02 01 00 02 00")
        .say("200206 02 3201 20 8000", "40020200 00").say("20030201 32", "400305 00 01 32 01 20").say("20030302 32 33", "400304 09 01 33 00").say("220001 01", "42000200 00").say("2f0000", "4f000100").say("21050100", "41050101").go()

    /** The network of the secure elements: open, read the session (none), clear, write it, read it, list the hosts (only the chip and HarmonyOS). */
    @Test fun hosts() = Talk().say("010002 8103", "600603 01 01 01", "010002 8180").say("010003 810201", "600603 01 01 01", "01000a 8180 ffffffffffffffff").say("010002 8114", "600603 01 01 01", "010002 8180")
        .say("01000b 810101 0102030405060708", "600603 01 01 01", "010002 8180").say("010003 810201", "600603 01 01 01", "01000a 8180 0102030405060708").say("010003 810204", "600603 01 01 01", "010004 8180 0001").say("010005 8110020202", "600603 01 01 01", "010002 8183").go()

    /** A sticker: its bytes as they are, with a status behind them. */
    @Test fun sticker() = looking().then("610515 01 01 02 00 ff 01 0a 4400 04 01020304 01 00 00 00 00 00 00") { nci.found(Nci.Tag(Nci.A, hex("01020304"), hex("4400"))) }
        .say("000002 3000").then(credit, "000005 deadbeef 00") { assertEquals("send 3000", did.last()); nci.answered(hex("deadbeef")) }
        .say("000002 30ff").then { nci.answered(null); assertEquals("ask", did.last()) }.then(credit) { nci.here(true) }.say("000002 5000", credit).then { assertEquals("ask", did.last()) }
        .say("21060101", "41060100", "61060201 00").say("210403 01 02 01", "41040100").then("610515 01 01 02 00 ff 01 0a 4400 04 01020304 01 00 00 00 00 00 00") { nci.here(true) }
        .then("61060203 02") { nci.lost(); assertEquals("look 7", did.last()) }.then { nci.lost() }.say("21060100", "41060100").then { assertEquals("look 0", did.last()); nci.found(Nci.Tag(Nci.A, hex("01020304"))) }.go()

    /** A card: whole commands; an empty one asks whether it is there. */
    @Test fun card() = looking().then("610520 01 02 04 00 ff 01 0d 4403 07 01020304050607 01 20 00 00 00 00 08 07 78808002 aabbcc") { nci.found(Nci.Tag(Nci.A, hex("01020304050607"), hex("4403"), 0x20, true, hex("aabbcc"))) }
        .say("000003 00a404").then(credit, "000002 9000") { assertEquals("send 00a404", did.last()); nci.answered(hex("9000")) }.say("000000").then(credit, "000000") { assertEquals("ask", did.last()); nci.here(true) }
        .say("100002 0102", credit).say("000001 03").then(credit, "1000ff" + "05".repeat(255), "000001 05") { assertEquals("send 010203", did.last()); nci.answered(ByteArray(256) { 5 }) }
        .say("211000", "41100100").then("61100103") { nci.here(false) }.go()

    @Test fun bounds() = Talk()
        .say("200285 01 3282" + "aa".repeat(130), "40020200 00")
        .say("200285 01 3382" + "bb".repeat(130), "40020200 00")
        .say("20030302 3233", "4003020a 00").go()

    @Test fun others() = looking().then { nci.found(Nci.Tag(Nci.V, ByteArray(8))) }.then("61051d 01 01 03 02 ff 01 12 01 10 0102030405060708 1112131415161718 02 01 01 00") { nci.found(Nci.Tag(Nci.F, hex("0102030405060708"), answer = hex("01020304050607081112131415161718"))) }
        .say("210804 ffff 00 00", "41080100", "610813 00 01 10 01020304050607081112131415161718").go()
}
