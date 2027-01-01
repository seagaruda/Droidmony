package moe.n4tsu.ash

import android.content.Context
import android.database.Cursor
import android.database.MatrixCursor
import android.os.CancellationSignal
import android.os.Handler
import android.os.Looper
import android.os.ParcelFileDescriptor
import android.provider.DocumentsContract
import android.provider.DocumentsContract.Document
import android.provider.DocumentsContract.Root
import android.provider.DocumentsProvider
import android.system.ErrnoException
import android.system.Os
import android.webkit.MimeTypeMap
import droidmony.Docs
import droidmony.Fleet
import java.io.File
import java.io.FileNotFoundException
import java.io.IOException

/** The user's files of each container in Android's app Files and its file chooser. A document's id is the container's and the path in its folder Docs: "d1/Download/a.pdf". It lives with Droidmony's pages, as HarmonyOS' process ends with HarmonyOS. */
class Shelf : DocumentsProvider() {
    private val c get() = context!!
    override fun onCreate() = true

    private class Place(val docs: Docs, val id: String, val path: String) { val file = docs.file(path); val up get() = if ('/' in path) "$id/${path.substringBeforeLast('/')}" else id; fun id(p: String) = if (p.isEmpty()) id else "$id/$p" }
    private fun place(doc: String): Place = safely(doc) { val id = doc.substringBefore('/'); val d = if (Fleet.valid(id)) docs(c, id) else null; Place(Docs(d ?: throw FileNotFoundException(doc)), id, doc.substringAfter('/', "")).also { if (!it.file.exists()) throw FileNotFoundException(doc) } }
    /** Android passes on only some kinds of exceptions to the other app. */
    private fun <T> safely(doc: String, work: () -> T): T = try { work() } catch (e: FileNotFoundException) { throw e } catch (e: IOException) { throw FileNotFoundException("$doc: ${e.message}") } catch (e: ErrnoException) { throw FileNotFoundException("$doc: ${e.message}") }
    private fun tell(folder: String) = c.contentResolver.notifyChange(DocumentsContract.buildChildDocumentsUri(authority(c), folder), null)

    override fun queryRoots(projection: Array<String>?): Cursor { val m = MatrixCursor(projection ?: ROOT); m.setNotificationUri(c.contentResolver, DocumentsContract.buildRootsUri(authority(c)))
        for (d in Store.all(c)) if (docs(c, d.id) != null) m.newRow().add(Root.COLUMN_ROOT_ID, d.id).add(Root.COLUMN_DOCUMENT_ID, d.id).add(Root.COLUMN_TITLE, "Droidmony").add(Root.COLUMN_SUMMARY, d.name).add(Root.COLUMN_ICON, R.mipmap.icon)
            .add(Root.COLUMN_FLAGS, Root.FLAG_SUPPORTS_CREATE or Root.FLAG_LOCAL_ONLY or Root.FLAG_SUPPORTS_IS_CHILD).add(Root.COLUMN_AVAILABLE_BYTES, Installer.free(c))
        return m }
    private fun row(m: MatrixCursor, p: Place) { val f = p.file; val folder = f.isDirectory; val own = if (p.docs.fixed(p.path)) 0 else Document.FLAG_SUPPORTS_DELETE or Document.FLAG_SUPPORTS_RENAME or Document.FLAG_SUPPORTS_MOVE
        m.newRow().add(Document.COLUMN_DOCUMENT_ID, p.id(p.path)).add(Document.COLUMN_DISPLAY_NAME, if (p.path.isEmpty()) Store.conf(c, p.id)[droidmony.Settings.NAME].ifEmpty { p.id } else f.name).add(Document.COLUMN_MIME_TYPE, if (folder) Document.MIME_TYPE_DIR else type(f.name)).add(Document.COLUMN_SIZE, if (folder) null else f.length())
            .add(Document.COLUMN_LAST_MODIFIED, f.lastModified()).add(Document.COLUMN_FLAGS, own or if (!f.canWrite()) 0 else if (folder) Document.FLAG_DIR_SUPPORTS_CREATE else Document.FLAG_SUPPORTS_WRITE) }
    private fun type(name: String) = MimeTypeMap.getSingleton().getMimeTypeFromExtension(name.substringAfterLast('.', "").lowercase()) ?: "application/octet-stream"
    override fun queryDocument(documentId: String, projection: Array<String>?): Cursor = MatrixCursor(projection ?: DOCUMENT).also { row(it, place(documentId)) }
    override fun queryChildDocuments(parentDocumentId: String, projection: Array<String>?, sortOrder: String?): Cursor { val p = place(parentDocumentId); val m = MatrixCursor(projection ?: DOCUMENT); m.setNotificationUri(c.contentResolver, DocumentsContract.buildChildDocumentsUri(authority(c), parentDocumentId))
        for (x in safely(parentDocumentId) { p.docs.list(p.path) }) try { row(m, Place(p.docs, p.id, x)) } catch (e: IOException) { }; return m }
    override fun isChildDocument(parentDocumentId: String, documentId: String) = documentId.startsWith("$parentDocumentId/") && ".." !in documentId.split('/')
    override fun getDocumentType(documentId: String): String = place(documentId).file.let { if (it.isDirectory) Document.MIME_TYPE_DIR else type(it.name) }

    override fun openDocument(documentId: String, mode: String, signal: CancellationSignal?): ParcelFileDescriptor { val p = place(documentId); if (!p.file.isFile) throw FileNotFoundException(documentId); val how = ParcelFileDescriptor.parseMode(mode)
        return if (how == ParcelFileDescriptor.MODE_READ_ONLY) ParcelFileDescriptor.open(p.file, how) else safely(documentId) { ParcelFileDescriptor.open(p.file, how, Handler(Looper.getMainLooper())) { tell(p.up) } } }

    /** As HarmonyOS makes them: a file all can read, a folder with the rights and the owner (runtime/sys.cc) of the one it is in. */
    override fun createDocument(parentDocumentId: String, mimeType: String, displayName: String): String { val p = place(parentDocumentId); val folder = mimeType == Document.MIME_TYPE_DIR
        val end = if (folder || '.' in displayName) null else MimeTypeMap.getSingleton().getExtensionFromMimeType(mimeType); val x = safely(parentDocumentId) { p.docs.free(p.path, if (end == null) displayName else "$displayName.$end") }; val f = p.docs.file(x)
        return safely(parentDocumentId) { if (!(if (folder) f.mkdir() else f.createNewFile())) throw IOException(f.name); Os.chmod(f.path, if (folder) Os.stat(p.file.path).st_mode and 4095 or 448 else 420)
            if (folder) try { Os.setxattr(f.path, OWNER, Os.getxattr(p.file.path, OWNER), 0) } catch (e: ErrnoException) { } // the folder above has none
            tell(parentDocumentId); p.id(x) } }
    private fun loose(doc: String) = place(doc).also { if (it.docs.fixed(it.path)) throw FileNotFoundException(doc) }
    /** A folder goes with all that is in it; of a link in it only the link. */
    override fun deleteDocument(documentId: String) { val p = loose(documentId); safely(documentId) { Installer.wipe(p.file) }; tell(p.up) }
    private fun carry(from: Place, to: Place, name: String): String = safely(from.path) { val x = to.docs.free(to.path, name); val f = to.docs.file(x); if (f.path.startsWith(from.file.path + "/") || !from.file.renameTo(f)) throw IOException(name); tell(from.up); val at = to.id(to.path); if (at != from.up) tell(at); to.id(x) }
    override fun renameDocument(documentId: String, displayName: String): String? { val p = loose(documentId); return if (Docs.clean(displayName) == p.file.name) null else carry(p, place(p.up), displayName) }
    override fun moveDocument(sourceDocumentId: String, sourceParentDocumentId: String, targetParentDocumentId: String): String { val p = loose(sourceDocumentId); return if (p.up == targetParentDocumentId) sourceDocumentId else carry(p, place(targetParentDocumentId), p.file.name) }

    companion object {
        private const val OWNER = "user.droidmony.owner"
        private val ROOT = arrayOf(Root.COLUMN_ROOT_ID, Root.COLUMN_FLAGS, Root.COLUMN_ICON, Root.COLUMN_TITLE, Root.COLUMN_SUMMARY, Root.COLUMN_DOCUMENT_ID, Root.COLUMN_AVAILABLE_BYTES)
        private val DOCUMENT = arrayOf(Document.COLUMN_DOCUMENT_ID, Document.COLUMN_MIME_TYPE, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_LAST_MODIFIED, Document.COLUMN_FLAGS, Document.COLUMN_SIZE)
        private fun authority(c: Context) = c.packageName + ".documents"
        /** null: HarmonyOS makes the folder when it starts for the first time, and has not yet. */
        private fun docs(c: Context, id: String) = File(Store.root(c, id), Docs.PATH).takeIf { it.isDirectory }
        private var said: List<String>? = null
        /** Tells Android when containers have come, gone or got another name. */
        fun follow(c: Context, all: List<droidmony.Device>) { val now = all.filter { docs(c, it.id) != null }.map { it.id + " " + it.name }; if (now == said) return; said = now; c.contentResolver.notifyChange(DocumentsContract.buildRootsUri(authority(c)), null) }
    }
}
