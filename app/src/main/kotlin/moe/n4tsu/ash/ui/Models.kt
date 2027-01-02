package moe.n4tsu.ash.ui

import androidx.compose.animation.*
import androidx.compose.animation.core.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.*
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.*
import androidx.compose.ui.graphics.drawscope.CanvasDrawScope
import androidx.compose.ui.layout.Layout
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.*
import androidx.compose.ui.unit.*
import androidx.compose.ui.util.lerp
import kotlin.math.roundToInt
import moe.n4tsu.ash.R
import droidmony.*

private val kinds = listOf("phone" to R.string.phones, "tablet" to R.string.tablets, "pc" to R.string.computers)

/** The devices whose HarmonyOS can be had, one kind at a time. The chosen one is open, with its picture; the others are a line each, so that the list may grow. */
@Composable fun Models(all: List<Offer>, now: String, set: (String) -> Unit) { val m = MaterialTheme.motionScheme
    val there = kinds.filter { (k, _) -> all.any { it.kind == k } }; var shelf by rememberSaveable { mutableStateOf(all.firstOrNull { it.id == now }?.kind ?: there.first().first) }
    Choice(there.map { (k, n) -> k to t(n) }, shelf, even = true) { k -> shelf = k; set(all.first { it.kind == k }.id) }
    AnimatedContent(shelf, Modifier.fillMaxWidth(), {
        val to = if (kinds.indexOfFirst { it.first == targetState } > kinds.indexOfFirst { it.first == initialState }) AnimatedContentTransitionScope.SlideDirection.Start else AnimatedContentTransitionScope.SlideDirection.End
        (slideIntoContainer(to, m.defaultSpatialSpec()) + fadeIn(m.defaultEffectsSpec())) togetherWith (slideOutOfContainer(to, m.defaultSpatialSpec()) + fadeOut(m.defaultEffectsSpec())) }, label = "kind") { k ->
        val last = remember { arrayOf(now) }; if (k == shelf) last[0] = now // the kind that fades away stays as it was
        Column(Modifier.selectableGroup(), Arrangement.spacedBy(8.dp)) { for (o in all) if (o.kind == k) key(o.id) { Model(o, o.id == last[0]) { set(o.id) } } } } }

@Composable private fun Model(o: Offer, on: Boolean, pick: () -> Unit) { val m = MaterialTheme.motionScheme; val s = MaterialTheme.colorScheme
    val back by animateColorAsState(if (on) s.primaryContainer else s.surfaceBright, m.defaultEffectsSpec(), label = "model"); val round by animateDpAsState(if (on) 36.dp else 24.dp, m.fastSpatialSpec(), label = "model")
    Card(pick, Modifier.fillMaxWidth().semantics { role = Role.RadioButton; selected = on }, shape = RoundedCornerShape(round.coerceAtLeast(0.dp)), colors = CardDefaults.cardColors(back, if (on) s.onPrimaryContainer else s.onSurface)) {
        Opening(on, { Picture(o, LARGE) }, { Text(ltr(o.name), maxLines = 1, style = MaterialTheme.typography.headlineSmallEmphasized) }, { Text(ltr(o.version + " · " + Meter.size(o.size)), style = MaterialTheme.typography.bodyMedium) },
            { Box(if (on) Modifier else Modifier.clearAndSetSemantics {}) { about(o)?.let { Text(t(it), Modifier.padding(top = 8.dp), style = MaterialTheme.typography.bodyMedium) } } }, { RadioButton(on, null) }) } }

private const val LARGE = 1.7f; private const val SMALL = .54f
/** From a line to an open card and back: the same picture and the same name grow and move there, nothing is taken away and put in again. */
@Composable private fun Opening(on: Boolean, picture: @Composable () -> Unit, name: @Composable () -> Unit, size: @Composable () -> Unit, about: @Composable () -> Unit, radio: @Composable () -> Unit) {
    val open = animateFloatAsState(if (on) 1f else 0f, MaterialTheme.motionScheme.defaultSpatialSpec(), label = "open")
    Layout(listOf(picture, name, size, about, radio), Modifier.fillMaxWidth()) { parts, c -> val f = open.value; val w = c.maxWidth; val side = 20.dp.roundToPx(); val gap = 16.dp.roundToPx(); val box = 52.dp.roundToPx(); val line = 2.dp.roundToPx(); val free = Constraints()
        val r = parts[4].first().measure(free); val wide = Constraints(maxWidth = maxOf(0, w - side * 2 - gap - r.width)); val beside = Constraints(maxWidth = maxOf(0, wide.maxWidth - box - gap))
        val p = parts[0].first().measure(free); val n = parts[1].first().measure(wide); val z = parts[2].first().measure(if (on) wide else beside); val a = parts[3].first().measure(wide)
        val g = f * f; val t = ((f - .3f) / .7f).coerceIn(0f, 1f); val s = t * t * (3 - 2 * t) // the name first goes below the picture, and only then to the side
        val k = lerp(SMALL / LARGE, 1f, g); val kn = lerp(2 / 3f, 1f, f)
        val shutText = n.height * 2 / 3f + line + z.height; val shut = maxOf(box.toFloat(), shutText, r.height.toFloat()) + 24.dp.toPx()
        val openText = n.height + line + z.height + a.height; val top = 54.dp.toPx() + p.height; val full = top + openText + 18.dp.toPx()
        val x = lerp(side + (box - p.width * SMALL / LARGE) / 2, (w - p.width) / 2f, s); val y = lerp((shut - p.height * SMALL / LARGE) / 2, 28.dp.toPx(), g)
        val tx = lerp((side + box + gap).toFloat(), side.toFloat(), s); val ty = lerp((shut - shutText) / 2, top, f); val zy = ty + n.height * kn + line
        layout(w, lerp(shut, full, f).roundToInt().coerceAtLeast(0)) { val from = TransformOrigin(if (layoutDirection == LayoutDirection.Rtl) 1f else 0f, 0f)
            p.placeRelativeWithLayer(x.roundToInt(), y.roundToInt()) { scaleX = k; scaleY = k; transformOrigin = from }
            n.placeRelativeWithLayer(tx.roundToInt(), ty.roundToInt()) { scaleX = kn; scaleY = kn; transformOrigin = from }
            z.placeRelative(tx.roundToInt(), zy.roundToInt())
            a.placeRelativeWithLayer(tx.roundToInt(), (zy + z.height).roundToInt()) { alpha = ((f - .5f) * 2).coerceIn(0f, 1f) }
            r.placeRelative(w - side - r.width, (lerp(shut / 2, top + openText / 2f, f) - r.height / 2f).roundToInt()) } } }
private fun about(o: Offer) = when (o.body) { "fold" -> R.string.fold_about; "edge" -> R.string.edge_about; else -> null }

/** The device as it is drawn for a container, `k` times as large, with a wallpaper of its own. */
@Composable private fun Picture(o: Offer, k: Float) { val d = LocalDensity.current; val p = remember(o.id) { paper(o) }
    CompositionLocalProvider(LocalDensity provides Density(d.density * k, d.fontScale)) { DeviceFrame(p, when (o.body) { "fold" -> Form.FOLD; "edge" -> Form.DESK; "tablet" -> Form.TABLET; "pc" -> Form.LAPTOP; else -> Form.HAND }) } }

/** A sunrise, for each device in a colour far from that of the one before it: nothing of it is HUAWEI's. */
private fun paper(o: Offer): ImageBitmap { val (w, h) = when (o.body) { "phone" -> 284 to 620; "fold" -> 560 to 612; else -> 640 to 424 }; val z = Size(w.toFloat(), h.toFloat()); val hue = (235 + 137.5f * Firmware.offers.indexOf(o)).mod(360f); fun c(by: Float, s: Float, v: Float) = Color.hsv((hue + by) % 360, s, v)
    val b = ImageBitmap(w, h); CanvasDrawScope().draw(Density(1f), LayoutDirection.Ltr, Canvas(b), z) {
        drawRect(Brush.verticalGradient(listOf(c(0f, .75f, .34f), c(24f, .62f, .72f), c(52f, .40f, .98f))))
        val r = maxOf(w, h) * .78f; val at = Offset(w * .5f, h * .62f + r); drawCircle(Brush.radialGradient(0f to c(30f, .8f, .30f), .86f to c(18f, .78f, .46f), .985f to c(48f, .35f, 1f), 1f to Color.White, center = at, radius = r), r, at)
        drawCircle(Brush.radialGradient(listOf(Color.White.copy(alpha = .5f), Color.Transparent), Offset(w * .5f, h * .6f), w * .55f), w * .55f, Offset(w * .5f, h * .6f)) }
    return b }
