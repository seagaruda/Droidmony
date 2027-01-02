import droidmony.Desk
import kotlin.math.roundToInt
import kotlin.test.*

class DeskTest {
    /** Two screens side by side that follow steps as HarmonyOS does: over an edge only where the other screen is, else to a stop. */
    private class Two(val w: Int, val h: Int, val w2: Int, val h2: Int, val g2: Double = 1.0) {
        var screen = 0; var px = 333.0; var py = 222.0; val x get() = px.roundToInt(); val y get() = py.roundToInt()
        fun take(s: IntArray) { for (i in s.indices step 2) {
            val g = if (screen == 1) g2 else 1.0; val dx = s[i] * g; val dy = s[i + 1] * g; val ax = px + dx + if (screen == 1) w else 0; val ay = py + dy
            if (ax >= 0 && ax < w && ay >= 0 && ay < h) { screen = 0; px = ax; py = ay }
            else if (ax >= w && ax < w + w2 && ay >= 0 && ay < h2) { screen = 1; px = ax - w; py = ay }
            else { px = (px + dx).coerceIn(0.0, (if (screen == 0) w else w2) - 1.0); py = ay.coerceIn(0.0, (if (screen == 0) h else h2) - 1.0) } } }
    }

    @Test fun anotherGainOnTheExternalScreen() {
        for (g in listOf(.7, 1.0, 1.42, 1.7)) { val d = Desk(); val t = Two(2340, 1080, 3840, 2160, g); d.main(2340, 1080); d.external(3840, 2160, g); val r = kotlin.random.Random(5)
            for (i in 0..5000) { val s = if (i % 40 < 20) 0 else 1; val x = r.nextInt(if (s == 0) 2340 else 3840); val y = r.nextInt(if (s == 0) 1080 else 2160)
                t.take(d.go(s, x, y)); assertEquals(s, t.screen, "gain $g, $i"); val off = maxOf(1.0, g) + .1; assertTrue(kotlin.math.abs(t.px - x) <= off && kotlin.math.abs(t.py - y) <= off, "gain $g, $i: ${t.px},${t.py} for $x,$y") } }
    }
    @Test fun reachesBothScreens() {
        for ((w2, h2) in listOf(1920 to 1080, 3840 to 2160, 1000 to 700)) {
            val d = Desk(); val t = Two(2340, 1080, w2, h2); d.main(2340, 1080); d.external(w2, h2)
            for ((s, x, y) in listOf(Triple(0, 5, 5), Triple(1, 10, 20), Triple(1, w2 - 1, h2 - 1), Triple(0, 2339, 1079), Triple(1, 1, h2 - 1), Triple(0, 0, 0))) {
                t.take(d.go(s, x, y)); assertEquals(Triple(s, x, y), Triple(t.screen, t.x, t.y)); assertEquals(s, d.screen) }
        }
    }
    @Test fun oneScreenOnly() {
        val d = Desk(); val t = Two(2340, 1080, 0, 0); d.main(2340, 1080)
        t.take(d.go(0, 40, 50)); assertEquals(40 to 50, t.x to t.y)
        d.go(1, 9, 9); assertEquals(0, d.screen); assertEquals(0, d.go(0, d.x, d.y).size)
    }
    @Test fun findsItselfAgain() {
        val d = Desk(); val t = Two(2340, 1080, 1920, 1080); d.main(2340, 1080); d.external(1920, 1080)
        t.take(d.go(1, 700, 600)); d.forget(); t.take(d.go(1, 30, 40)); assertEquals(Triple(1, 30, 40), Triple(t.screen, t.x, t.y))
        d.external(0, 0); t.screen = 0; t.px = 9.0; t.py = 9.0; t.take(d.go(0, 100, 100)); assertEquals(Triple(0, 100, 100), Triple(t.screen, t.x, t.y))
    }
}
