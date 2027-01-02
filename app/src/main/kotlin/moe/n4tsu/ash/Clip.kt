package moe.n4tsu.ash

import android.content.ClipData
import android.content.ClipDescription
import android.content.ClipboardManager
import android.content.Context
import android.os.FileObserver
import android.os.Handler
import android.os.HandlerThread
import java.io.File

/**
 * One clipboard for Android and HarmonyOS, for text. msh_clip in the container writes what is copied there into a file, and takes what the app lays beside it.
 * Android shows its clipboard only to the app in front: what was copied elsewhere goes over when HarmonyOS' window gets the focus.
 */
object Clip {
    private const val MOST = 400000 // bytes, as in drivers/helpers/clip.cc
    private val thread by lazy { HandlerThread("msh-clip").apply { start() } }; private val h by lazy { Handler(thread.looper) }
    private var watch: FileObserver? = null; private var dir: File? = null; private lateinit var app: Context
    private var last: String? = null; private var seen = 0L // what both sides have; when the last one looked at was copied
    private val board get() = app.getSystemService(ClipboardManager::class.java)
    private val copied = ClipboardManager.OnPrimaryClipChangedListener { look() }

    /** From the start of a container to its end, and again when the setting changes. `fresh`: what lies there is from the last time. */
    @JvmStatic fun follow(c: Context, at: File, on: Boolean, fresh: Boolean) { app = c.applicationContext; h.post { if (on == (watch != null)) return@post
        if (!on) { watch?.stopWatching(); watch = null; dir = null; board.removePrimaryClipChangedListener(copied); return@post }
        val d = File(at, "dev/msh/clip"); d.mkdirs(); dir = d; last = null; seen = 0; if (fresh) d.listFiles()?.forEach { it.delete() }
        watch = object : FileObserver(d, MOVED_TO) { override fun onEvent(e: Int, f: String?) { if (f == "harmony") h.post(::take) } }.also { it.startWatching() }
        board.addPrimaryClipChangedListener(copied); give() } }
    /** HarmonyOS' window has the focus: now Android says what was copied meanwhile. */
    @JvmStatic fun look() { h.post(::give) }

    private fun take() { try { val f = File(dir ?: return, "harmony"); val t = f.readText(); f.delete(); if (t.isEmpty() || t == last) return; last = t; board.setPrimaryClip(ClipData.newPlainText("HarmonyOS", t)) } catch (e: Exception) { android.util.Log.w("msh", "clipboard from HarmonyOS: ${e.javaClass.simpleName}") } }
    private fun give() { try { val d = dir ?: return; val about = board.primaryClipDescription ?: return
        // Android tells the user each time another app's text is read: only once for each
        if (about.timestamp == seen || !about.hasMimeType(ClipDescription.MIMETYPE_TEXT_PLAIN) && !about.hasMimeType(ClipDescription.MIMETYPE_TEXT_HTML)) return
        if (about.extras?.getBoolean("android.content.extra.IS_SENSITIVE") == true) return // a password, for instance, stays in Android
        val t = board.primaryClip?.takeIf { it.itemCount > 0 }?.getItemAt(0)?.text?.toString() ?: return; seen = about.timestamp
        val b = t.toByteArray(); if (t.isEmpty() || t == last || b.size > MOST) return; last = t; val n = File(d, "android.new"); n.writeBytes(b); n.renameTo(File(d, "android")) } catch (e: Exception) { android.util.Log.w("msh", "clipboard to HarmonyOS: ${e.javaClass.simpleName}") } }
}
