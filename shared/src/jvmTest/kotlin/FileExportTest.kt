import droidmony.FileExport
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.IOException
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.nio.file.attribute.FileTime
import kotlin.test.*

class FileExportTest {
    private val dir = Files.createTempDirectory("export").toFile()
    private val f = File(dir, "photo.jpg").apply { writeText("abc") }
    @AfterTest fun clear() { dir.deleteRecursively() }

    @Test fun finishedAfterListing() {
        f.writeBytes(byteArrayOf()); assertTrue(FileExport.empty(f))
        val data = ByteArray(1001545) { it.toByte() }; f.writeBytes(data)
        val out = ByteArrayOutputStream()
        assertTrue(FileExport.copy(f, false) { it.copyTo(out) })
        assertContentEquals(data, out.toByteArray())
    }
    @Test fun emptyNeedsConsent() {
        assertFalse(FileExport.empty(f)); f.writeBytes(byteArrayOf())
        assertFalse(FileExport.copy(f, false) { fail("opened the destination") })
        assertTrue(FileExport.copy(f, true) { it.copyTo(ByteArrayOutputStream()) })
    }
    @Test fun shortCopy() {
        assertFalse(FileExport.copy(f, false) { 0L })
        assertFalse(FileExport.copy(f, false) { it.read(ByteArray(2)).toLong() })
    }
    @Test fun rewritten() {
        val later = FileTime.fromMillis(f.lastModified() + 5000)
        assertFalse(FileExport.copy(f, false) { val n = it.copyTo(ByteArrayOutputStream()); f.writeText("xyz"); Files.setLastModifiedTime(f.toPath(), later); n })
    }
    @Test fun changedLength() {
        for (s in listOf("abcdef", "")) {
            f.writeText("abc")
            assertFalse(FileExport.copy(f, false) { val n = it.copyTo(ByteArrayOutputStream()); f.writeText(s); n })
        }
    }
    @Test fun replaced() {
        val next = File(dir, "next").apply { writeText("def") }
        Files.setLastModifiedTime(next.toPath(), Files.getLastModifiedTime(f.toPath()))
        assertFalse(FileExport.copy(f, false) { val n = it.copyTo(ByteArrayOutputStream()); Files.move(next.toPath(), f.toPath(), StandardCopyOption.REPLACE_EXISTING); n })
    }
    @Test fun missingSource() {
        f.delete()
        assertFailsWith<IOException> { FileExport.copy(f, false) { fail("opened the destination") } }
    }
    @Test fun writeFailed() { assertFailsWith<IOException> { FileExport.copy(f, false) { throw IOException() } } }
}
