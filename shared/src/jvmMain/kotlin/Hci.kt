package droidmony

import java.io.ByteArrayOutputStream
import java.io.EOFException
import java.io.InputStream
import java.security.SecureRandom
import java.util.UUID
import javax.crypto.Cipher
import javax.crypto.spec.SecretKeySpec

/** What the phone's Bluetooth does for the made-up chip. Devices are named by their address, AA:BB:CC:DD:EE:FF. The answers come back through Hci's functions, from any thread. */
interface Radio {
    /** share: how much of the time it shall listen, in percent; 0: not at all. */
    fun scan(share: Int)
    /** Classic devices: found(), and searched() at the end. */
    fun search(on: Boolean)
    fun name(address: String): String?
    fun bonded(address: String): Boolean
    /** Raw advertising data and scan response; null: stop. */
    fun advertise(data: ByteArray?, more: ByteArray)
    /** connected() once its services are known, or gone(). */
    fun connect(address: String, type: Int)
    fun disconnect(address: String)
    fun mtu(address: String, size: Int)
    fun read(address: String, at: Gatt.Place)
    fun write(address: String, at: Gatt.Place, value: ByteArray, answer: Boolean)
    /** 0: off, 1: notifications, 2: indications. written() when it is done. */
    fun listen(address: String, at: Gatt.Place, how: Int)
    fun pair(address: String, classic: Boolean)
    /** Headphones or a loudspeaker. */
    fun sounds(address: String): Boolean
    /** Android's sound goes to it. */
    fun plays(address: String): Boolean
    /** plays() as soon as Android has connected it, or when it takes too long. */
    fun await(address: String)
    /** HarmonyOS' volume for headphones, up to 127. */
    fun loud(volume: Int)
    /** HarmonyOS can be called now: plays() for all that Android's sound goes to. */
    fun ready()
}

/** Little-endian bytes, as Bluetooth writes them. */
internal class Bytes { private val b = ByteArrayOutputStream()
    fun u8(v: Int) = apply { b.write(v) }
    fun u16(v: Int) = apply { b.write(v); b.write(v shr 8) }
    fun u24(v: Int) = apply { u16(v); b.write(v shr 16) }
    fun raw(v: ByteArray) = apply { b.write(v, 0, v.size) }
    fun of(vararg v: Int) = apply { v.forEach { b.write(it) } }
    fun clear() = b.reset()
    fun done(): ByteArray = b.toByteArray() }
internal fun bytes(vararg v: Int) = ByteArray(v.size) { v[it].toByte() }
internal fun ByteArray.u8(at: Int) = this[at].toInt() and 255
internal fun ByteArray.u16(at: Int) = u8(at) or (u8(at + 1) shl 8)

/**
 * A Bluetooth chip that does not exist: HarmonyOS talks HCI with it as with a real one (Bluetooth Core Specification, volume 4 part E), and the phone's own Bluetooth does the work.
 * Android gives an app no packets, only functions. So a connection ends here: the device's services are offered to HarmonyOS again (Gatt), and pairing with HarmonyOS happens when Android has paired with the device (Pairing).
 * Classic devices can be found and paired (Classic); Android uses them, and HarmonyOS' sound reaches them through the phone.
 */
class Hci(private val radio: Radio, private val name: String, private val own: String, private val log: (String) -> Unit = {}, private val out: (ByteArray) -> Unit) {
    private class Link(val handle: Int, val address: String, val type: Int, val gatt: Gatt) { val pairing = Pairing(); var rest = ByteArray(0); var encrypted = false }
    private val links = HashMap<String, Link>()
    private val lines = HashMap<String, Classic>()
    private val called = HashSet<String>()
    private val seen = HashMap<String, Int>()
    private val types = HashMap<String, Int>()
    private val rssi = HashMap<String, Int>()
    private val accept = LinkedHashSet<String>()
    private val waiting = LinkedHashSet<String>()
    private val random = SecureRandom()
    private val unknown = HashSet<Int>()
    private var handles = 0
    private var leMask = 0L; private var inquiry = false; private var inquiryMode = 0; private var scanning = false; private var once = false; private var active = false; private var share = 100; private var listed = false
    private var localName = ByteArray(248); private var classOf = bytes(0x0c, 0x02, 0x5a); private var hostLe = 0; private var hostPairing = 0; private var open = false
    private var ownRandom = ByteArray(6); private var ownType = 0
    private var advert = ByteArray(0); private var answer = ByteArray(0); private var advertising = false

    init { name.toByteArray().let { it.copyInto(localName, 0, 0, minOf(it.size, 247)) } }

    /** Reads what HarmonyOS sends until the stream ends. */
    fun run(i: InputStream) { try { while (true) { val type = i.read(); if (type < 0) return
        when (type) {
            1 -> { val h = exact(i, 3); command(h.u16(0), exact(i, h.u8(2))) }
            2 -> { val h = exact(i, 4); acl(h.u16(0), exact(i, h.u16(2))) }
            3 -> { val h = exact(i, 3); exact(i, h.u8(2)) }
            5 -> { val h = exact(i, 4); exact(i, h.u16(2) and 0x3fff) }
            else -> { log("no HCI packet: $type"); return } } } } catch (_: EOFException) { } finally { end() } }
    private fun exact(i: InputStream, n: Int): ByteArray { val b = ByteArray(n); var p = 0; while (p < n) { val k = i.read(b, p, n - p); if (k < 0) throw EOFException(); p += k }; return b }

    @Synchronized private fun end() { if (scanning) radio.scan(0); if (inquiry) radio.search(false); if (advertising) radio.advertise(null, answer); (links.keys + waiting).forEach { radio.disconnect(it) }; links.clear(); lines.clear(); called.clear(); waiting.clear(); accept.clear(); seen.clear(); scanning = false; inquiry = false; advertising = false; open = false }

    // ---- to HarmonyOS ----
    private fun event(code: Int, b: ByteArray) = out(Bytes().of(4, code, b.size).raw(b).done())
    private fun complete(op: Int, b: ByteArray) = event(0x0e, Bytes().u8(1).u16(op).raw(b).done())
    private fun status(op: Int, s: Int = 0) = event(0x0f, Bytes().of(s, 1).u16(op).done())
    private fun le(code: Int, b: ByteArray) = event(0x3e, Bytes().u8(code).raw(b).done())
    private fun send(l: Link, channel: Int, b: ByteArray) = send(l.handle, channel, b)
    private fun send(handle: Int, channel: Int, b: ByteArray) { val whole = Bytes().u16(b.size).u16(channel).raw(b).done(); var p = 0
        while (p < whole.size) { val n = minOf(PIECE, whole.size - p); out(Bytes().u8(2).u16(handle or (if (p == 0) 0x2000 else 0x1000)).u16(n).raw(whole.copyOfRange(p, p + n)).done()); p += n } }

    // ---- commands ----
    @Synchronized private fun command(op: Int, b: ByteArray) { try { answerTo(op, b) } catch (e: IndexOutOfBoundsException) { complete(op, bytes(0x12)) } }
    private fun answerTo(op: Int, b: ByteArray) { when (op) {
        // finding classic devices
        0x0401 -> { status(op); inquiry = true; radio.search(true) }
        0x0402 -> { if (inquiry) { inquiry = false; radio.search(false) }; complete(op, OK) }
        0x0419 -> { status(op); val n = radio.name(text(b, 0)); val t = ByteArray(248); n?.toByteArray()?.let { it.copyInto(t, 0, 0, minOf(it.size, 247)) }; event(0x07, Bytes().u8(if (n == null) NO_ANSWER else 0).raw(b.copyOf(6)).raw(t).done()) }
        0x0405 -> { status(op); val a = text(b, 0); val h = line(a).handle; event(0x03, Bytes().u8(0).u16(h).raw(b.copyOf(6)).of(1, 0).done()) }
        0x0409, 0x040a -> { val l = lines[text(b, 0)]; if (l == null) status(op, UNKNOWN_LINK) else { status(op); if (op == 0x040a) lines -= l.address; event(0x03, Bytes().u8(if (op == 0x0409) 0 else b.u8(6)).u16(l.handle).raw(b.copyOf(6)).of(1, 0).done()); if (op == 0x0409) l.prove(true) } }
        0x0c1a -> { complete(op, OK); open = b.u8(0) and 2 != 0; if (open) radio.ready() }
        0x040b, 0x040c, 0x042b, 0x042c, 0x042d -> { val l = lines[text(b, 0)]; complete(op, Bytes().u8(if (l == null) UNKNOWN_LINK else 0).raw(b.copyOf(6)).done()); when (op) { 0x040b -> l?.key(true); 0x040c -> l?.key(false); 0x042b -> l?.abilities(b.u8(8)); else -> l?.agreed(op == 0x042c) } }
        0x0411, 0x0413, 0x041b, 0x041c, 0x041f, 0x040f, 0x0803, 0x0804 -> { val l = line(b.u16(0)); if (l == null) status(op, UNKNOWN_LINK) else { status(op); val h = Bytes().u8(0).u16(l.handle); when (op) {
            0x0411 -> l.prove()
            0x0413 -> event(0x08, h.u8(b.u8(2)).done())
            0x041b -> event(0x0b, h.raw(FEATURES).done())
            0x041c -> event(0x23, h.of(b.u8(2), 1).raw(if (b.u8(2) == 0) FEATURES else ByteArray(8).also { it[0] = 1 }).done())
            0x041f -> event(0x1c, h.u16(0).done())
            0x040f -> event(0x1d, h.u16(b.u16(2)).done())
            else -> event(0x14, h.u8(if (op == 0x0803) 2 else 0).u16(if (op == 0x0803) b.u16(2) else 0).done()) } } }
        0x0809, 0x080c, 0x0811, 0x1408 -> complete(op, Bytes().u8(if (line(b.u16(0)) == null) UNKNOWN_LINK else 0).u16(b.u16(0)).raw(when (op) { 0x0809 -> bytes(0); 0x080c -> bytes(0, 0); 0x1408 -> bytes(16); else -> ByteArray(0) }).done())
        0x080b -> { status(op); event(0x12, Bytes().u8(if (text(b, 0) in lines) 0 else UNKNOWN_LINK).raw(b.copyOf(7)).done()) }
        0x0408, 0x040d, 0x040e, 0x041a, 0x042e, 0x042f, 0x0430, 0x0433, 0x0434 -> complete(op, Bytes().u8(UNKNOWN_LINK).raw(b.copyOf(6)).done())
        0x0406 -> { val l = link(b.u16(0)); val k = line(b.u16(0)); if (k != null) { status(op); hang(k, 0x16) } else if (l == null) status(op, UNKNOWN_LINK) else { status(op); radio.disconnect(l.address); drop(l, 0x16) } }
        0x041d -> { status(op); event(0x0c, Bytes().u8(if (whose(b.u16(0)) == null) UNKNOWN_LINK else 0).u16(b.u16(0)).u8(VERSION).u16(NOBODY).u16(0).done()) }
        // the chip itself
        0x0c03 -> { end(); leMask = 0x1f; inquiryMode = 0; complete(op, OK) }
        0x0c13 -> { localName = b.copyOf(248); complete(op, OK) }
        0x0c14 -> complete(op, OK + localName)
        0x0c23 -> complete(op, OK + classOf)
        0x0c24 -> { classOf = b.copyOf(3); complete(op, OK) }
        0x0c35 -> { } // HarmonyOS has taken packets: the only command without an answer
        0x0c45 -> { inquiryMode = b.u8(0); complete(op, OK) }
        0x0c56 -> { hostPairing = b.u8(0); complete(op, OK) }
        0x0c6d -> { hostLe = b.u8(0); complete(op, OK) }
        0x0c2d, 0x1405 -> { val a = whose(b.u16(0)); complete(op, Bytes().u8(if (a == null) UNKNOWN_LINK else 0).u16(b.u16(0)).u8(if (op == 0x1405) rssi[a] ?: -60 else 0).done()) }
        0x0c37, 0x0c28, 0x080d -> complete(op, OK + b.copyOf(2))
        0x1001 -> complete(op, Bytes().of(0, VERSION).u16(0).u8(VERSION).u16(NOBODY).u16(0).done())
        0x1002 -> complete(op, OK + COMMANDS)
        0x1003 -> complete(op, OK + FEATURES)
        0x1004 -> { val p = b.u8(0); complete(op, Bytes().of(0, p, 1).raw(if (p == 0) FEATURES else if (p == 1) bytes(hostPairing or (hostLe shl 1), 0, 0, 0, 0, 0, 0, 0) else ByteArray(8)).done()) }
        0x1005 -> complete(op, Bytes().u8(0).u16(1021).u8(64).u16(8).u16(8).done())
        0x1009 -> complete(op, OK + raw(own))
        0x100b -> complete(op, bytes(0, 0, 0))
        // Bluetooth LE
        0x2001 -> { leMask = (0..7).fold(0L) { a, i -> a or (b.u8(i).toLong() shl 8 * i) }; complete(op, OK) }
        0x2002 -> complete(op, Bytes().u8(0).u16(PIECE).u8(16).done())
        0x2003 -> complete(op, OK + LE_FEATURES)
        0x2005 -> { ownRandom = b.copyOf(6); complete(op, OK) }
        0x2006 -> complete(op, OK)
        0x2007 -> complete(op, bytes(0, 0))
        0x2008 -> { advert = b.copyOfRange(1, 1 + b.u8(0)); complete(op, OK); if (advertising) radio.advertise(advert, answer) }
        0x2009 -> { answer = b.copyOfRange(1, 1 + b.u8(0)); complete(op, OK); if (advertising) radio.advertise(advert, answer) }
        0x200a -> { val on = b.u8(0) != 0; complete(op, OK); if (on || advertising) radio.advertise(if (on) advert else null, answer); advertising = on }
        0x200b -> { active = b.u8(0) != 0; share = (100 * b.u16(3) / maxOf(1, b.u16(1))).coerceIn(1, 100); listed = b.u8(6) and 1 != 0; complete(op, OK) }
        0x200c -> { val on = b.u8(0) != 0; once = b.u8(1) != 0; seen.clear(); complete(op, OK); if (on || scanning) { scanning = on; radio.scan(if (on) share else 0) } }
        0x200d -> { status(op); ownType = b.u8(12); val to = if (b.u8(4) != 0) accept.toList() else listOf(text(b, 6).also { types[it] = b.u8(5) }); for (a in to) if (a !in links && waiting.add(a)) radio.connect(a, types[a] ?: 1) }
        0x200e -> if (waiting.isEmpty()) complete(op, bytes(0x0c)) else { complete(op, OK); val a = waiting.first(); waiting.forEach { radio.disconnect(it) }; waiting.clear(); joined(2, 0, a) }
        0x200f -> complete(op, bytes(0, 32))
        0x2010 -> { accept.clear(); complete(op, OK) }
        0x2011 -> { text(b, 1).let { accept += it; types[it] = b.u8(0) }; complete(op, OK) }
        0x2012 -> { accept -= text(b, 1); complete(op, OK) }
        0x2013 -> { val l = link(b.u16(0)); if (l == null) status(op, UNKNOWN_LINK) else { status(op); le(3, Bytes().u8(0).u16(l.handle).u16(b.u16(4)).u16(b.u16(6)).u16(b.u16(8)).done()) } }
        0x2015 -> complete(op, OK + b.copyOf(2) + bytes(255, 255, 255, 255, 31))
        0x2016 -> { val l = link(b.u16(0)); if (l == null) status(op, UNKNOWN_LINK) else { status(op); le(4, Bytes().u8(0).u16(l.handle).raw(LE_FEATURES).done()) } }
        0x2017 -> complete(op, OK + Pairing.aes(b.copyOf(16).reversedArray(), b.copyOfRange(16, 32).reversedArray()).reversedArray())
        0x2018 -> complete(op, OK + ByteArray(8).also { random.nextBytes(it) })
        0x2019 -> { val l = link(b.u16(0)); if (l == null) status(op, UNKNOWN_LINK) else { status(op); encrypt(l, b.copyOfRange(2, 10), b.u16(10), b.copyOfRange(12, 28)) } }
        0x201c -> complete(op, OK + bytes(255, 255, 255, 255, 255, 3, 0, 0))
        0x2022 -> complete(op, OK + b.copyOf(2))
        0x2023 -> complete(op, Bytes().u8(0).u16(PIECE).u16(2120).done())
        0x202f -> complete(op, Bytes().u8(0).u16(PIECE).u16(2120).u16(PIECE).u16(2120).done())
        // Android's additions, which HarmonyOS counts on: without them an app cannot search for certain devices only
        0xfd53 -> complete(op, Bytes().of(0, 0, 0).u16(0).of(0, 1, FILTERS, 0).u16(0x60).u16(0).of(0, 0).done())
        0xfd57 -> complete(op, when (val k = b.u8(0)) { 0 -> bytes(0, k, b.u8(1)); in 1..9 -> bytes(0, k, b.u8(1), FILTERS); else -> bytes(1, k) }) // every device is reported; HarmonyOS looks at its filters itself
        else -> if (op in PLAIN || READS[op] != null) complete(op, OK + (READS[op] ?: ByteArray(0))) else { if (unknown.add(op)) log("HCI command %04x is not known (%d bytes)".format(op, b.size)); complete(op, bytes(1)) } } }

    // ---- from the phone ----
    /** A BLE device: its advertising data, with the scan response behind it. type: 0 public, 1 random address. */
    @Synchronized fun advertised(address: String, type: Int, connectable: Boolean, data: ByteArray, strength: Int) {
        rssi[address] = strength; types[address] = type; if (!scanning || listed && address !in accept || once && seen.put(address, data.contentHashCode()) == data.contentHashCode()) return
        val (a, b) = halves(data); report(if (connectable) 0 else if (b.isEmpty()) 3 else 2, address, type, a, strength); if (b.isNotEmpty() || active && connectable) report(4, address, type, b, strength) } // while it asks for more, HarmonyOS waits for the answer, even for an empty one
    private fun report(kind: Int, address: String, type: Int, data: ByteArray, strength: Int) = le(2, Bytes().of(1, kind, type).raw(raw(address)).u8(data.size).raw(data).u8(strength).done())
    @Synchronized fun found(address: String, classOf: Int, name: String?, strength: Int) { if (!inquiry) return; rssi[address] = strength; val b = Bytes().u8(1).raw(raw(address))
        when (inquiryMode) {
            0 -> event(0x02, b.of(1, 0, 0).u24(classOf).u16(0).done())
            1 -> event(0x22, b.of(1, 0).u24(classOf).u16(0).u8(strength).done())
            else -> { val e = ByteArray(240); name?.toByteArray()?.let { it.copyOf(minOf(it.size, 238)) }?.let { e[0] = (it.size + 1).toByte(); e[1] = 9; it.copyInto(e, 2) }; event(0x2f, b.of(1, 0).u24(classOf).u16(0).u8(strength).raw(e).done()) } } }
    @Synchronized fun searched() { if (inquiry) { inquiry = false; event(0x01, OK) } }
    @Synchronized fun connected(address: String, services: List<Gatt.Service>) { if (!waiting.remove(address)) { if (address !in links) radio.disconnect(address); return }
        waiting.forEach { radio.disconnect(it) }; waiting.clear(); val h = number(); val type = types[address] ?: 1; lateinit var l: Link
        l = Link(h, address, type, Gatt(services, address, radio) { send(l, ATT, it) }); links[address] = l; joined(0, l.handle, address) }
    private fun joined(status: Int, handle: Int, address: String) { val full = leMask and 0x200 != 0L; val b = Bytes().u8(status).u16(handle).of(0, types[address] ?: 1).raw(raw(address)); if (full) b.raw(ByteArray(12)); le(if (full) 10 else 1, b.u16(24).u16(0).u16(500).u8(0).done()) }
    /** A connection has ended or was never made. */
    @Synchronized fun gone(address: String) { links[address]?.let { drop(it, 0x08) }; if (waiting.remove(address) && waiting.isEmpty()) joined(0x3e, 0, address) }
    private fun drop(l: Link, why: Int) { links.remove(l.address); event(0x05, Bytes().u8(0).u16(l.handle).u8(why).done()) }
    private fun gatt(address: String, f: Gatt.() -> Unit) { links[address]?.gatt?.f() }
    @Synchronized fun sized(address: String, mtu: Int) = gatt(address) { sized(mtu) }
    @Synchronized fun value(address: String, status: Int, value: ByteArray) = gatt(address) { value(status, value) }
    @Synchronized fun written(address: String, status: Int) = gatt(address) { written(status) }
    @Synchronized fun changed(address: String, at: Gatt.Place, value: ByteArray) = gatt(address) { changed(at, value) }
    @Synchronized fun paired(address: String, ok: Boolean) { lines[address]?.paired(ok); val l = links[address] ?: return; l.pairing.allowed(ok)?.let { send(l, SMP, it) } }

    /** Android's sound goes to this device, or no longer does. HarmonyOS hears of it once; whom it sends away stays away. */
    @Synchronized fun plays(address: String, classOf: Int, on: Boolean) { val l = lines[address]; if (!on) called -= address; if (l != null) { if (on) called += address; l.plays(on) } else if (on && open && called.add(address)) { line(address); event(0x04, Bytes().raw(raw(address)).u24(classOf).u8(1).done()) } }
    private fun line(address: String): Classic { val h = number(); lateinit var l: Classic; l = Classic(h, address, radio.sounds(address), radio, ::event, { c, d -> send(h, c, d) }) { hang(l, it) }; lines[address] = l; return l }
    private fun hang(l: Classic, why: Int) { lines -= l.address; event(0x05, Bytes().u8(0).u16(l.handle).u8(why).done()) }

    // ---- data ----
    private fun link(handle: Int) = links.values.firstOrNull { it.handle == handle and 0xfff }
    private fun line(handle: Int) = lines.values.firstOrNull { it.handle == handle and 0xfff }
    private fun whose(handle: Int) = link(handle)?.address ?: line(handle)?.address
    private fun number(): Int { do handles = handles % 0xe00 + 1 while (whose(handles) != null); return handles }
    @Synchronized private fun acl(head: Int, b: ByteArray) { event(0x13, Bytes().u8(1).u16(head and 0xfff).u16(1).done()); try { line(head)?.let { it.data(head shr 12 and 3 != 1, b); return } } catch (_: IndexOutOfBoundsException) { log("a packet that is too short"); return }; val l = link(head) ?: return
        l.rest = if (head shr 12 and 3 == 1) l.rest + b else b; if (l.rest.size < 4 || l.rest.size < 4 + l.rest.u16(0)) return
        val p = l.rest.copyOfRange(4, 4 + l.rest.u16(0)); val channel = l.rest.u16(2); l.rest = ByteArray(0); if (p.isEmpty()) return
        try { when (channel) {
            ATT -> l.gatt.ask(p)
            SMP -> l.pairing.take(p, if (ownType and 1 != 0) ownRandom else raw(own), ownType and 1, raw(l.address), l.type)?.let { a -> if (a === Pairing.ASK) { if (radio.bonded(l.address)) paired(l.address, true) else radio.pair(l.address, false) } else send(l, SMP, a) }
            5 -> if (p.u8(0) != 1) send(l, 5, bytes(1, p.u8(1), 2, 0, 0, 0)) } } catch (_: IndexOutOfBoundsException) { log("a packet that is too short") } }
    private fun encrypt(l: Link, rand: ByteArray, ediv: Int, key: ByteArray) { val fresh = ediv == 0 && rand.all { it.toInt() == 0 }; val ok = if (fresh) l.pairing.short(key) else radio.bonded(l.address)
        event(if (l.encrypted) 0x30 else 0x08, Bytes().u8(if (ok) 0 else 6).u16(l.handle).also { if (!l.encrypted) it.u8(if (ok) 1 else 0) }.done()); if (ok) { l.encrypted = true; if (fresh) l.pairing.keys().forEach { send(l, SMP, it) } } }

    companion object {
        private const val VERSION = 9 // Bluetooth 5.0
        private const val NOBODY = 0xffff // the number of no manufacturer
        private const val FILTERS = 32; private const val PIECE = 251; private const val ATT = 4; private const val SMP = 6
        private const val NO_ANSWER = 4; private const val UNKNOWN_LINK = 2
        private val OK = bytes(0)
        private val FEATURES = bytes(0xff, 0xfe, 0x8f, 0xfe, 0xd8, 0x3f, 0x5b, 0x87)
        private val LE_FEATURES = bytes(0x21, 0, 0, 0, 0, 0, 0, 0) // encryption, long packets
        private val COMMANDS = ByteArray(64).also { m -> for ((o, v) in listOf(0 to 0x2b, 2 to 0x88, 5 to 0xc0, 6 to 0x01, 7 to 0x0c, 9 to 0x80, 10 to 0x0c, 12 to 0x10, 14 to 0xe8, 15 to 0x22, 17 to 0xc8, 18 to 0x01, 22 to 0x04, 24 to 0x60, 25 to 0xf7, 26 to 0xff, 27 to 0xff, 28 to 0x08, 33 to 0xc0, 35 to 0x08)) m[o] = v.toByte() }
        /** Settings that only need an "understood". */
        private val PLAIN = setOf(0x0403, 0x0404, 0x080f, 0x0c01, 0x0c05, 0x0c12, 0x0c16, 0x0c18, 0x0c1c, 0x0c1e, 0x0c20, 0x0c22, 0x0c26, 0x0c2f, 0x0c31, 0x0c33, 0x0c3a, 0x0c3f, 0x0c43, 0x0c47, 0x0c52, 0x0c59, 0x0c5b, 0x0c63, 0x0c7a, 0x0c7c, 0x0c84, 0x2014, 0x2024)
        private val READS = mapOf(0x080e to bytes(0, 0), 0x0c15 to bytes(0, 0x20), 0x0c17 to bytes(0, 0x20), 0x0c19 to bytes(0), 0x0c1b to bytes(0, 8, 0x12, 0), 0x0c1d to bytes(0, 0x10, 0x12, 0), 0x0c38 to bytes(1), 0x0c39 to bytes(1, 0x33, 0x8b, 0x9e), 0x0c42 to bytes(0), 0x0c44 to bytes(0), 0x0c46 to bytes(0), 0x0c25 to bytes(0x60, 0), 0x0c58 to bytes(0), 0x0c5a to bytes(0), 0x0c6c to bytes(1, 0), 0x0c79 to bytes(0), 0x100a to bytes(0))

        internal fun raw(address: String) = ByteArray(6) { address.substring(15 - 3 * it, 17 - 3 * it).toInt(16).toByte() }
        internal fun text(b: ByteArray, at: Int) = (5 downTo 0).joinToString(":") { "%02X".format(b.u8(at + it)) }
        /** Android gives an advertisement and its scan response as one; HarmonyOS wants them apart, 31 bytes each. What does not fit is left out. */
        internal fun halves(d: ByteArray): Pair<ByteArray, ByteArray> { val h = arrayOf(Bytes(), Bytes()); val n = IntArray(2); var p = 0
            while (p < d.size) { val k = d.u8(p) + 1; if (k == 1 || p + k > d.size) break; val i = if (n[1] == 0 && n[0] + k <= 31) 0 else 1; if (n[i] + k <= 31) { h[i].raw(d.copyOfRange(p, p + k)); n[i] += k }; p += k }
            return h[0].done() to h[1].done() }
    }
}

/** A connected device's services, offered to HarmonyOS over the attribute protocol (volume 3 part F and G). One request at a time, as the protocol has it. */
class Gatt(services: List<Service>, private val address: String, private val radio: Radio, private val out: (ByteArray) -> Unit) {
    class Service(val id: UUID, val characteristics: List<Characteristic>)
    class Characteristic(val id: UUID, val properties: Int, val descriptors: List<UUID>)
    /** Numbers in the lists above; descriptor -1: the characteristic's value. */
    data class Place(val service: Int, val characteristic: Int, val descriptor: Int = -1)
    private class Entry(val handle: Int, val type: ByteArray, val value: ByteArray?, val at: Place?, var end: Int = handle)
    private val table = ArrayList<Entry>()
    private val listening = HashMap<Place, Int>()
    private var mtu = 23; private var asked: ((Int, ByteArray) -> Unit)? = null; private var last: Pair<Int, ByteArray>? = null
    private val prepared = Bytes(); private var preparedFor = 0

    init { var h = 0; services.forEachIndexed { s, v -> val first = Entry(++h, SERVICE, short(v.id), null); table += first
        v.characteristics.forEachIndexed { c, x -> val d = ++h; table += Entry(d, CHARACTERISTIC, Bytes().u8(x.properties).u16(d + 1).raw(short(x.id)).done(), null); table += Entry(++h, short(x.id), null, Place(s, c)); x.descriptors.forEachIndexed { k, y -> table += Entry(++h, short(y), null, Place(s, c, k)) } }
        first.end = h }; table.lastOrNull { it.type === SERVICE }?.end = 0xffff }

    private fun error(op: Int, handle: Int, code: Int) = out(Bytes().of(1, op).u16(handle).u8(code).done())
    private fun code(status: Int) = if (status in 1..0x13 || status in 0x80..0x9f || status in 0xe0..0xff) status else 0x0e
    private fun entry(handle: Int) = table.getOrNull(handle - 1)

    fun ask(b: ByteArray) { val op = b.u8(0); when (op) {
        0x02 -> { val n = b.u16(1); asked = { status, v -> val m = if (status == 0) maxOf(23, v.u16(0)) else 23; out(Bytes().u8(3).u16(m).done()); mtu = minOf(m, maxOf(23, n)) }; radio.mtu(address, n.coerceIn(23, 517)) }
        0x04 -> { val l = range(b, op) ?: return; if (l.isEmpty()) return error(op, b.u16(1), NONE); val size = l[0].type.size; many(0x05, 2 + size, l.takeWhile { it.type.size == size }, { it.u8(if (size == 2) 1 else 2) }) { Bytes().u16(it.handle).raw(it.type).done() } }
        0x06 -> { val l = range(b, op) ?: return; val v = b.copyOfRange(7, b.size); val hit = if (b.u16(5) == 0x2800) l.filter { it.type === SERVICE && it.value.contentEquals(v) } else emptyList(); if (hit.isEmpty()) error(op, b.u16(1), NONE) else many(0x07, 4, hit, {}) { Bytes().u16(it.handle).u16(it.end).done() } }
        0x08, 0x10 -> { val l = range(b, op) ?: return; val type = b.copyOfRange(5, b.size); val hit = l.filter { it.type.contentEquals(type) }; if (hit.isEmpty()) return error(op, b.u16(1), NONE)
            val v = hit[0].value; if (v == null) { if (op == 0x10) error(op, b.u16(1), 0x10) else read(op, hit[0]) { x -> val k = minOf(x.size, mtu - 4, 253); Bytes().of(9, k + 2).u16(hit[0].handle).raw(x.copyOf(k)).done() } }
            else { val group = op == 0x10; val size = v.size + if (group) 4 else 2; many(op + 1, size, hit.takeWhile { it.value?.size == v.size }, { it.u8(size) }) { Bytes().u16(it.handle).also { o -> if (group) o.u16(it.end) }.raw(it.value!!).done() } } }
        0x0a -> { val e = entry(b.u16(1)) ?: return error(op, b.u16(1), 1); read(op, e) { x -> last = e.handle to x; bytes(0x0b) + x.copyOf(minOf(x.size, mtu - 1)) } }
        0x0c -> { val e = entry(b.u16(1)) ?: return error(op, b.u16(1), 1); val at = b.u16(3); val part = { x: ByteArray -> bytes(0x0d) + x.copyOfRange(at, minOf(x.size, at + mtu - 1)) }; val had = last?.takeIf { it.first == e.handle }?.second
            if (had != null) { if (at > had.size) error(op, e.handle, 7) else out(part(had)) } else read(op, e) { x -> last = e.handle to x; if (at > x.size) Bytes().of(1, op).u16(e.handle).u8(7).done() else part(x) } }
        0x12 -> write(op, b.u16(1), b.copyOfRange(3, b.size), bytes(0x13))
        0x52 -> entry(b.u16(1))?.at?.let { radio.write(address, it, b.copyOfRange(3, b.size), false) }
        0x16 -> { if (entry(b.u16(1))?.at == null) return error(op, b.u16(1), 3); preparedFor = b.u16(1); prepared.raw(b.copyOfRange(5, b.size)); out(bytes(0x17) + b.copyOfRange(1, b.size)) }
        0x18 -> { val v = prepared.done(); prepared.clear(); if (b.u8(1) == 0 || v.isEmpty()) out(bytes(0x19)) else write(op, preparedFor, v, bytes(0x19)) }
        0x1e, 0xd2 -> { } // a confirmation: Android has sent its own
        else -> if (op and 0x40 == 0) error(op, 0, 6) } }

    private fun range(b: ByteArray, op: Int): List<Entry>? { val from = b.u16(1); val to = b.u16(3); if (from == 0 || from > to) { error(op, from, 1); return null }; return table.subList(minOf(from - 1, table.size), minOf(to, table.size)) }
    private fun many(op: Int, size: Int, l: List<Entry>, head: (Bytes) -> Unit, one: (Entry) -> ByteArray) { val b = Bytes().u8(op); head(b); val start = b.done().size; l.take(maxOf(1, (mtu - start) / size)).forEach { b.raw(one(it)) }; out(b.done()) }
    private fun read(op: Int, e: Entry, answer: (ByteArray) -> ByteArray) { val at = e.at; if (at == null) return out(answer(e.value!!)); asked = { s, v -> if (s == 0) out(answer(v)) else error(op, e.handle, code(s)) }; radio.read(address, at) }
    private fun write(op: Int, handle: Int, v: ByteArray, answer: ByteArray) { val e = entry(handle) ?: return error(op, handle, 1); val at = e.at ?: return error(op, handle, 3); last = null
        asked = { s, _ -> if (s == 0) out(answer) else error(op, handle, code(s)) }
        if (at.descriptor >= 0 && e.type.contentEquals(SWITCH) && v.isNotEmpty()) { val how = v.u8(0) and 3; listening[at.copy(descriptor = -1)] = how; radio.listen(address, at, how) } else radio.write(address, at, v, true) }

    private fun answered(status: Int, v: ByteArray) { val f = asked; asked = null; f?.invoke(status, v) }
    fun sized(mtu: Int) = answered(0, Bytes().u16(mtu).done())
    fun value(status: Int, v: ByteArray) = answered(status, v)
    fun written(status: Int) = answered(status, ByteArray(0))
    fun changed(at: Place, v: ByteArray) { val how = listening[at] ?: 0; if (how == 0) return; val e = table.firstOrNull { it.at == at } ?: return; last = null; out(Bytes().u8(if (how and 1 != 0) 0x1b else 0x1d).u16(e.handle).raw(v.copyOf(minOf(v.size, mtu - 3))).done()) }

    companion object {
        private val SERVICE = bytes(0x00, 0x28); private val CHARACTERISTIC = bytes(0x03, 0x28); private val SWITCH = bytes(0x02, 0x29)
        private const val NONE = 0x0a
        /** Two bytes for the numbers of the standard, else sixteen. */
        internal fun short(id: UUID): ByteArray { val m = id.mostSignificantBits; val l = id.leastSignificantBits
            return if (l == -0x7fffff7fa064cb05L && m and 0xffff0000ffffffffuL.toLong() == 0x1000L) Bytes().u16((m ushr 32).toInt()).done() else ByteArray(16) { ((if (it < 8) l ushr 8 * it else m ushr 8 * (it - 8)) and 255).toByte() } }
    }
}

/**
 * HarmonyOS' own pairing with the device (volume 3 part H, LE legacy pairing without a number), answered when Android has paired: the key HarmonyOS keeps is for its connection to this chip only.
 * What goes through the air is protected by Android's pairing.
 */
internal class Pairing { private var request = ByteArray(0); private var response = ByteArray(0); private var confirm = ByteArray(0); private var key = ByteArray(0); private val mine = ByteArray(16).also { SecureRandom().nextBytes(it) }
    /** An answer, null for none, or ASK: Android has to pair first. */
    fun take(b: ByteArray, from: ByteArray, fromType: Int, to: ByteArray, toType: Int): ByteArray? = when (b.u8(0)) {
        1 -> { request = b.copyOf(7); ASK }
        3 -> { confirm = b.copyOfRange(1, 17); bytes(3) + confirmation(mine, from, fromType, to, toType) }
        4 -> { val r = b.copyOfRange(1, 17); if (!confirmation(r, from, fromType, to, toType).contentEquals(confirm)) bytes(5, 4) else { key = s1(ByteArray(16), mine.reversedArray(), r.reversedArray()).reversedArray(); bytes(4) + mine } }
        0x0c, 0x0d -> bytes(5, 7)
        else -> null }
    fun allowed(ok: Boolean): ByteArray? { if (request.isEmpty()) return null; if (!ok) { request = ByteArray(0); return bytes(5, 8) }; response = bytes(2, 3, 0, 1, 16, 0, request.u8(6) and 1); return response }
    private fun confirmation(r: ByteArray, from: ByteArray, fromType: Int, to: ByteArray, toType: Int) = c1(ByteArray(16), r.reversedArray(), request.reversedArray(), response.reversedArray(), fromType, toType, from.reversedArray(), to.reversedArray()).reversedArray()
    fun short(k: ByteArray) = key.isNotEmpty() && k.contentEquals(key)
    /** The key for the next connections. */
    fun keys(): List<ByteArray> { if (response.isEmpty() || response.u8(6) == 0) return emptyList(); val r = ByteArray(26).also { SecureRandom().nextBytes(it) }; r[16] = (r.u8(16) or 1).toByte(); request = ByteArray(0); return listOf(bytes(6) + r.copyOf(16), bytes(7) + r.copyOfRange(16, 26)) }

    companion object { val ASK = ByteArray(0)
        fun aes(key: ByteArray, b: ByteArray): ByteArray = Cipher.getInstance("AES/ECB/NoPadding").run { init(Cipher.ENCRYPT_MODE, SecretKeySpec(key, "AES")); doFinal(b) }
        private fun xor(a: ByteArray, b: ByteArray) = ByteArray(16) { (a.u8(it) xor b.u8(it)).toByte() }
        // the functions of the specification, most significant byte first
        fun c1(k: ByteArray, r: ByteArray, request: ByteArray, response: ByteArray, iat: Int, rat: Int, ia: ByteArray, ra: ByteArray) = aes(k, xor(aes(k, xor(r, response + request + bytes(rat, iat))), ByteArray(4) + ia + ra))
        fun s1(k: ByteArray, r1: ByteArray, r2: ByteArray) = aes(k, r1.copyOfRange(8, 16) + r2.copyOfRange(8, 16)) }
}
