package moe.n4tsu.ash

import android.app.KeyguardManager
import android.content.Intent
import android.graphics.Bitmap
import android.os.Bundle
import androidx.activity.*
import androidx.activity.compose.setContent
import androidx.compose.animation.core.*
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.*
import androidx.compose.ui.draw.*
import androidx.compose.ui.graphics.*
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.style.*
import androidx.compose.ui.unit.*
import androidx.core.view.*
import moe.n4tsu.ash.ui.Sign

/** A call that rings in HarmonyOS, over the whole screen and over Android's lock. Only to answer it must the phone be unlocked: HarmonyOS' window opens with it. */
class Ring : ComponentActivity() {
    private var call by mutableStateOf("")
    override fun onCreate(b: Bundle?) { super.onCreate(b); setShowWhenLocked(true); setTurnScreenOn(true); enableEdgeToEdge(SystemBarStyle.dark(0), SystemBarStyle.dark(0)); show(intent)
        setContent { MaterialExpressiveTheme(dynamicDarkColorScheme(LocalContext.current), MotionScheme.expressive()) { Calls.of(call)?.let { Page(it) } } } }
    override fun onNewIntent(i: Intent) { super.onNewIntent(i); show(i) }
    override fun onStart() { super.onStart(); Calls.page(call, true) }
    override fun onStop() { super.onStop(); if (!isFinishing) Calls.page(call, false) }
    override fun onDestroy() { super.onDestroy(); if (Calls.ring?.first == call) Calls.ring = null }

    private fun show(i: Intent) { val f = i.getStringExtra("call") ?: return finish(); if (Calls.of(f) == null) return finish(); call = f; Calls.ring = f to { runOnUiThread { if (call == f) finish() } } }
    private fun decline() { Calls.act("reject", call); finish() }
    private fun answer() { val f = call; val open = { startActivity(Calls.window(this, f)); finish() }; val k = getSystemService(KeyguardManager::class.java)
        if (!k.isKeyguardLocked) open() else k.requestDismissKeyguard(this, object : KeyguardManager.KeyguardDismissCallback() { override fun onDismissSucceeded() { open() } }) }

    @Composable private fun Page(c: Calls.Ringing) { val say = Store.say(this)
        Box(Modifier.fillMaxSize().background(Color.Black)) { Behind(c.face ?: c.icon)
            CompositionLocalProvider(LocalContentColor provides Color.White) { BoxWithConstraints(Modifier.fillMaxSize().safeDrawingPadding()) { val low = maxHeight < 560.dp; val face = (minOf(maxWidth, maxHeight) * if (low) .42f else .4f).coerceIn(112.dp, 208.dp)
                if (low) Row(Modifier.fillMaxSize().padding(horizontal = 32.dp), verticalAlignment = Alignment.CenterVertically) { Box(Modifier.weight(1f), Alignment.Center) { Face(c, face) }; Column(Modifier.weight(1.2f), Arrangement.spacedBy(36.dp), Alignment.CenterHorizontally) { Words(c, say); Buttons(c, say) } }
                else Column(Modifier.fillMaxSize(), horizontalAlignment = Alignment.CenterHorizontally) { Spacer(Modifier.weight(.8f)); Face(c, face); Spacer(Modifier.height(44.dp)); Words(c, say); Spacer(Modifier.weight(1.4f)); Buttons(c, say); Spacer(Modifier.height(56.dp)) } } } } }

    /** The caller's picture, or the app's, large and out of focus. */
    @Composable private fun Behind(p: Bitmap?) { val s = MaterialTheme.colorScheme
        if (p == null) Box(Modifier.fillMaxSize().background(Brush.verticalGradient(listOf(s.primaryContainer, s.surfaceContainerLowest)))) else Image(p.asImageBitmap(), null, Modifier.fillMaxSize().scale(1.3f).blur(72.dp), contentScale = ContentScale.Crop, colorFilter = ColorFilter.colorMatrix(ColorMatrix().apply { setToSaturation(1.6f) }))
        Box(Modifier.fillMaxSize().background(Brush.verticalGradient(0f to Color.Black.copy(alpha = .45f), .5f to Color.Black.copy(alpha = .35f), 1f to Color.Black.copy(alpha = .7f)))) }

    @Composable private fun Face(c: Calls.Ringing, size: Dp) { val s = MaterialTheme.colorScheme; val t by rememberInfiniteTransition(label = "rings").animateFloat(0f, 1f, infiniteRepeatable(tween(2600, easing = LinearEasing)), label = "out")
        Box(Modifier.size(size).drawBehind { for (i in 0..1) { val x = (t + i * .5f) % 1; drawCircle(Color.White.copy(alpha = .32f * (1 - x)), this.size.minDimension / 2 * (1 + .42f * x), style = Stroke(2.dp.toPx())) } }, Alignment.Center) {
            if (c.face != null) Image(c.face.asImageBitmap(), null, Modifier.fillMaxSize().clip(CircleShape), contentScale = ContentScale.Crop)
            else Box(Modifier.fillMaxSize().background(s.primaryContainer, CircleShape), Alignment.Center) { val n = c.who.firstOrNull { it.isLetter() }; if (n != null) Text(n.uppercase(), color = s.onPrimaryContainer, fontSize = (size.value * .42f).sp) else Sign(R.drawable.ic_call, null, Modifier.size(size * .4f), s.onPrimaryContainer) }
            c.icon?.let { Image(it.asImageBitmap(), null, Modifier.align(Alignment.BottomEnd).size(size * .28f).clip(CircleShape)) } } }

    @Composable private fun Words(c: Calls.Ringing, say: Say) = Column(Modifier.padding(horizontal = 32.dp), Arrangement.spacedBy(10.dp), Alignment.CenterHorizontally) {
        Text(c.who, style = MaterialTheme.typography.displaySmallEmphasized, textAlign = TextAlign.Center, maxLines = 2, overflow = TextOverflow.Ellipsis)
        Text(listOfNotNull(c.name, say(if (c.video) R.string.incoming_video_call else R.string.incoming_call)).joinToString(" · "), color = Color.White.copy(alpha = .75f), style = MaterialTheme.typography.titleMedium, textAlign = TextAlign.Center, maxLines = 2, overflow = TextOverflow.Ellipsis) }

    @Composable private fun Buttons(c: Calls.Ringing, say: Say) { // the one to answer with moves a little, like a phone that rings
        val turn by rememberInfiniteTransition(label = "rings").animateFloat(0f, 0f, infiniteRepeatable(keyframes { durationMillis = 1800; 0f at 0; -14f at 90; 14f at 210; -14f at 330; 14f at 450; 0f at 560; 0f at 1800 }), label = "turn")
        Row(Modifier.widthIn(max = 380.dp).fillMaxWidth().padding(horizontal = 40.dp), Arrangement.SpaceBetween) { Press(R.drawable.ic_call_end, say(R.string.decline_call), Color(0xffe5453d), 0f, ::decline); Press(if (c.video) R.drawable.ic_videocam else R.drawable.ic_call, say(R.string.answer_call), Color(0xff2aa952), turn, ::answer) } }
    @Composable private fun Press(icon: Int, label: String, colour: Color, turn: Float, todo: () -> Unit) = Column(Modifier.width(96.dp), Arrangement.spacedBy(12.dp), Alignment.CenterHorizontally) {
        FilledIconButton(todo, IconButtonDefaults.shapes(), Modifier.size(80.dp), colors = IconButtonDefaults.filledIconButtonColors(colour, Color.White)) { Sign(icon, label, Modifier.size(36.dp).graphicsLayer { rotationZ = turn }) }
        Text(label, style = MaterialTheme.typography.labelLarge, textAlign = TextAlign.Center, maxLines = 1, overflow = TextOverflow.Ellipsis) }
}
