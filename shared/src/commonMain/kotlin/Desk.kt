package droidmony

import kotlin.math.roundToInt

/** Where HarmonyOS' mouse pointer is on its two screens. It only takes steps, so every place is reached by steps from the last one. The external screen stands to the right of
    the built-in one, both begin at the top: HarmonyOS puts it there until the user arranges the screens in another way. */
class Desk {
    private var w = 1; private var h = 1; private var w2 = 0; private var h2 = 0; private var far = 1.0
    var screen = 0; private set
    private var px = 0.0; private var py = 0.0
    val x get() = px.roundToInt()
    val y get() = py.roundToInt()
    private var known = false

    fun main(width: Int, height: Int) { w = maxOf(1, width); h = maxOf(1, height) }
    /** An external screen of this size came, or went (0). HarmonyOS then puts the pointer somewhere on the built-in one. gain: the dots that one step makes there (Mouse.kt); on the built-in one it is one. */
    fun external(width: Int, height: Int, gain: Double = 1.0) { w2 = width; h2 = height; far = gain; screen = 0; known = false }
    fun forget() { known = false }

    /** The steps, two numbers each, that bring the pointer to this place of this screen. */
    fun go(to: Int, nx: Int, ny: Int): IntArray {
        val s = ArrayList<Int>()
        fun step(dx: Int, dy: Int) { if (dx != 0 || dy != 0) { s += dx; s += dy } }
        fun place(x: Int, y: Int) {
            val g = if (screen == 1) far else 1.0; var dx = ((x - px) / g).roundToInt(); var dy = ((y - py) / g).roundToInt()
            val right = (if (screen == 1) w2 else w) - 1; val bottom = (if (screen == 1) h2 else h) - 1
            // no fraction over an edge: beyond may be the other screen, where a step is another length. At the edge between them HarmonyOS' own rounding needs a little room
            if (screen == 1 && px + dx * g < .05) dx++
            if (px + dx * g > right + .001) dx--
            if (py + dy * g > bottom + .001) dy--
            px += dx * g; py += dy * g
            // an edge with nothing behind it: far beyond, and HarmonyOS' pointer is at the same place again (Mouse.step)
            if (dx < 0 && x <= 0 && screen == 0) { dx -= FAR; px = 0.0 }
            if (dx > 0 && screen == 1 && x >= w2 - 1) { dx += FAR; px = w2 - 1.0 } else if (dx > 0 && w2 == 0 && x >= w - 1) { dx += FAR; px = w - 1.0 }
            if (dy < 0 && y <= 0) { dy -= FAR; py = 0.0 }
            step(dx, dy)
        }
        val back = (OVER / far).roundToInt() + 1
        if (!known) { step(-FAR, -FAR); if (w2 > 0) { step(-back, 0); step(-FAR, -FAR) } /* from whichever screen it was on */; px = 0.0; py = 0.0; known = true; screen = 0 }
        if (to != screen && w2 > 0) {
            val row = ny.coerceIn(0, minOf(h, h2) - 1)
            if (to == 1) { place(w - 1, row); step(OVER, 0); px += OVER - w } else { place(0, row); step(-back, 0); px += w - back * far }
            screen = to
        }
        if (to == screen) place(nx, ny)
        return s.toIntArray()
    }

    companion object { const val FAR = 30000; const val OVER = 8 }
}
