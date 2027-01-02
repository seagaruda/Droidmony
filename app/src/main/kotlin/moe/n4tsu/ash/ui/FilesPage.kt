package moe.n4tsu.ash.ui

import android.os.FileObserver
import android.os.ParcelFileDescriptor
import androidx.activity.compose.*
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.*
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.*
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.*
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import kotlinx.coroutines.channels.Channel
import moe.n4tsu.ash.*
import moe.n4tsu.ash.R
import droidmony.*
import droidmony.State
import kotlinx.coroutines.*
import java.io.IOException

@Composable fun FilesPage(d: Device, back: () -> Unit) { val l = LocalLive.current; val c = LocalContext.current; val scope = rememberCoroutineScope(); val tree = remember(d.id) { Tree(c, d.id) }; var path by rememberSaveable { mutableStateOf("") }; var file by rememberSaveable { mutableStateOf<String?>(null) }; var round by remember { mutableIntStateOf(0) }; val bar = remember { SnackbarHostState() }
    val files = if (file == null) entries(tree, path, round) else null
    val up = { path = path.substringBeforeLast('/', "") }; BackHandler(path.isNotEmpty() && file == null) { up() }
    val put = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { u -> if (u != null) scope.launch { val n = c.contentResolver.query(u, arrayOf(android.provider.OpenableColumns.DISPLAY_NAME), null, null, null)?.use { if (it.moveToFirst()) it.getString(0) else null }?.substringAfterLast('/') ?: "file"
        val r = withContext(Dispatchers.IO) { runCatching { tree.write(if (path.isEmpty()) n else "$path/$n") { o -> (c.contentResolver.openInputStream(u) ?: throw IOException(n)).use { it.copyTo(o) } } } }; round++; bar.showSnackbar(r.exceptionOrNull()?.message ?: l.t(R.string.added_files, n)) } }
    file?.let { f -> Editor(d, tree, f, { file = null; round++ }); return }
    Page(t(R.string.files), back, "/$path", actions = { IconButton({ put.launch(arrayOf("*/*")) }, shapes = IconButtonDefaults.shapes()) { Sign(R.drawable.ic_upload_file, t(R.string.add_a_file_to_this)) } }, bottom = { SnackbarHost(bar, Modifier.navigationBarsPadding()) }) { p ->
        val r = files; LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(16.dp, p.calculateTopPadding() + 8.dp, 16.dp, p.calculateBottomPadding() + 16.dp), verticalArrangement = Arrangement.spacedBy(ListItemDefaults.SegmentedGap)) {
            val e = r?.getOrNull() ?: emptyList(); val n = e.size + 1; val off = if (path.isEmpty()) 0 else 1
            if (path.isNotEmpty()) item("..") { Entry("..", R.drawable.ic_arrow_upward, "/" + path.substringBeforeLast('/', ""), 0, n, open = up) }
            if (r == null) item { Box(Modifier.fillMaxWidth().padding(48.dp), Alignment.Center) { Busy(36.dp) } } else r.exceptionOrNull()?.let { x -> item { Nothing(R.drawable.ic_lock, t(R.string.not_readable), x.message ?: "") } }
            items(e.size, { e[it].name }) { i -> val f = e[i]; Entry(f.name, if (f.folder) R.drawable.ic_folder else R.drawable.ic_draft, (if (f.folder) "" else Meter.size(f.size) + " · ") + (f.link?.let { "→ $it" } ?: java.text.DateFormat.getDateInstance().format(f.time)), i + off, e.size + off) { if (f.folder) path = f.path else file = f.path } } } } }
@Composable private fun Entry(name: String, icon: Int, below: String, i: Int, n: Int, open: () -> Unit) = SegmentedListItem(open, ListItemDefaults.segmentedShapes(i, maxOf(n, i + 1)), colors = ListItemDefaults.segmentedColors(containerColor = MaterialTheme.colorScheme.surfaceBright), leadingContent = { Sign(icon, tint = MaterialTheme.colorScheme.primary) }, supportingContent = { Text(below, maxLines = 1) }) { Text(name) }

@Composable private fun Editor(d: Device, tree: Tree, path: String, close: () -> Unit) { val l = LocalLive.current; val c = LocalContext.current; val scope = rememberCoroutineScope(); val most = 400000; val bar = remember { SnackbarHostState() }; var again by remember { mutableIntStateOf(0) }; var gone by remember { mutableStateOf(false) }; var leave by remember { mutableStateOf(false) }; var menu by remember { mutableStateOf(false) }
    val was by produceState<Result<String?>?>(null, path, again) { value = withContext(Dispatchers.IO) { runCatching { val f = tree.real(path); if (f.length() > most) null else { val b = f.readBytes(); if (b.any { it == 0.toByte() }) null else { val s = String(b); if (s.toByteArray().contentEquals(b)) s else null } } } } }
    var text by remember { mutableStateOf<String?>(null) }; LaunchedEffect(was) { text = was?.getOrNull() }; val changed = text != null && text != was?.getOrNull(); val kept = remember(again) { runCatching { tree.backup(path) != null }.getOrDefault(false) }; val shared = remember(again) { runCatching { tree.shared(path) }.getOrDefault(false) }; val users = Fleet.users(d.id, l.devices).size
    val out = { if (changed) leave = true else close() }; BackHandler { out() }
    if (leave) Sure(t(R.string.discard_the_changes), "/$path", t(R.string.discard), true, { leave = false }) { close() }
    if (gone) Sure(t(R.string.delete_files, path.substringAfterLast('/')), "/$path", t(R.string.delete_device), true, { gone = false }) { scope.launch { val r = withContext(Dispatchers.IO) { runCatching { tree.delete(path) } }; r.exceptionOrNull()?.let { bar.showSnackbar(it.message ?: "$it") } ?: close() } }
    var confirmEmpty by rememberSaveable(path) { mutableStateOf(false) }
    var allowEmpty by rememberSaveable(path) { mutableStateOf(false) }
    val save = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/octet-stream")) { u ->
        val approved = allowEmpty; allowEmpty = false
        if (u != null) scope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching {
                    FileExport.copy(tree.real(path), approved) { input ->
                        val fd = c.contentResolver.openFileDescriptor(u, "wt") ?: throw IOException()
                        ParcelFileDescriptor.AutoCloseOutputStream(fd).use { output ->
                            val count = input.copyTo(output); output.flush()
                            val size = fd.statSize // A pipe has no known size.
                            if (size >= 0 && size != count) throw IOException()
                            count
                        }
                    }
                }
            }
            bar.showSnackbar(if (result.getOrDefault(false)) l.t(R.string.saved) else result.exceptionOrNull()?.message ?: l.t(R.string.export_incomplete))
        }
    }
    fun export() {
        menu = false
        scope.launch {
            val empty = withContext(Dispatchers.IO) { runCatching { FileExport.empty(tree.real(path)) } }
            when (empty.getOrNull()) {
                null -> bar.showSnackbar(l.t(R.string.not_readable))
                true -> confirmEmpty = true
                false -> save.launch(path.substringAfterLast('/'))
            }
        }
    }
    if (confirmEmpty) Sure(t(R.string.save_empty_file), t(R.string.empty_file_note), t(R.string.save_to_android), close = { confirmEmpty = false }) {
        confirmEmpty = false; allowEmpty = true; save.launch(path.substringAfterLast('/'))
    }
    Page(path.substringAfterLast('/'), out, "/$path", actions = { if (changed) FilledIconButton({ scope.launch { val t = text!!; val r = withContext(Dispatchers.IO) { runCatching { tree.write(path) { it.write(t.toByteArray()) } } }; if (r.isSuccess) again++; bar.showSnackbar(r.exceptionOrNull()?.message ?: l.t(R.string.saved_most_files_are_read)) } }, shapes = IconButtonDefaults.shapes()) { Sign(R.drawable.ic_save, t(R.string.save)) }
        IconButton({ menu = true }, shapes = IconButtonDefaults.shapes()) { Sign(R.drawable.ic_more_vert, t(R.string.more)) }
        DropdownMenu(menu, { menu = false }, shape = MaterialTheme.shapes.large) { DropdownMenuItem({ Text(t(R.string.save_to_android)) }, ::export, leadingIcon = { Sign(R.drawable.ic_download) }); DropdownMenuItem({ Text(t(R.string.back_to_the_original)) }, { menu = false; scope.launch { val r = withContext(Dispatchers.IO) { runCatching { tree.restore(path) } }; again++; bar.showSnackbar(r.exceptionOrNull()?.message ?: l.t(R.string.restored)) } }, leadingIcon = { Sign(R.drawable.ic_restart_alt) }, enabled = kept); DropdownMenuItem({ Text(t(R.string.delete_device)) }, { menu = false; gone = true }, leadingIcon = { Sign(R.drawable.ic_delete) }, enabled = !shared) } }, bottom = { SnackbarHost(bar, Modifier.navigationBarsPadding().imePadding()) }) { p ->
        Column(Modifier.fillMaxSize().padding(top = p.calculateTopPadding()).imePadding().padding(horizontal = 16.dp), Arrangement.spacedBy(8.dp)) {
            val note = if (shared) t(R.string.shared_with_another_container_saving, d.name) else if (users > 0 && !path.startsWith("data/")) LocalLive.current.say.count(R.plurals.other_containers_use_the_system, users, d.name) else null
            if (note != null) Surface(Modifier.fillMaxWidth(), MaterialTheme.shapes.large, MaterialTheme.colorScheme.secondaryContainer) { Row(Modifier.padding(16.dp, 12.dp), Arrangement.spacedBy(12.dp)) { Sign(R.drawable.ic_info); Text(note, style = MaterialTheme.typography.bodyMedium) } }
            val x = text; if (was == null) Busy(36.dp) else if (x == null) Nothing(R.drawable.ic_draft, t(R.string.not_a_text_to_edit), was?.exceptionOrNull()?.message ?: t(R.string.it_can_be_taken_out))
            else Surface(Modifier.weight(1f).fillMaxWidth(), MaterialTheme.shapes.extraLarge, MaterialTheme.colorScheme.surfaceContainerLowest) { BasicTextField(x, { text = it }, Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp), textStyle = TextStyle(MaterialTheme.colorScheme.onSurface, 12.sp, fontFamily = FontFamily.Monospace, lineHeight = 17.sp), cursorBrush = SolidColor(MaterialTheme.colorScheme.primary)) }
            Spacer(Modifier.height(p.calculateBottomPadding())) } } }

/** Watch just the visible folder. Subscribe before reading it so a close during the first listing is not missed. */
@Composable private fun entries(tree: Tree, path: String, round: Int): Result<List<Tree.Entry>>? = key(tree, path) {
    val life = LocalLifecycleOwner.current
    produceState<Result<List<Tree.Entry>>?>(null, life, round) {
        life.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            withContext(Dispatchers.IO) {
                val changes = Channel<Unit>(Channel.CONFLATED)
                val mask = FileObserver.CREATE or FileObserver.DELETE or FileObserver.MOVED_FROM or FileObserver.MOVED_TO or
                    FileObserver.CLOSE_WRITE or FileObserver.MOVE_SELF or FileObserver.DELETE_SELF
                val watch = runCatching {
                    object : FileObserver(tree.real(path), mask) {
                        override fun onEvent(event: Int, name: String?) { changes.trySend(Unit) }
                    }.apply { startWatching() }
                }.getOrNull()
                try {
                    changes.trySend(Unit)
                    for (change in changes) {
                        val next = runCatching { tree.list(path) }
                        ensureActive(); value = next
                        delay(200) // Coalesce bursts without polling an idle folder.
                    }
                } finally { watch?.stopWatching(); changes.close() }
            }
        }
    }.value
}
