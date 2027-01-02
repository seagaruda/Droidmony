package moe.n4tsu.ash

import android.app.*
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.graphics.drawable.Icon
import android.os.*
import droidmony.Call
import java.io.File

/**
 * A call that rings in HarmonyOS, as Android shows one: with Answer and Decline, and over the whole screen when the phone is not in use (Ring.kt). msh_calls in the container writes each into a file as long as it rings.
 * While HarmonyOS is in front it shows the call itself. It also makes the sound.
 */
object Calls {
    private const val NOTE = 33; private const val FLAGS = PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
    private var watch: FileObserver? = null; private var dir: File? = null; private var id = ""; private lateinit var app: Context; private val shown = java.util.concurrent.ConcurrentHashMap<String, Ringing>() // the calls that Android shows
    private val notes get() = app.getSystemService(NotificationManager::class.java); private val h get() = Notices.h
    /** `bundle`: the app that it comes from; `name`, `icon`: what that app is called and looks like; `face`: the caller's picture. */
    class Ringing(val bundle: String, val name: String?, val icon: android.graphics.Bitmap?, val who: String, val face: android.graphics.Bitmap?, val video: Boolean)
    fun of(f: String): Ringing? = shown[f]
    /** The call that Ring shows, and what it does when it no longer rings. */
    @Volatile var ring: Pair<String, () -> Unit>? = null

    /** As Notices.follow. */
    @JvmStatic fun follow(c: Context, device: String, at: File, on: Boolean, fresh: Boolean) { app = c.applicationContext; h.post { if (on == (watch != null)) return@post; if (!on) { watch?.stopWatching(); watch = null; dir = null; shown.keys.toList().forEach(::gone); return@post }
        id = device; val d = File(at, "dev/msh/calls"); d.mkdirs(); dir = d; if (fresh) d.listFiles()?.forEach { if (it.isFile) it.delete() }
        watch = object : FileObserver(d, MOVED_TO or DELETE) { override fun onEvent(e: Int, f: String?) { if (f != null && Call.named(f)) h.post(::all) } }.also { it.startWatching() }; all() } }
    /** HarmonyOS' window came or went. */
    @JvmStatic fun look() { if (::app.isInitialized) h.post(::all) }
    /** Whether Android shows a call of this app: then it needs no second notification of it. */
    fun rings(bundle: String) = shown.values.any { it.bundle == bundle }
    /** Ring came or went: as long as the whole screen shows the call, no notification lies over it. */
    fun page(f: String, on: Boolean) { h.post { if (on) notes.cancel("harmony:call$f", NOTE) else shown[f]?.let { tell(f, it) } } }
    /** "answer" or "reject" */
    @JvmStatic fun act(what: String?, f: String) { if (!Call.named(f) || what != "answer" && what != "reject") return; h.post { val d = dir ?: return@post; try { File(d, "do").mkdirs(); File(d, "do/$what-$f").writeText("") } catch (e: java.io.IOException) { android.util.Log.w("msh", "calls: $e") } } }
    class Declined : BroadcastReceiver() { override fun onReceive(c: Context, i: Intent) { act("reject", i.getStringExtra("call") ?: return) } }
    fun window(c: Context, f: String): Intent = Intent(c, Main::class.java).setData(android.net.Uri.parse("harmony:call/$f")).putExtra("device", id).putExtra("do", "answer").putExtra("call", f).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)

    private fun all() { val now = if (Main.inFront()) emptyList() else dir?.list()?.filter(Call::named) ?: emptyList(); (shown.keys - now.toSet()).forEach(::gone); (now - shown.keys).forEach { try { show(it) } catch (e: RuntimeException) { android.util.Log.w("msh", "call", e) } } }
    private fun gone(f: String) { val a = shown.remove(f); notes.cancel("harmony:call$f", NOTE); if (a != null) Notices.live(a.bundle); ring?.let { if (it.first == f) it.second() } }
    private fun show(f: String) {
        if (!notes.areNotificationsEnabled()) return; val n = Call.read(Store.read(File(dir ?: return, f))) ?: return; val a = if (n.app.isEmpty()) null else Notices.app(n.app)
        val c = Ringing(n.app, a?.name, a?.icon, n.who.ifEmpty { a?.name ?: "HarmonyOS" }, Notices.picture(File(dir, "$f.face")), n.video); shown[f] = c; Notices.live(n.app); tell(f, c)
    }
    private fun tell(f: String, c: Ringing) { val say = Store.say(app)
        val all = "harmony/$id"; notes.createNotificationChannelGroup(NotificationChannelGroup(all, Store.all(app).firstOrNull { it.id == id }?.name ?: "HarmonyOS"))
        notes.createNotificationChannel(NotificationChannel("$all/calls", say(R.string.calls), NotificationManager.IMPORTANCE_HIGH).apply { group = all; setSound(null, null); enableVibration(false); lockscreenVisibility = Notification.VISIBILITY_PUBLIC })
        val face = (c.face ?: c.icon)?.let(Icon::createWithBitmap); val person = Person.Builder().setName(c.who).setIcon(face).setImportant(true).build()
        val answer = PendingIntent.getActivity(app, 34, window(app, f), FLAGS); val reject = PendingIntent.getBroadcast(app, 35, Intent(app, Declined::class.java).setData(android.net.Uri.parse("harmony:call/$f")).putExtra("call", f), FLAGS)
        val full = PendingIntent.getActivity(app, 36, Intent(app, Ring::class.java).setData(android.net.Uri.parse("harmony:call/$f")).putExtra("call", f).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), FLAGS)
        val b = Notification.Builder(app, "$all/calls").setSmallIcon(R.drawable.ic_call).setContentTitle(c.who).setContentText(say(if (c.video) R.string.incoming_video_call else R.string.incoming_call)).setSubText(c.name).setLargeIcon(c.icon).setCategory(Notification.CATEGORY_CALL).setVisibility(Notification.VISIBILITY_PUBLIC).setOngoing(true).setFullScreenIntent(full, true).setContentIntent(full)
        if (Build.VERSION.SDK_INT >= 31) b.setStyle(Notification.CallStyle.forIncomingCall(person, reject, answer).setIsVideo(c.video))
        notes.notify("harmony:call$f", NOTE, b.build())
    }
}
