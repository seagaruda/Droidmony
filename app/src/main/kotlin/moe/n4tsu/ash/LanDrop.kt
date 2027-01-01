package moe.n4tsu.ash

import android.content.Context
import androidx.compose.runtime.*
import droidmony.LanHttp
import java.io.*
import java.net.*
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.security.SecureRandom
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

/** Ephemeral LAN HTTP server for browser drag-and-drop package delivery without extra Android permissions. */
class LanDrop(private val c: Context, private val ttlMs: Long = 10 * 60_000L) : Closeable {
    data class CandidateIp(val iface: String, val ip: String)
    data class Received(val file: File, val name: String, val size: Long)

    val token: String = ByteArray(16).also { SecureRandom().nextBytes(it) }.joinToString("") { "%02x".format(it) }
    private val server = ServerSocket().apply { reuseAddress = true; bind(InetSocketAddress(0)) }
    val port: Int = server.localPort
    private val dir = dir(c).apply { mkdirs() }
    private val pool = ThreadPoolExecutor(
        6, 6, 30L, TimeUnit.SECONDS, ArrayBlockingQueue(16),
        { r -> Thread(r, "lan-drop").apply { isDaemon = true } },
        ThreadPoolExecutor.AbortPolicy()
    ).apply { allowCoreThreadTimeOut(true) }
    private val sockets = ConcurrentHashMap.newKeySet<Socket>()
    private val uploading = AtomicBoolean(false)
    private val closed = AtomicBoolean(false)
    @Volatile private var deadline: Long = System.currentTimeMillis() + ttlMs
    private val main = android.os.Handler(android.os.Looper.getMainLooper())
    private val acceptThread: Thread
    private val ttlThread: Thread

    var open by mutableStateOf(true); private set
    var activeFile by mutableStateOf<String?>(null); private set
    var activeProgress by mutableFloatStateOf(0f); private set
    var expiresAt by mutableLongStateOf(deadline); private set
    val files = mutableStateListOf<Received>()

    init {
        acceptThread = Thread({
            while (!closed.get()) {
                val s = try { server.accept() } catch (_: IOException) { break }
                if (closed.get()) { try { s.close() } catch (_: IOException) {}; break }
                sockets.add(s)
                if (closed.get()) { sockets.remove(s); try { s.close() } catch (_: IOException) {}; break }
                try {
                    pool.execute {
                        try { s.use { handle(it) } }
                        finally { sockets.remove(s) }
                    }
                } catch (_: RejectedExecutionException) {
                    sockets.remove(s)
                    try { s.close() } catch (_: IOException) {}
                    if (closed.get()) break
                }
            }
        }, "lan-drop-accept").apply { isDaemon = true; start() }
        ttlThread = Thread({
            while (!closed.get()) {
                try { Thread.sleep(1000) } catch (_: InterruptedException) { break }
                if (!uploading.get() && System.currentTimeMillis() >= deadline) { close(); break }
            }
        }, "lan-drop-ttl").apply { isDaemon = true; start() }
    }

    private fun touch() { val t = System.currentTimeMillis() + ttlMs; deadline = t; main.post { expiresAt = t } }

    private fun handle(sock: Socket) {
        if (closed.get()) return
        sock.soTimeout = 30_000
        val inp = BufferedInputStream(sock.getInputStream(), 64 * 1024); val out = sock.getOutputStream()
        try {
            val route = LanHttp.parse(LanHttp.readHead(inp), token); touch()
            if (closed.get()) return
            when (route) {
                LanHttp.Route.Page -> reply(out, 200, "OK", "text/html; charset=utf-8", html().toByteArray())
                is LanHttp.Route.Upload -> receive(inp, out, route)
            }
        } catch (e: LanHttp.HttpError) { reply(out, e.status, e.reason, "text/plain; charset=utf-8", e.reason.toByteArray()) }
        catch (_: Exception) { try { reply(out, 500, "Error", "text/plain; charset=utf-8", "Error".toByteArray()) } catch (_: IOException) {} }
    }

    private fun receive(inp: InputStream, out: OutputStream, up: LanHttp.Route.Upload) {
        if (!uploading.compareAndSet(false, true)) throw LanHttp.HttpError(409, "Busy")
        var part: File? = null
        try {
            if (closed.get()) throw IOException("closed")
            val stamp = System.currentTimeMillis().toString(36)
            val p = File(dir, "$stamp-${up.fileName}.part"); val dest = File(dir, "$stamp-${up.fileName}")
            val root = dir.canonicalFile.path + File.separator
            if (!dest.canonicalFile.path.startsWith(root)) throw LanHttp.HttpError(400, "Bad path")
            part = p
            if (Installer.free(c) < up.contentLength + (512L shl 20)) throw LanHttp.HttpError(507, "Not enough storage")
            if (closed.get()) throw IOException("closed")
            main.post { activeFile = up.fileName; activeProgress = 0f }
            FileOutputStream(p).use { fos ->
                val buf = ByteArray(1 shl 17); var got = 0L; var last = 0L
                while (got < up.contentLength) {
                    if (closed.get()) throw IOException("closed")
                    val n = inp.read(buf, 0, minOf(buf.size.toLong(), up.contentLength - got).toInt())
                    if (n < 0) throw EOFException("cut off")
                    fos.write(buf, 0, n); got += n
                    val now = System.nanoTime()
                    if (now - last > 120_000_000L) { last = now; val pct = got.toFloat() / up.contentLength; main.post { activeProgress = pct } }
                }
                fos.flush(); fos.fd.sync()
            }
            try { Files.move(p.toPath(), dest.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE) }
            catch (_: java.nio.file.AtomicMoveNotSupportedException) { Files.move(p.toPath(), dest.toPath(), StandardCopyOption.REPLACE_EXISTING) }
            touch()
            main.post { files.add(Received(dest, up.fileName, up.contentLength)) }
            reply(out, 200, "OK", "application/json; charset=utf-8", "{\"ok\":true}".toByteArray())
        } finally {
            part?.delete(); uploading.set(false); main.post { activeFile = null; activeProgress = 0f }
        }
    }

    private fun reply(out: OutputStream, code: Int, text: String, type: String, body: ByteArray) {
        out.write("HTTP/1.1 $code $text\r\nContent-Type: $type\r\nContent-Length: ${body.size}\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n".toByteArray(Charsets.ISO_8859_1))
        out.write(body); out.flush()
    }

    private fun esc(s: String) = s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("\"", "&quot;")
    private fun html(): String {
        val say = Store.say(c); val title = esc(say(R.string.send_from_browser)); val hint = esc(say(R.string.drop_hap_or_choose))
        return "<!doctype html><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>Droidmony — $title</title>" +
            "<style>:root{color-scheme:light dark;font-family:system-ui,sans-serif}body{max-width:520px;margin:48px auto;padding:0 20px}" +
            "#box{border:2px dashed #8886;border-radius:24px;padding:42px 20px;text-align:center;cursor:pointer}#box.on{border-color:#4a7dff;background:#4a7dff14}" +
            "progress{width:100%;height:10px;margin-top:16px}.r{margin-top:10px;font-size:14px;word-break:break-all}</style>" +
            "<h2>Droidmony</h2><p>$title</p><div id=\"box\" onclick=\"f.click()\">$hint</div><input id=\"f\" type=\"file\" multiple accept=\".hap,.hsp,.app\" hidden>" +
            "<progress id=\"bar\" value=\"0\" max=\"100\" hidden></progress><div id=\"list\"></div><script>" +
            "const tok=new URLSearchParams(location.search).get('token')||'';if(history.replaceState)history.replaceState(null,'','/');" +
            "const box=document.getElementById('box'),f=document.getElementById('f'),bar=document.getElementById('bar'),list=document.getElementById('list');" +
            "box.ondragover=e=>{e.preventDefault();box.classList.add('on')};box.ondragleave=()=>box.classList.remove('on');" +
            "box.ondrop=e=>{e.preventDefault();box.classList.remove('on');send(Array.from(e.dataTransfer.files))};f.onchange=()=>{const fs=Array.from(f.files);f.value='';send(fs)};" +
            "async function send(fs){for(const x of fs){const r=document.createElement('div');r.className='r';r.textContent=x.name+' …';list.prepend(r);bar.hidden=false;bar.value=0;" +
            "await new Promise(d=>{const q=new XMLHttpRequest();q.open('POST','/upload?name='+encodeURIComponent(x.name));q.setRequestHeader('X-Token',tok);" +
            "q.upload.onprogress=e=>{if(e.lengthComputable)bar.value=Math.round(e.loaded*100/e.total)};" +
            "q.onload=()=>{r.textContent=x.name+(q.status===200?' ✓':' ✗ ('+q.responseText+')');d()};q.onerror=()=>{r.textContent=x.name+' ✗';d()};q.send(x)});}bar.hidden=true}</script>"
    }

    override fun close() {
        if (!closed.compareAndSet(false, true)) return
        main.post { open = false }
        ttlThread.interrupt()
        try { server.close() } catch (_: IOException) {}
        for (s in sockets) try { s.close() } catch (_: IOException) {}
        sockets.clear()
        pool.shutdownNow()
    }

    companion object {
        fun dir(c: Context) = File(c.filesDir, "lan-drop")
        fun tidy(c: Context) { val d = dir(c); val cut = System.currentTimeMillis() - 3600_000L; d.listFiles()?.forEach { if (it.name.endsWith(".part") || it.lastModified() < cut) it.delete() } }
        private val skip = listOf("tun", "ppp", "rmnet", "ccmni", "clat", "dummy", "lo", "p2p")
        private fun rank(n: String) = when { n.startsWith("wlan") -> 0; n.startsWith("swlan") || n.startsWith("ap") || n.startsWith("softap") -> 1; n.startsWith("rndis") || n.startsWith("ncm") || n.startsWith("usb") || n.startsWith("eth") -> 2; else -> 3 }
        fun ipv4Candidates(): List<CandidateIp> {
            val out = ArrayList<CandidateIp>()
            val all = try { NetworkInterface.getNetworkInterfaces()?.toList().orEmpty() } catch (_: Exception) { emptyList() }
            for (ni in all) { val n = ni.name.lowercase(); if (!ni.isUp || ni.isLoopback || skip.any { n.startsWith(it) }) continue
                for (a in ni.inetAddresses) if (a is Inet4Address && !a.isLoopbackAddress && !a.isLinkLocalAddress) out += CandidateIp(ni.name, a.hostAddress ?: continue) }
            return out.sortedWith(compareBy({ rank(it.iface.lowercase()) }, { it.iface }))
        }
    }
}
