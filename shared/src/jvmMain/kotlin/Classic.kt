package droidmony

import java.security.SecureRandom

/**
 * HarmonyOS' connection to a classic device: headphones, a keyboard, a mouse. Android pairs with the device and uses it; no app can take its place there.
 * So HarmonyOS gets the pairing (Core Specification, volume 2 part F 4.2) and a device played here: headphones are there as long as Android plays through them, others offer nothing.
 * sound: these are headphones.
 */
internal class Classic(val handle: Int, val address: String, private val sound: Boolean, private val radio: Radio, private val event: (Int, ByteArray) -> Unit, private val send: (Int, ByteArray) -> Unit, private val end: (Int) -> Unit) {
    private class Channel(val service: Int, val own: Int, var its: Int = 0) { var asked = 0 }
    private val raw = Hci.raw(address); private var asked = false; private var rest = ByteArray(0); private val channels = LinkedHashMap<Int, Channel>(); private var ids = 0; private var setup = ByteArray(0); private var set = false; private var turn = false
    private fun told(code: Int, f: Bytes.() -> Unit) = event(code, Bytes().apply(f).done())
    private fun known(status: Int) = told(0x06) { u8(status).u16(handle) }

    /** HarmonyOS wants to be sure of the device, or the device of HarmonyOS: with the key of an earlier pairing, else by a new one. */
    fun prove(itself: Boolean = false) { turn = itself; event(0x17, raw) }
    fun key(has: Boolean) { if (turn) { turn = false; if (has && radio.bonded(address)) { told(0x08) { u8(0).u16(handle).u8(1) }; call() } else end(5) } // one that HarmonyOS does not know gives up instead of asking for a pairing
        else if (!has) event(0x31, raw) else known(if (radio.bonded(address)) 0 else 6) }
    fun abilities(wish: Int) { told(0x32) { raw(raw).of(3, 0, wish) }; told(0x33) { raw(raw).of(0, 0, 0, 0) } } // it has neither screen nor keys: nothing to compare here, Android asks where needed
    fun agreed(yes: Boolean) { asked = true; if (!yes) paired(false) else if (radio.bonded(address)) paired(true) else radio.pair(address, true) }
    /** Android is done. */
    fun paired(ok: Boolean) { if (!asked) return; asked = false; told(0x36) { u8(if (ok) 0 else 5).raw(raw) }; if (ok) told(0x18) { raw(raw).raw(ByteArray(16).also { SecureRandom().nextBytes(it) }).u8(4) }; known(if (ok) 0 else 5) }
    /** Whether Android plays through it. What has waited for it goes on. */
    fun plays(on: Boolean) { val w = channels.values.filter { it.asked != 0 }; for (c in w) { if (on) open(c, c.asked) else { signal(3, c.asked, 0, c.its, 4, 0); channels -= c.own }; c.asked = 0 }; if (!on && w.isEmpty() && channels.values.any { it.service == AUDIO }) end(0x13) }

    // ---- data: volume 3 part A ----
    fun data(first: Boolean, b: ByteArray) { rest = if (first) b else rest + b; if (rest.size < 4 || rest.size < 4 + rest.u16(0)) return
        val p = rest.copyOfRange(4, 4 + rest.u16(0)); val channel = rest.u16(2); rest = ByteArray(0); if (channel == 1) signals(p) else channels[channel]?.let { c -> if (c.service == LIST) services(c.its, p) else if (c.service == REMOTE) remote(c.its, p) else if (c === channels.values.first { it.service == AUDIO }) audio(c.its, p) } }
    private fun signal(code: Int, id: Int, vararg v: Int) = send(1, Bytes().of(code, id).u16(2 * v.size).apply { v.forEach { u16(it) } }.done())
    private fun id(): Int { ids = ids % 255 + 1; return ids }
    private fun channel(service: Int, its: Int): Channel { var n = 0x40; while (n in channels) n++; return Channel(service, n, its).also { channels[n] = it } }
    private fun open(c: Channel, id: Int) { signal(3, id, c.own, c.its, 0, 0); signal(4, id(), c.its, 0) }
    private fun call() { val c = channel(AUDIO, 0); signal(2, id(), AUDIO, c.own) }
    private fun signals(p: ByteArray) { var i = 0; while (i + 4 <= p.size) { val id = p.u8(i + 1); val at = i + 4; val n = p.u16(i + 2); when (p.u8(i)) {
        2 -> { val service = p.u16(at); val its = p.u16(at + 2); if (service != LIST && !(sound && (service == AUDIO || service == REMOTE))) signal(3, id, 0, its, 2, 0) else { val c = channel(service, its)
            if (service != AUDIO || radio.plays(address)) open(c, id) else { c.asked = id; signal(3, id, 0, its, 1, 0); radio.await(address) } } } // just paired: Android is about to connect it
        3 -> channels[p.u16(at + 2)]?.let { if (p.u16(at + 4) == 0) { it.its = p.u16(at); signal(4, id(), it.its, 0) } else if (p.u16(at + 4) > 1) channels -= it.own }
        4 -> channels[p.u16(at)]?.let { signal(5, id, it.its, 0, 0) }
        6 -> { val c = channels.remove(p.u16(at)); if (c?.service == AUDIO && channels.values.none { it.service == AUDIO }) set = false; signal(7, id, p.u16(at), p.u16(at + 2)) }
        8 -> signal(9, id)
        10 -> if (p.u16(at) == 2) signal(11, id, 2, 0, 0, 0) else signal(11, id, p.u16(at), 1) }; i = at + n } }

    // ---- the list of services: volume 3 part B. Big-endian. ----
    private fun services(its: Int, p: ByteArray) { val what = p.u8(0); val at = if (what == 4) 11 else 9 + pattern(p); val l = if (!sound) emptyList() else if (what == 4) RECORDS.filterIndexed { i, _ -> p.u8(8) == i + 1 } else names(p).let { n -> RECORDS.filter { r -> n.all { it in r.names } } }
        val a = when (what) { 2 -> bytes(0, l.size, 0, l.size) + l.fold(ByteArray(0)) { x, r -> x + bytes(0, 1, 0, RECORDS.indexOf(r) + 1) } + bytes(0)
            4, 6 -> { val parts = l.map { sequence(wanted(it, p, at)) }; val b = if (what == 4) parts.firstOrNull() ?: sequence(ByteArray(0)) else sequence(parts.fold(ByteArray(0)) { x, y -> x + y }); bytes(b.size shr 8, b.size) + b + bytes(0) }
            else -> bytes(0, 3) }
        send(its, bytes(when (what) { 2, 4, 6 -> what + 1; else -> 1 }, p.u8(1), p.u8(2), a.size shr 8, a.size) + a) }
    private fun pattern(p: ByteArray) = p.u8(6)
    private fun names(p: ByteArray): List<Int> { val l = ArrayList<Int>(); var i = 7; while (i < 7 + pattern(p)) when (p.u8(i)) { 0x19 -> { l += p.u8(i + 1) shl 8 or p.u8(i + 2); i += 3 }; 0x1a -> { l += if (p.u16(i + 1) == 0) p.u8(i + 3) shl 8 or p.u8(i + 4) else -1; i += 5 }
        0x1c -> { l += if (p.copyOfRange(i + 5, i + 17).contentEquals(BASE) && p.u16(i + 1) == 0) p.u8(i + 3) shl 8 or p.u8(i + 4) else -1; i += 17 }; else -> { l += -1; break } }; return l }
    private fun wanted(r: Record, p: ByteArray, at: Int): ByteArray { val l = ArrayList<IntRange>(); var i = at + 2; val end = i + p.u8(at + 1); while (i < end) if (p.u8(i) == 9) { (p.u8(i + 1) shl 8 or p.u8(i + 2)).let { l += it..it }; i += 3 } else { l += (p.u8(i + 1) shl 8 or p.u8(i + 2))..(p.u8(i + 3) shl 8 or p.u8(i + 4)); i += 5 }
        return r.parts.filter { (k, _) -> l.any { k in it } }.fold(ByteArray(0)) { a, (k, v) -> a + bytes(9, k shr 8, k) + v } }

    // ---- preparing the sound: Audio/Video Distribution Transport Protocol, chapter 8. It offers what every headphone has, SBC. ----
    private fun audio(its: Int, p: ByteArray) { val what = p.u8(1) and 0x3f; if (p.u8(0) and 3 != 0) return; val head = p.u8(0) and 0xf0
        val a: ByteArray? = when (what) { 1 -> bytes(1 shl 2 or (if (set) 2 else 0), 8); 2, 12 -> bytes(1, 0, 7, 6) + SBC; 3 -> { set = true; setup = p.copyOfRange(4, p.size); ByteArray(0) }; 4 -> setup; 5, 6, 7, 9, 11, 13 -> ByteArray(0); 8, 10 -> { set = false; ByteArray(0) }; else -> null }
        send(its, if (a == null) bytes(head or 1, what) else bytes(head or 2, what) + a) }

    // ---- the volume: Audio/Video Remote Control Profile, chapter 6. HarmonyOS sends its sound at full strength and tells headphones how loud to be. ----
    private fun remote(its: Int, p: ByteArray) { if (p.u8(0) and 0x0f != 0 || p.size < 6) return; val head = bytes(p.u8(0) or 2, 0x11, 0x0e)
        fun answer(how: Int, pdu: Int, b: ByteArray) = send(its, head + bytes(how, 0x48, 0, 0, 0x19, 0x58, pdu, 0, 0, b.size) + b)
        when (p.u8(5)) {
            0x30 -> send(its, head + bytes(12, 0xff, 0x30, 7, 0x48, 0, 0x19, 0x58))
            0x31 -> send(its, head + bytes(12, 0xff, 0x31, 7, 0x48, 0xff, 0xff, 0xff))
            0x7c -> send(its, head + bytes(9) + p.copyOfRange(4, p.size))
            0 -> { val pdu = p.u8(9); val first = if (p.size > 13) p.u8(13) else -1; when {
                pdu == 0x10 && first == 2 -> answer(12, pdu, bytes(2, 1, 0, 0x19, 0x58))
                pdu == 0x10 && first == 3 -> answer(12, pdu, bytes(3, 1, LOUDNESS))
                pdu == 0x31 && first == LOUDNESS -> answer(15, pdu, bytes(LOUDNESS, loud))
                pdu == 0x50 && first >= 0 -> { loud = first and 127; radio.loud(loud); answer(9, pdu, bytes(loud)) }
                else -> answer(10, pdu, bytes(1)) } }
            else -> send(its, head + bytes(8) + p.copyOfRange(4, p.size)) } }

    private companion object {
        const val LIST = 1; const val AUDIO = 0x19; const val REMOTE = 0x17; const val LOUDNESS = 13
        val SBC = bytes(0, 0, 0x3f, 0xff, 2, 53) // HarmonyOS takes 44.1 kHz
        val BASE = bytes(0, 0, 0x10, 0, 0x80, 0, 0, 0x80, 0x5f, 0x9b, 0x34, 0xfb)
        /** The volume until HarmonyOS sets one: about the middle. */
        @Volatile var loud = 60
        fun sequence(b: ByteArray) = bytes(0x35, b.size) + b
        fun name(u: Int) = bytes(0x19, u shr 8, u)
        fun number(n: Int) = bytes(9, n shr 8, n)
        class Record(own: Int, classes: List<Int>, service: Int, protocol: Int, version: Int, profile: Int, profileVersion: Int, features: Int) { val names = classes.toSet() + setOf(0x100, protocol, 0x1002, profile)
            val parts = listOf(0 to bytes(10, 0, 1, 0, own), 1 to sequence(classes.map { name(it) }.reduce { a, b -> a + b }), 4 to sequence(sequence(name(0x100) + number(service)) + sequence(name(protocol) + number(version))), 5 to sequence(name(0x1002)), 9 to sequence(sequence(name(profile) + number(profileVersion))), 0x311 to number(features)) }
        /** Headphones: they take sound, have keys, and a volume. */
        val RECORDS = listOf(Record(1, listOf(0x110b), AUDIO, 0x19, 0x103, 0x110d, 0x103, 1), Record(2, listOf(0x110e, 0x110f), REMOTE, 0x17, 0x104, 0x110e, 0x106, 3), Record(3, listOf(0x110c), REMOTE, 0x17, 0x104, 0x110e, 0x106, 2))
    }
}
