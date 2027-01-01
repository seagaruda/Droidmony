import droidmony.Docs
import java.io.File
import java.io.FileNotFoundException
import java.nio.file.Files
import kotlin.test.*

class DocsTest {
    private val d = Files.createTempDirectory("docs").toFile().canonicalFile; private val top = File(d, "Docs"); private val docs by lazy { Docs(top) }
    @BeforeTest fun make() { for (n in listOf("Download/sub", "Documents", "Desktop", ".Trash", "appdata/el2")) File(top, n).mkdirs(); File(top, "Download/a.txt").writeText("a"); File(top, "Download/.part").writeText("p"); File(d, "secret").writeText("s")
        Files.createSymbolicLink(File(top, "Download/out").toPath(), d.toPath()); Files.createSymbolicLink(File(top, "Download/file").toPath(), File(d, "secret").toPath()); Files.createSymbolicLink(File(top, "Download/gone").toPath(), File(d, "nothing").toPath()) }
    @AfterTest fun clear() { Files.walk(d.toPath()).use { w -> w.sorted(Comparator.reverseOrder()).forEach(Files::delete) } }

    @Test fun shown() { assertEquals(listOf("Desktop", "Documents", "Download"), docs.list("")); assertEquals(listOf("Download/a.txt", "Download/sub"), docs.list("Download")); assertEquals(emptyList(), docs.list("Download/sub")) }
    @Test fun inside() {
        assertEquals(top, docs.file("")); assertEquals("a", docs.file("Download/a.txt").readText())
        for (p in listOf("..", "../secret", "Download/../../secret", "Download/./a.txt", "/Download", "Download/", "Download//a.txt", "Download/out", "Download/out/secret", "Download/file", ".Trash", "appdata", "appdata/el2", "Download/.part")) assertFailsWith<FileNotFoundException>(p) { docs.file(p) }
        assertFailsWith<FileNotFoundException> { docs.list("Download/out") }; assertFailsWith<FileNotFoundException> { docs.list("Download/a.txt") }
    }
    @Test fun names() {
        assertEquals("Download/b.txt", docs.free("Download", "b.txt")); assertEquals("Download/a (1).txt", docs.free("Download", "a.txt")); assertEquals("Download/sub (1)", docs.free("Download", "sub")); assertEquals("Download/gone (1)", docs.free("Download", "gone")); assertEquals("x", docs.free("", "x"))
        for ((n, c) in listOf("." to "_", ".." to "_.", "" to "_", " " to "_", "../x" to "_._x", "a/b" to "a_b", "a\nb" to "a_b", ".hidden" to "_hidden", " a b " to "a b")) assertEquals(c, Docs.clean(n))
        assertFailsWith<FileNotFoundException> { docs.free("Download/a.txt", "b") }; assertFailsWith<FileNotFoundException> { docs.free("Download/out", "b") }; assertFailsWith<FileNotFoundException> { docs.free("", "HO_DATA_EXT_MISC") }
    }
    @Test fun kept() { for (p in listOf("", "Download", "Documents", "Desktop")) assertTrue(docs.fixed(p)); for (p in listOf("Download/a.txt", "Documents/Download", "Mine")) assertFalse(docs.fixed(p)) }
}
