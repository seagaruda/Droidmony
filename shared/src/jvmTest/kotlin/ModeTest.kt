import droidmony.Mode
import java.io.File
import kotlin.test.*

/** The MatePad Edge: tablet or computer. */
class ModeTest {
    @Test fun firmware() { assertTrue(Mode.turns("const.product.model=QXS-W00\nconst.window.support_window_pcmode_switch=true\n")); assertFalse(Mode.turns("const.window.support_window_pcmode_switch=false\n")); assertFalse(Mode.turns("")) }
    @Test fun now() { val d = File.createTempFile("mode", "").also { it.delete() }; try { assertFalse(Mode.desk(d)); val f = File(d, "data/service/el1/startup/parameters/public_persist_parameters"); f.parentFile.mkdirs()
        f.writeText("persist.a=1\npersist.sceneboard.ispcmode=true\npersist.b=2\n"); assertTrue(Mode.desk(d)); f.writeText("persist.sceneboard.ispcmode=false\n"); assertFalse(Mode.desk(d)) } finally { d.deleteRecursively() } }
}
