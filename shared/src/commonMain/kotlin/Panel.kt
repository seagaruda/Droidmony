package droidmony

import kotlin.math.abs
import kotlin.math.roundToInt

/** A rectangular top display cutout in portrait pixels (left, top, width, height). */
data class Cutout(val left: Int, val top: Int, val width: Int, val height: Int) {
    val right get() = left + width
    val bottom get() = top + height
    fun area(): String = "$left $top $width $height"
    fun path(): String = "M$left $top L$right $top v $height h -$width Z"
}

/** The inverse of native/rotation.h. Android turns the window, not the panel or its touch axes. */
class Panel(private val width: Int, private val height: Int, w: Int, h: Int, val rotation: Int) {
    private val across = if (rotation % 2 == 0) width else height
    private val down = if (rotation % 2 == 0) height else width
    private val scale = minOf(w.toDouble() / across, h.toDouble() / down)
    private val left = (w - across * scale) / 2
    private val top = (h - down * scale) / 2
    val lastColumn get() = across - 1
    val lastRow get() = down - 1

    fun contains(x: Float, y: Float) = x >= left && y >= top && x < left + across * scale && y < top + down * scale
    fun column(x: Float) = ((x - left) / scale).roundToInt().coerceIn(0, across - 1)
    fun row(y: Float) = ((y - top) / scale).roundToInt().coerceIn(0, down - 1)
    fun x(x: Float, y: Float) = when (rotation) {
        1 -> width - 1 - row(y); 2 -> width - 1 - column(x); 3 -> row(y); else -> column(x)
    }
    fun y(x: Float, y: Float) = when (rotation) {
        1 -> column(x); 2 -> height - 1 - row(y); 3 -> height - 1 - column(x); else -> row(y)
    }

    companion object {
        private val cutoutAreaTag = Regex("<cutoutArea\\b[^>]*/>|<cutoutArea\\b[^>]*>[^<]*</cutoutArea>")
        private val cutoutPathTag = Regex("<defaultDisplayCutoutPath\\b[^>]*/>|<defaultDisplayCutoutPath\\b[^>]*>[^<]*</defaultDisplayCutoutPath>")

        /** OrientationEventListener counts clockwise, Display.getRotation() the other way. Ignore flat and diagonal readings. */
        fun posture(degrees: Int): Int {
            if (degrees !in 0..359 || degrees % 90 in 31..59) return -1
            return ((360 - degrees + 45) / 90) % 4
        }

        /** Physical PPI when Android reports plausible xdpi/ydpi, falling back to logical densityDpi. */
        fun physicalPpi(xdpi: Float, ydpi: Float, densityDpi: Int): Int {
            val valid = xdpi in 100f..800f && ydpi in 100f..800f && maxOf(xdpi, ydpi) / minOf(xdpi, ydpi) < 1.5f
            return if (valid) ((xdpi + ydpi) / 2f).roundToInt() else densityDpi.coerceIn(120, 640)
        }

        /** Default logical desktop height (dp) for HarmonyOS PC: 600 dp minimum on phones, ~160 dp/inch on tablets. */
        fun pcBaseSize(shortPx: Int, ppi: Int): Int {
            val phys = if (shortPx > 0 && ppi in 100..800) (shortPx * 160f / ppi).roundToInt() else 600
            return maxOf(600, ((phys + 10) / 20) * 20)
        }

        /** The four desktop space choices (large text, usual/auto, wide, widest) scaled for this screen. */
        fun pcSizes(shortPx: Int, ppi: Int): List<String> {
            val base = pcBaseSize(shortPx, ppi)
            fun step(m: Float) = (((base * m) + 10f) / 20f).toInt() * 20
            return listOf("${step(0.8f)}", "auto", "${step(1.2f)}", "${step(1.4f)}")
        }

        /** Which of the four is marked: "usual" was kept as a number before it became "auto". */
        fun pcChoice(shortPx: Int, ppi: Int, setting: String): String =
            if (setting !in pcSizes(shortPx, ppi) && setting.toIntOrNull() == pcBaseSize(shortPx, ppi)) "auto" else setting

        /** Resolve Settings.SIZE ("auto" or numeric dp height) to the <dpi> in display_manager_config.xml. */
        fun pcDpi(shortPx: Int, ppi: Int, setting: String): Int {
            val size = setting.toIntOrNull()?.coerceAtLeast(300) ?: pcBaseSize(shortPx, ppi)
            return (shortPx * 160f / size).roundToInt().coerceIn(80, 640)
        }

        /** Settings.UNITS to the <dpi> of a phone: how many units wide its screen is for HarmonyOS, 360 as on HUAWEI's own. HarmonyOS itself takes 80 to 1000. */
        fun phoneDpi(shortPx: Int, setting: String): Int = when (setting) {
            "small" -> (shortPx * 160f / 411).roundToInt().coerceIn(80, 640)
            "large" -> (shortPx * 160f / 330).roundToInt().coerceIn(80, 1000)
            else -> (shortPx * 160f / 360).roundToInt().coerceIn(80, 640)
        }

        /** The radius of the screen's corners in HarmonyOS' units; "" if Android does not name one. */
        fun corner(px: Int, dpi: Int): String = if (px <= 0) "" else "${(px * 1600f / dpi).roundToInt() / 10f}"

        /** Maps a cutout rectangle from Android's rotated display coordinates back to portrait (rotation 0) panel coordinates. */
        fun unrotateCutout(c: Cutout?, portraitW: Int, portraitH: Int, rotation: Int): Cutout? {
            if (c == null || c.width <= 0 || c.height <= 0) return null
            return when (rotation and 3) {
                1 -> Cutout(portraitW - c.bottom, c.left, c.height, c.width)
                2 -> Cutout(portraitW - c.right, portraitH - c.bottom, c.width, c.height)
                3 -> Cutout(c.top, portraitH - c.right, c.height, c.width)
                else -> c
            }
        }

        /**
         * Resolves the top cutout written to HarmonyOS' display_manager_config.xml for a phone screen of portrait width `screenWidth`.
         * - "auto" (default): uses Android's exact cutout path bounds when strictly inside `boundingTop` (preserving `top > 0` on real punch-holes), otherwise `boundingTop`, of which a strip becomes a hole.
         * - "center" (opt-in): keeps an existing centered floating punch-hole (or recovers `top = bottom - width` when a ROM clamps a single punch-hole's top to 0), otherwise synthesizes a screen-scaled centered punch-hole (`top > 0`) so HarmonyOS centers Live View.
         * - "none": clears the cutout.
         * `line` is the middle of what stands in Android's status bar: manufacturers put it at the height of the hole. Needed where a strip is as high as the status bar and says nothing about the hole's height.
         */
        fun cutout(mode: String, screenWidth: Int, boundingTop: Cutout?, pathBounds: Cutout?, line: Int? = null): Cutout? {
            if (mode == "none" || screenWidth <= 0) return null
            val validTop = boundingTop?.takeIf { it.width > 0 && it.height > 0 && it.left >= 0 && it.top >= 0 && it.right <= screenWidth }
            val named = if (validTop != null && pathBounds != null &&
                pathBounds.width > 0 && pathBounds.height > 0 &&
                pathBounds.left >= 0 && pathBounds.top >= 0 && pathBounds.right <= screenWidth &&
                pathBounds.left >= validTop.left - 2 && pathBounds.top >= validTop.top - 2 &&
                pathBounds.right <= validTop.right + 2 && pathBounds.bottom <= validTop.bottom + 2
            ) pathBounds else validTop
            val detected = named?.let { hole(it, screenWidth, line) ?: it }

            if (mode != "center") return detected

            val centerTol = maxOf(4, screenWidth / 30)
            fun isCentered(c: Cutout) = abs((c.left + c.right) - screenWidth) <= centerTol && c.width in (screenWidth / 30)..(screenWidth / 3)
            if (detected != null && isCentered(detected)) {
                if (detected.top > 0) return detected
            }

            // HarmonyOS phone logical width is 360 dp: ~19.5 dp diameter punch-hole inset ~9.5 dp from top.
            val d = (screenWidth * 19.5f / 360f).roundToInt().coerceAtLeast(16)
            val defaultTop = (screenWidth * 9.5f / 360f).roundToInt().coerceAtLeast(1)
            val top = if (detected != null && isCentered(detected) && detected.bottom > d) {
                minOf(defaultTop, detected.bottom - d).coerceAtLeast(1)
            } else defaultTop
            return Cutout((screenWidth - d) / 2, top, d, d)
        }

        /** Some phones name a strip from the upper edge down instead of their round hole. HarmonyOS takes that for a notch and puts its live capsule beside it, not around it. The hole is as wide as the strip. */
        private fun hole(c: Cutout, screenWidth: Int, line: Int?): Cutout? {
            val d = c.width; if (c.top != 0 || d !in screenWidth / 30..screenWidth / 6 || c.height !in d + 1..d * 3) return null
            return Cutout(c.left, if (line != null) (line - d / 2).coerceIn(1, c.height - d) else c.height - d, d, d)
        }

        /** Writes `cutout` into display_manager_config.xml, normalizing any whitespace or self-closing tag variants. */
        fun applyCutout(xml: String, cutout: Cutout?): String {
            val area = "<cutoutArea>${cutout?.area() ?: "0 0 0 0"}</cutoutArea>"
            val path = "<defaultDisplayCutoutPath>${cutout?.path() ?: ""}</defaultDisplayCutoutPath>"
            return xml.replaceFirst(cutoutAreaTag, area).replaceFirst(cutoutPathTag, path)
        }
    }
}
