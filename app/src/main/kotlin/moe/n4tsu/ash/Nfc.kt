package moe.n4tsu.ash

import android.app.Activity
import android.nfc.NfcAdapter
import android.nfc.Tag
import android.nfc.tech.*
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.os.ParcelFileDescriptor
import android.util.Log
import droidmony.Nci
import droidmony.Tags
import java.io.File
import java.io.IOException
import java.lang.ref.WeakReference

/**
 * HarmonyOS' NFC, done with Android's: shared's Nci.kt plays the chip, this reads the tags.
 * While HarmonyOS looks for tags and Droidmony is in front, tags are HarmonyOS' and not Android's. With Android's NFC off there are none.
 */
class Nfc private constructor(a: Activity, private val adapter: NfcAdapter) : Tags, NfcAdapter.ReaderCallback {
    private val h = Handler(HandlerThread("msh-nfc").apply { start() }.looper); private val nci: Nci
    @Volatile private var host: WeakReference<Activity>? = WeakReference(a)
    @Volatile private var lastKinds = 0
    @Volatile private var stream: java.io.OutputStream? = null
    private val writeLock = Any()
    private var tag: Tag? = null; private var way: TagTechnology? = null
    private val watch = object : Runnable { override fun run() { if (way == null) return; if (there()) h.postDelayed(this, 400) else { drop(); nci.lost() } } }

    init { nci = Nci(this, { Log.i(TAG, it) }) { b -> synchronized(writeLock) { try { stream?.write(b) } catch (_: IOException) { } } }
        Thread({ while (true) { val fd = ParcelFileDescriptor.adoptFd(Main.chipNext(1)); Log.i(TAG, "HarmonyOS has switched its NFC on"); synchronized(writeLock) { stream = java.io.FileOutputStream(fd.fileDescriptor) }
            try { nci.run(java.io.BufferedInputStream(java.io.FileInputStream(fd.fileDescriptor))) } catch (_: IOException) { } finally { synchronized(writeLock) { stream = null }; try { fd.close() } catch (_: IOException) { } }; Log.i(TAG, "and off") } }, "msh-nfc-nci").apply { isDaemon = true }.start() }

    private fun attach(a: Activity) { host = WeakReference(a); val k = lastKinds; if (k != 0) look(k) }
    private fun detachActivity(a: Activity) { try { adapter.disableReaderMode(a) } catch (e: RuntimeException) { Log.w(TAG, "detach: $e") }; if (host?.get() === a) host = null }

    override fun look(kinds: Int) { lastKinds = kinds; h.post { drop() }; val c = host?.get() ?: return; c.runOnUiThread { if (c.isDestroyed || host?.get() !== c) return@runOnUiThread; try { if (kinds == 0) adapter.disableReaderMode(c) else { var f = NfcAdapter.FLAG_READER_SKIP_NDEF_CHECK or NfcAdapter.FLAG_READER_NO_PLATFORM_SOUNDS
        if (kinds and Nci.A != 0) f = f or NfcAdapter.FLAG_READER_NFC_A; if (kinds and Nci.B != 0) f = f or NfcAdapter.FLAG_READER_NFC_B; if (kinds and Nci.F != 0) f = f or NfcAdapter.FLAG_READER_NFC_F; if (kinds and Nci.V != 0) f = f or NfcAdapter.FLAG_READER_NFC_V
        adapter.enableReaderMode(c, this, f, Bundle().apply { putInt(NfcAdapter.EXTRA_READER_PRESENCE_CHECK_DELAY, 1000) }) } } catch (e: RuntimeException) { Log.w(TAG, "look: $e") } } }

    override fun onTagDiscovered(t: Tag) { h.post { drop(); val a = NfcA.get(t); val b = NfcB.get(t); val f = NfcF.get(t); val v = NfcV.get(t); val iso = IsoDep.get(t); val w: TagTechnology = iso ?: a ?: b ?: f ?: v ?: return@post
        try { w.connect() } catch (e: IOException) { Log.w(TAG, "a tag that went at once"); return@post } catch (e: RuntimeException) { Log.w(TAG, "tag: $e"); return@post }
        if (w is IsoDep) w.timeout = 5000; tag = t; way = w; h.postDelayed(watch, 400)
        val id = t.id ?: ByteArray(0)
        val found = when { a != null -> Nci.Tag(Nci.A, id, a.atqa ?: ByteArray(2), a.sak.toInt() and 255, iso != null, iso?.historicalBytes ?: ByteArray(0))
            b != null -> Nci.Tag(Nci.B, id, apdu = iso != null, more = iso?.hiLayerResponse ?: ByteArray(0), answer = id + (b.applicationData ?: ByteArray(0)) + (b.protocolInfo ?: ByteArray(0)))
            f != null -> Nci.Tag(Nci.F, id, answer = id + (f.manufacturer ?: ByteArray(0)) + (f.systemCode ?: ByteArray(0)))
            v != null -> Nci.Tag(Nci.V, id, flag = v.responseFlags.toInt() and 255, family = v.dsfId.toInt() and 255)
            else -> { drop(); return@post } }
        nci.found(found) } }
    private fun there() = try { way?.isConnected == true } catch (_: RuntimeException) { false }
    private fun drop() { h.removeCallbacks(watch); val w = way; way = null; tag = null; try { w?.close() } catch (_: IOException) { } catch (_: RuntimeException) { } }

    override fun send(b: ByteArray) { h.post { nci.answered(try { when (val w = way) { is IsoDep -> w.transceive(b); is NfcA -> w.transceive(b); is NfcB -> w.transceive(b); is NfcF -> w.transceive(b); is NfcV -> w.transceive(b); else -> null } } catch (_: IOException) { null } catch (e: RuntimeException) { Log.w(TAG, "send: $e"); null }) } }
    override fun ask() { h.post { nci.here(there()) } }

    companion object { private const val TAG = "msh-nfc"; @Volatile private var one: Nfc? = null
        /** HarmonyOS chooses its NFC programs by the chip's name in /sys; with none it only pretends. This one's are for plain NCI. */
        @JvmStatic fun start(a: Activity, root: File) { one?.let { it.attach(a); return }; val n = File(root, "sys/nfc/nfc_chip_type"); n.delete(); val x = NfcAdapter.getDefaultAdapter(a) ?: return // HarmonyOS makes it read-only
            try { n.parentFile!!.mkdirs(); n.writeText("sn110u") } catch (e: IOException) { Log.w(TAG, "$e") }; one = Nfc(a, x) }
        @JvmStatic fun detach(a: Activity) { one?.detachActivity(a) } }
}
