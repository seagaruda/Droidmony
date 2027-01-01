package moe.n4tsu.ash

import android.content.ContentUris
import android.content.ContentValues
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.DocumentsContract
import android.provider.MediaStore
import droidmony.*
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.nio.channels.FileChannel
import java.security.MessageDigest

/**
 * Local firmware cache and resumable downloads without MANAGE_EXTERNAL_STORAGE:
 * 1) Public `Download/Droidmony/` via MediaStore.Downloads (IS_PENDING=1 + renewed 7-day DATE_EXPIRES),
 * 2) User-authorized SAF files/folders via persisted URI permissions,
 * 3) App-private `filesDir/firmware/` fallback.
 */
object FirmwareStore {
    const val PUBLIC_DIR = "Download/Droidmony"
    private const val PENDING_TTL_SEC = 7L * 24 * 3600

    class LocalZip(
        val key: String,
        val name: String,
        val size: Long,
        val location: String,
        val pack: Pack,
        val uri: Uri? = null,
        val file: File? = null,
        val deletable: Boolean = true,
    ) {
        fun toFirm() = Firm(name, uri = uri, file = file, pack = pack)
    }

    class PartialZip(
        val fileName: String,
        val url: String,
        val downloaded: Long,
        val total: Long,
        val metaFile: File,
        val uri: Uri? = null,
        val partFile: File? = null,
    )

    class ScanResult(val packages: List<LocalZip>, val partials: List<PartialZip>)

    private fun metaDir(c: Context) = File(c.filesDir, "firmware-meta").apply { mkdirs() }
    private fun privDir(c: Context) = File(c.filesDir, "firmware").apply { mkdirs() }
    private fun urisFile(c: Context) = File(c.filesDir, "devices/firmware_uris")
    fun metaFile(c: Context, fileName: String) = File(metaDir(c), "$fileName.meta")

    private fun keyOf(s: String) = MessageDigest.getInstance("SHA-256").digest(s.toByteArray()).take(8).joinToString("") { "%02x".format(it) }

    fun rememberFolder(c: Context, treeUri: Uri) {
        try { c.contentResolver.takePersistableUriPermission(treeUri, Intent.FLAG_GRANT_READ_URI_PERMISSION) } catch (_: SecurityException) {}
        saveRemembered(c, "tree:$treeUri")
    }

    fun rememberDoc(c: Context, docUri: Uri) {
        try { c.contentResolver.takePersistableUriPermission(docUri, Intent.FLAG_GRANT_READ_URI_PERMISSION) } catch (_: SecurityException) {}
        saveRemembered(c, "doc:$docUri")
    }

    private fun saveRemembered(c: Context, entry: String) {
        val f = urisFile(c)
        val set = Store.read(f).lines().map { it.trim() }.filter { it.isNotEmpty() }.toMutableSet()
        if (set.add(entry)) Store.write(f, set.joinToString("\n") + "\n")
    }

    private fun inspectUri(c: Context, uri: Uri): Pair<Long, Pack>? = try {
        val pfd = c.contentResolver.openFileDescriptor(uri, "r") ?: return null
        val stream = ParcelFileDescriptor.AutoCloseInputStream(pfd)
        FileSource(stream.channel, stream).use { src ->
            if (src.size < Firmware.MIN_PACKAGE_BYTES) null else src.size to Firmware.look(src)
        }
    } catch (_: Exception) { null }

    private fun inspectFile(f: File): Pack? = try {
        if (!f.isFile || f.length() < Firmware.MIN_PACKAGE_BYTES) null
        else RandomAccessFile(f, "r").use { raf -> FileSource(raf.channel, raf).use { Firmware.look(it) } }
    } catch (_: Exception) { null }

    fun scan(c: Context): ScanResult {
        val pkgs = ArrayList<LocalZip>()
        val seenKeys = HashSet<String>()
        val seenFingerprints = HashSet<String>()

        fun addPkg(idSeed: String, name: String, size: Long, loc: String, pack: Pack, uri: Uri? = null, file: File? = null, deletable: Boolean = true) {
            val k = keyOf(idSeed)
            val fp = "${name.lowercase()}|$size|${pack.model}|${pack.code}"
            if (seenKeys.add(k) && seenFingerprints.add(fp)) {
                pkgs += LocalZip(k, name, size, loc, pack, uri, file, deletable)
            }
        }

        // 1. MediaStore.Downloads
        try {
            val proj = arrayOf(
                MediaStore.MediaColumns._ID,
                MediaStore.MediaColumns.DISPLAY_NAME,
                MediaStore.MediaColumns.SIZE,
                MediaStore.MediaColumns.RELATIVE_PATH,
                MediaStore.MediaColumns.IS_PENDING,
            )
            val sel = "${MediaStore.MediaColumns.SIZE} >= ?"
            val args = arrayOf("${Firmware.MIN_PACKAGE_BYTES}")
            c.contentResolver.query(MediaStore.Downloads.EXTERNAL_CONTENT_URI, proj, sel, args, "${MediaStore.MediaColumns.DATE_MODIFIED} DESC")?.use { cur ->
                while (cur.moveToNext()) {
                    if (cur.getInt(4) != 0) continue
                    val id = cur.getLong(0)
                    val nm = cur.getString(1) ?: "firmware.zip"
                    val rel = (cur.getString(3) ?: PUBLIC_DIR).trimEnd('/')
                    val u = ContentUris.withAppendedId(MediaStore.Downloads.EXTERNAL_CONTENT_URI, id)
                    val (sz, pack) = inspectUri(c, u) ?: continue
                    addPkg(u.toString(), nm, sz, rel, pack, uri = u, deletable = true)
                }
            }
        } catch (_: Exception) {}

        // 2. App-private fallback folder
        privDir(c).listFiles()?.filter { it.isFile && !it.name.endsWith(".part") }?.sortedByDescending { it.lastModified() }?.forEach { f ->
            val pack = inspectFile(f) ?: return@forEach
            addPkg(f.canonicalPath, f.name, f.length(), "App storage", pack, file = f, deletable = true)
        }

        // 3. Persisted SAF trees & documents
        for (line in Store.read(urisFile(c)).lines().map { it.trim() }.filter { it.isNotEmpty() }) {
            try {
                if (line.startsWith("tree:")) {
                    val tree = Uri.parse(line.removePrefix("tree:"))
                    val children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree))
                    val proj = arrayOf(DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME, DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_SIZE)
                    c.contentResolver.query(children, proj, null, null, null)?.use { cur ->
                        while (cur.moveToNext()) {
                            val docId = cur.getString(0) ?: continue
                            val nm = cur.getString(1) ?: continue
                            val mime = cur.getString(2).orEmpty()
                            val sz = if (cur.isNull(3)) 0L else cur.getLong(3)
                            if (mime == DocumentsContract.Document.MIME_TYPE_DIR || sz < Firmware.MIN_PACKAGE_BYTES) continue
                            val docUri = DocumentsContract.buildDocumentUriUsingTree(tree, docId)
                            val (realSz, pack) = inspectUri(c, docUri) ?: continue
                            addPkg(docUri.toString(), nm, realSz, tree.lastPathSegment?.substringAfterLast(':') ?: "SAF", pack, uri = docUri, deletable = false)
                        }
                    }
                } else if (line.startsWith("doc:")) {
                    val docUri = Uri.parse(line.removePrefix("doc:"))
                    val (sz, pack) = inspectUri(c, docUri) ?: continue
                    addPkg(docUri.toString(), Installer.name(c, docUri), sz, "SAF", pack, uri = docUri, deletable = false)
                }
            } catch (_: Exception) {}
        }

        // 4. Incomplete resumable downloads
        val partials = ArrayList<PartialZip>()
        metaDir(c).listFiles()?.filter { it.isFile && it.name.endsWith(".meta") }?.forEach { mf ->
            val s = Settings(Store.read(mf))
            val fn = mf.name.removeSuffix(".meta")
            val total = s["size"].toLongOrNull() ?: 0L
            val written = s["written"].toLongOrNull() ?: 0L
            val uriStr = s["uri"]
            if (total <= 0L || written <= 0L) return@forEach
            if (uriStr.startsWith("content://")) {
                val u = Uri.parse(uriStr)
                val actual = try { c.contentResolver.openFileDescriptor(u, "r")?.use { it.statSize.takeIf { sz -> sz > 0 } ?: written } } catch (_: Exception) { null }
                if (actual != null && actual > 0L) partials += PartialZip(fn, s["url"], minOf(written, actual), total, mf, uri = u)
                else mf.delete()
            } else {
                val pf = if (uriStr.isNotEmpty()) File(uriStr) else File(privDir(c), "$fn.part")
                if (pf.isFile && pf.length() > 0L) partials += PartialZip(fn, s["url"], minOf(written, pf.length()), total, mf, partFile = pf)
                else mf.delete()
            }
        }
        return ScanResult(pkgs, partials)
    }

    fun findMatch(scan: ScanResult, offer: Offer?, url: String): LocalZip? {
        if (offer != null) scan.packages.firstOrNull { it.pack.exactOffer?.id == offer.id }?.let { return it }
        if (url.isNotBlank()) {
            val clean = try { NetSource.clean(url) } catch (_: IOException) { url.trim() }
            val expected = Firmware.cacheName(offer, null, clean)
            scan.packages.firstOrNull { it.name.equals(expected, true) }?.let { return it }
        }
        return null
    }

    fun findPartial(scan: ScanResult, offer: Offer?, url: String): PartialZip? {
        val targetUrl = offer?.url ?: url.trim()
        if (targetUrl.isEmpty()) return null
        val cleanTarget = try { NetSource.clean(targetUrl) } catch (_: IOException) { targetUrl }
        return scan.partials.firstOrNull {
            val cleanSaved = try { NetSource.clean(it.url) } catch (_: IOException) { it.url }
            cleanSaved == cleanTarget || it.fileName == Firmware.cacheName(offer, null, cleanTarget)
        }
    }

    private fun pendingValues(fileName: String? = null, withExpiry: Boolean = true) = ContentValues().apply {
        if (fileName != null) {
            put(MediaStore.MediaColumns.DISPLAY_NAME, fileName)
            put(MediaStore.MediaColumns.MIME_TYPE, "application/zip")
            put(MediaStore.MediaColumns.RELATIVE_PATH, PUBLIC_DIR)
        }
        put(MediaStore.MediaColumns.IS_PENDING, 1)
        if (withExpiry) put(MediaStore.MediaColumns.DATE_EXPIRES, System.currentTimeMillis() / 1000 + PENDING_TTL_SEC)
    }

    private interface CacheHandle : Firmware.DownloadSink {
        fun toFirm(name: String, pack: Pack): Firm
    }

    private fun openSink(c: Context, fileName: String): CacheHandle {
        val resolver = c.contentResolver
        val mf = metaFile(c, fileName)
        val savedUri = if (mf.isFile) Settings(Store.read(mf))["uri"].takeIf { it.startsWith("content://") }?.let(Uri::parse) else null
        if (savedUri != null) {
            try {
                val updated = try { resolver.update(savedUri, pendingValues(withExpiry = true), null, null) }
                catch (_: Exception) { resolver.update(savedUri, pendingValues(withExpiry = false), null, null) }
                if (updated > 0) {
                    resolver.openFileDescriptor(savedUri, "rw")?.let { return MediaSink(c, savedUri, it) }
                }
                mf.delete()
            } catch (_: Exception) { mf.delete() }
        }
        try {
            val uri = try { resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, pendingValues(fileName, withExpiry = true)) }
            catch (_: Exception) { resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, pendingValues(fileName, withExpiry = false)) }
            if (uri != null) {
                val pfd = resolver.openFileDescriptor(uri, "rw")
                if (pfd != null) return MediaSink(c, uri, pfd)
                resolver.delete(uri, null, null)
            }
        } catch (_: Exception) {}

        val dir = privDir(c)
        val dest = File(dir, fileName)
        return PrivSink(File(dir, "$fileName.part"), dest)
    }

    fun downloadToCache(
        c: Context,
        net: NetSource,
        url: String,
        offer: Offer?,
        packHint: Pack?,
        stop: () -> Boolean,
        progress: (Long, Long) -> Unit,
    ): Firm {
        val cleanUrl = NetSource.clean(url)
        val fileName = Firmware.cacheName(offer, packHint, cleanUrl)
        val mf = metaFile(c, fileName)
        return openSink(c, fileName).use { sink ->
            val pack = Firmware.download(net, sink, mf, cleanUrl, net.etag, stop, progress)
            sink.toFirm(fileName, pack)
        }
    }

    fun deletePackage(c: Context, pkg: LocalZip): Boolean {
        if (!pkg.deletable) return false
        return try {
            when {
                pkg.file != null -> pkg.file.delete()
                pkg.uri != null -> c.contentResolver.delete(pkg.uri, null, null) > 0
                else -> false
            }
        } catch (_: Exception) { false }
    }

    fun deletePartial(c: Context, p: PartialZip) {
        p.partFile?.delete()
        p.uri?.let { try { c.contentResolver.delete(it, null, null) } catch (_: Exception) {} }
        p.metaFile.delete()
    }

    /** Removes dead partial metadata (written <= 0) and orphaned private `.part` files without valid metadata. */
    fun tidy(c: Context) {
        val activeParts = HashSet<String>()
        val mDir = File(c.filesDir, "firmware-meta")
        val pDir = File(c.filesDir, "firmware")
        if (mDir.isDirectory) {
            mDir.listFiles()?.filter { it.isFile && it.name.endsWith(".meta") }?.forEach { mf ->
                val s = Settings(Store.read(mf))
                val fn = mf.name.removeSuffix(".meta")
                val total = s["size"].toLongOrNull() ?: 0L
                val written = s["written"].toLongOrNull() ?: 0L
                val uriStr = s["uri"]
                if (total <= 0L || written <= 0L) {
                    if (uriStr.startsWith("content://")) {
                        try { c.contentResolver.delete(Uri.parse(uriStr), null, null) } catch (_: Exception) {}
                    } else {
                        (if (uriStr.isNotEmpty()) File(uriStr) else File(pDir, "$fn.part")).delete()
                    }
                    mf.delete()
                } else if (!uriStr.startsWith("content://")) {
                    val pf = if (uriStr.isNotEmpty()) File(uriStr) else File(pDir, "$fn.part")
                    if (pf.isFile && pf.length() > 0L) activeParts += pf.name
                    else mf.delete()
                }
            }
        }
        if (pDir.isDirectory) {
            pDir.listFiles()?.filter { it.isFile && it.name.endsWith(".part") && it.name !in activeParts }?.forEach { it.delete() }
        }
    }

    private class MediaSink(private val c: Context, private val uri: Uri, pfd: ParcelFileDescriptor) : CacheHandle {
        private val fos = ParcelFileDescriptor.AutoCloseOutputStream(pfd)
        override val channel: FileChannel = fos.channel
        override val uriText: String = uri.toString()
        override fun openRead(): Source {
            val r = c.contentResolver.openFileDescriptor(uri, "r") ?: throw IOException("cannot read $uri")
            val s = ParcelFileDescriptor.AutoCloseInputStream(r)
            return FileSource(s.channel, s)
        }
        override fun commit() {
            close()
            val cv = ContentValues().apply {
                put(MediaStore.MediaColumns.IS_PENDING, 0)
                putNull(MediaStore.MediaColumns.DATE_EXPIRES)
            }
            try {
                c.contentResolver.update(uri, cv, null, null)
            } catch (_: Exception) {
                c.contentResolver.update(uri, ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) }, null, null)
            }
        }
        override fun abort() {
            close()
            try { c.contentResolver.delete(uri, null, null) } catch (_: Exception) {}
        }
        override fun toFirm(name: String, pack: Pack) = Firm(name, uri = uri, pack = pack)
        override fun close() {
            try { fos.close() } catch (_: IOException) {}
        }
    }

    private class PrivSink(part: File, private val dest: File) : CacheHandle {
        private val inner = Firmware.FileSink(part, dest)
        override val channel: FileChannel get() = inner.channel
        override val uriText: String get() = inner.uriText
        override fun openRead(): Source = inner.openRead()
        override fun commit() = inner.commit()
        override fun abort() = inner.abort()
        override fun toFirm(name: String, pack: Pack) = Firm(name, file = dest, pack = pack)
        override fun close() = inner.close()
    }
}
