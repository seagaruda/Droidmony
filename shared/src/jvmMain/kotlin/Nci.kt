package droidmony

import java.io.EOFException
import java.io.InputStream

/** What the phone's NFC does for the made-up chip. The answers come back through Nci's functions, from any thread. */
interface Tags {
    /** Looks for tags of these kinds (Nci.A, B, F, V); 0: for none. A tag that is still there is found again. */
    fun look(kinds: Int)
    /** answered() when it is done. */
    fun send(b: ByteArray)
    /** here() with whether the tag is still there. */
    fun ask()
}

/**
 * An NFC chip that does not exist: HarmonyOS talks NCI with it as with a real one (NFC Forum, NFC Controller Interface 2.0), and the phone's own NFC reads the tags.
 * Only reading and writing tags: Android has no way for an app to pass on card emulation as a whole, and the secure element stays closed to it.
 */
class Nci(private val tags: Tags, private val log: (String) -> Unit = {}, private val out: (ByteArray) -> Unit) {
    /** id: its number; a: the two bytes ATQA; sak; more: the historical bytes (A) or the answer to ATTRIB (B); answer: SENSB_RES or SENSF_RES without its first byte; flag, family: of a V tag. apdu: it understands ISO-DEP. */
    class Tag(val kind: Int, val id: ByteArray, val a: ByteArray = ByteArray(2), val sak: Int = 0, val apdu: Boolean = false, val more: ByteArray = ByteArray(0), val answer: ByteArray = ByteArray(0), val flag: Int = 0, val family: Int = 0)
    private enum class State { IDLE, LOOKING, ACTIVE, ASLEEP }
    private var state = State.IDLE; private var tag: Tag? = null; private var kinds = 0; private var protocol = 0; private var frame = false; private var rest = ByteArray(0)
    private val config = HashMap<Int, ByteArray>(); private val unknown = HashSet<Int>(); private var asked: ((Boolean) -> Unit)? = null; private var answer: ((ByteArray?) -> Unit)? = null

    fun run(i: InputStream) { try { while (true) { val h = exact(i, 3) ?: return; val b = exact(i, h.u8(2)) ?: return; take(h.u8(0), h.u8(1), b) } } catch (_: EOFException) { } finally { synchronized(this) { stop(); config.clear() } } }
    private fun exact(i: InputStream, n: Int): ByteArray? { val b = ByteArray(n); var p = 0; while (p < n) { val k = i.read(b, p, n - p); if (k < 0) return null; p += k }; return b }

    private fun stop() { if (state != State.IDLE) tags.look(0); rest(State.IDLE); tag = null }
    private fun rest(s: State) { state = s; rest = ByteArray(0); asked = null; answer = null }
    private fun reply(g: Int, o: Int, b: ByteArray = bytes(0)) { if (b.size > 255) { log("NCI reply %x %02x too large (%d)".format(g, o, b.size)); out(Bytes().of(0x40 or g, o, 1, 9).done()); return }; out(Bytes().of(0x40 or g, o, b.size).raw(b).done()) }
    private fun tell(g: Int, o: Int, b: ByteArray) { if (b.size > 255) { log("NCI notification %x %02x too large (%d)".format(g, o, b.size)); return }; out(Bytes().of(0x60 or g, o, b.size).raw(b).done()) }
    private fun credit(conn: Int = 0) = tell(0, 6, bytes(1, conn, 1))

    @Synchronized private fun take(head: Int, op: Int, b: ByteArray) { try { if (head shr 5 == 0) { if (head and 15 == 1) hosts(b) else data(head, b) } else if (head shr 5 == 1) command(head and 15, op and 63, b) } catch (_: IndexOutOfBoundsException) { reply(head and 15, op and 63, bytes(9)) } }
    private fun command(g: Int, o: Int, b: ByteArray) { when (g shl 8 or o) {
        // the chip itself
        0x000 -> { stop(); if (b.u8(0) != 0) config.clear(); reply(0, 0); tell(0, 0, bytes(2, b.u8(0), 0x20, 0, 4, 0, 0, 0, 0)) }
        0x001 -> reply(0, 1, bytes(0, 8, 0, 0, 0, 1, 0, 0, 255, DATA, 1, 0, 1, 2, FRAME, 0, ISO_DEP, 0))
        0x002 -> { var p = 1; repeat(b.u8(0)) { val n = b.u8(p + 1); config[b.u8(p)] = b.copyOfRange(p + 2, p + 2 + n); p += 2 + n }; reply(0, 2, bytes(0, 0)) }
        0x003 -> { val ask = (1..b.u8(0)).map { b.u8(it) }; val gone = ask.filter { it !in config }; val l = gone.ifEmpty { ask }; val r = Bytes().of(if (gone.isEmpty()) 0 else 9, l.size); var len = 2; var over = false; l.forEach { k -> val v = config[k] ?: ByteArray(0); if (len + 2 + v.size > 255) over = true else { r.of(k, v.size).raw(v); len += 2 + v.size } }; if (over) reply(0, 3, bytes(0x0a, 0)) else reply(0, 3, r.done()) }
        0x009 -> reply(0, 9) // the screen and the lock
        // looking for tags
        0x100, 0x101 -> reply(1, o)
        0x103 -> { kinds = 0; repeat(b.u8(0)) { kinds = kinds or when (b.u8(1 + 2 * it)) { 0, 3 -> A; 1 -> B; 2, 5 -> F; 6 -> V; else -> 0 } }; reply(1, 3); tag = null; rest(State.LOOKING); tags.look(kinds) }
        0x104 -> { val t = tag; if (state != State.ASLEEP || t == null) reply(1, 4, bytes(1)) else { reply(1, 4); protocol = b.u8(1); frame = b.u8(2) == FRAME; asked = { here -> if (here) begin(t) else { state = State.LOOKING; tell(0, 7, bytes(0xa1)); tags.look(kinds) } }; tags.ask() } }
        0x106 -> { val was = state; val how = b.u8(0); reply(1, 6); when (how) { 0 -> stop(); 1, 2 -> if (was == State.ACTIVE) rest(State.ASLEEP); else -> { tag = null; rest(State.LOOKING); tags.look(kinds) } }; if (was == State.ACTIVE) tell(1, 6, bytes(how, 0)) }
        0x108 -> { reply(1, 8); val t = tag; if (t?.kind == F && state == State.ACTIVE) tell(1, 8, Bytes().of(0, 1, t.answer.size).raw(t.answer).done()) else tell(1, 8, bytes(0xb2, 0)) }
        0x110 -> { reply(1, 0x10); asked = { here -> tell(1, 0x10, bytes(if (here) 0 else 3)) }; tags.ask() }
        // the secure elements: there are none
        0x200 -> reply(2, 0, bytes(0, 0))
        else -> { if (unknown.add(g shl 8 or o)) log("NCI command %x %02x is not known (%d bytes)".format(g, o, b.size)); reply(g, o, bytes(if (g == 15) 0 else 1)) } } }

    /** The chip's network with the secure elements (ETSI TS 102 622). HarmonyOS' NFC does not start without one, so there is one with nobody in it. */
    private val session = HashMap<Int, ByteArray>()
    private fun hosts(b: ByteArray) { credit(1); val pipe = b.u8(0) and 127; val c = b.u8(1); if (c shr 6 != 0) return
        val r = when (c) { 1 -> { session[b.u8(2)] = b.copyOfRange(3, b.size); bytes(0x80) }; 2 -> bytes(0x80) + (session[b.u8(2)] ?: if (b.u8(2) == 1) ByteArray(8) { -1 } else if (b.u8(2) == 4) bytes(0, 1) else ByteArray(0)); 3, 4 -> bytes(0x80); 0x14 -> { session.clear(); bytes(0x80) }; else -> bytes(0x83) }
        var p = 0; do { val n = minOf(DATA - 1, r.size - p); val more = p + n < r.size; out(Bytes().of(if (more) 0x11 else 0x01, 0, n + 1, (if (more) 0 else 0x80) or pipe).raw(r.copyOfRange(p, p + n)).done()); p += n } while (p < r.size) }

    /** What is for the tag. */
    private fun data(head: Int, b: ByteArray) { if (state != State.ACTIVE) { credit(); return }; if (rest.size + b.size > MAX_REST) { rest = ByteArray(0); credit(); tell(0, 8, bytes(0xb2, 0)); return }; rest += b; if (head and 16 != 0) { credit(); return }; val m = rest; rest = ByteArray(0)
        if (!frame && m.isEmpty()) { asked = { here -> credit(); if (here) give(m) else lost() }; tags.ask(); return } // only whether it is there
        if (frame && tag?.kind == A && m.size == 2 && m.u8(0) == 0x50) { credit(); return } // HLTA: has no answer, and the phone keeps the tag awake
        answer = { r -> if (r != null) { credit(); give(if (frame) r + 0 else r) } else { asked = { here -> credit(); if (!here) lost() else if (!frame) tell(0, 8, bytes(0xb2, 0)) }; tags.ask() } }; tags.send(m) } // for bare frames HarmonyOS keeps the time itself
    private fun give(b: ByteArray) { var p = 0; do { val n = minOf(DATA, b.size - p); out(Bytes().of(if (p + n < b.size) 16 else 0, 0, n).raw(b.copyOfRange(p, p + n)).done()); p += n } while (p < b.size) }

    @Synchronized fun found(t: Tag) { if (state != State.LOOKING || t.kind and kinds == 0) return; tag = t; frame = !t.apdu; protocol = when { t.apdu -> 4; t.kind == F -> 3; t.kind == V -> 6; t.kind == A && t.sak and 0x60 == 0 && t.sak and 0x18 == 0 -> 2; else -> 0 }; begin(t) }
    @Synchronized fun answered(b: ByteArray?) { val f = answer; answer = null; f?.invoke(b) }
    @Synchronized fun here(yes: Boolean) { val f = asked; asked = null; f?.invoke(yes) }
    /** The tag has been taken away. */
    @Synchronized fun lost() { if (state == State.ACTIVE) { tag = null; rest(State.LOOKING); tell(1, 6, bytes(3, 2)); tags.look(kinds) } }

    private fun begin(t: Tag) { rest(State.ACTIVE); val mode = when (t.kind) { A -> 0; B -> 1; F -> 2; else -> 6 }
        val p = Bytes(); when (t.kind) { A -> p.raw(t.a).u8(t.id.size).raw(t.id).of(1, t.sak, 0); B -> p.u8(t.answer.size).raw(t.answer); F -> p.of(1, t.answer.size).raw(t.answer); else -> p.of(t.flag, t.family).raw(t.id) }
        val h = t.more.copyOf(minOf(t.more.size, 15)); val y = if (frame) ByteArray(0) else if (t.kind == A) bytes(4 + h.size, 0x78, 0x80, 0x80, 0x02) + h else bytes(1 + h.size, 0) + h; val a = p.done() // 0x78, 0x80, 0x80, 0x02: what nearly all cards of this kind answer; Android does not tell it
        tell(1, 5, Bytes().of(1, if (frame) FRAME else ISO_DEP, protocol, mode, DATA, 1, a.size).raw(a).of(mode, if (t.kind == F) 1 else 0, if (t.kind == F) 1 else 0).u8(y.size).raw(y).done()) }

    companion object { const val A = 1; const val B = 2; const val F = 4; const val V = 8; private const val FRAME = 1; private const val ISO_DEP = 2; private const val DATA = 255; private const val MAX_REST = 4096 }
}
