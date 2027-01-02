package droidmony

import java.io.File
import java.io.FileNotFoundException
import java.io.InputStream
import java.nio.file.Files
import java.nio.file.attribute.BasicFileAttributes

/** Check the source again after the picker, before opening the destination for writing. */
object FileExport {
    private fun info(f: File) = Files.readAttributes(f.toPath(), BasicFileAttributes::class.java).also { if (!it.isRegularFile) throw FileNotFoundException(f.name) }

    fun empty(f: File) = info(f).size() == 0L

    /** write returns the byte count after closing the output. A file may grow, shrink or be replaced during the copy. */
    fun copy(f: File, allowEmpty: Boolean, write: (InputStream) -> Long): Boolean {
        val before = info(f); val size = before.size()
        if (size == 0L && !allowEmpty) return false
        f.inputStream().use { input ->
            if (input.channel.size() != size || write(input) != size || input.channel.size() != size) return false
        }
        val after = info(f)
        return after.size() == size && after.lastModifiedTime() == before.lastModifiedTime() && after.fileKey() == before.fileKey()
    }
}
