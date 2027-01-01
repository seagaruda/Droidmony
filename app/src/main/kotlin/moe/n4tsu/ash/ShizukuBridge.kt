package moe.n4tsu.ash

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.setValue
import rikka.shizuku.Shizuku
import rikka.shizuku.ShizukuProvider
import rikka.sui.Sui
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/** Optional multi-process Shizuku bridge backed by RikkaApps/Shizuku-API. */
object ShizukuBridge {
    const val SHIZUKU_PKG = "moe.shizuku.privileged.api"
    const val SHIZUKU_URL = "https://github.com/HSSkyBoy/Shizuku"
    private const val REQ_CODE = 0x5348

    enum class Status { NOT_INSTALLED, NOT_RUNNING, NEEDS_PERMISSION, READY }

    @Volatile private var app: Context? = null
    @Volatile private var primary = false
    @Volatile private var initialized = false
    @Volatile private var receiverRegistered = false
    @Volatile private var suiChecked = false
    @Volatile private var suiSeen = false
    @Volatile private var service: IPrivilegedService? = null
    @Volatile private var binding: CountDownLatch? = null
    private val lock = Any()
    private val syncLock = Any()
    private val mainHandler = Handler(Looper.getMainLooper())

    /** Incremented whenever binder or permission state changes so Compose pages recompose. */
    var version by mutableIntStateOf(0)
        private set

    private val receivedListener = Shizuku.OnBinderReceivedListener { bump() }
    private val deadListener = Shizuku.OnBinderDeadListener {
        synchronized(lock) { service = null }
        bump()
    }
    private val permListener = Shizuku.OnRequestPermissionResultListener { code, _ ->
        if (code == REQ_CODE) bump()
    }

    private val conn = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, binder: IBinder?) {
            val svc = if (binder != null && binder.pingBinder()) IPrivilegedService.Stub.asInterface(binder) else null
            synchronized(lock) {
                service = svc
                binding?.countDown()
                binding = null
            }
            android.util.Log.i("msh", "shizuku user service connected: ${svc != null}")
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            synchronized(lock) {
                service = null
                binding?.countDown()
                binding = null
            }
            android.util.Log.i("msh", "shizuku user service disconnected")
        }
    }

    private fun bump() {
        val inc = Runnable { try { version++ } catch (_: Throwable) { } }
        if (Looper.myLooper() == Looper.getMainLooper()) inc.run() else mainHandler.post(inc)
    }

    @JvmStatic fun init(context: Context, isPrimary: Boolean) {
        if (initialized) return
        val appCtx = context.applicationContext ?: context
        synchronized(lock) {
            if (initialized) return
            initialized = true
            app = appCtx
            primary = isPrimary
            if (Sui.isSui()) suiSeen = true
            try {
                Shizuku.addBinderReceivedListenerSticky(receivedListener)
                Shizuku.addBinderDeadListener(deadListener)
                Shizuku.addRequestPermissionResultListener(permListener)
            } catch (e: Throwable) {
                android.util.Log.w("msh", "shizuku init: $e")
            }
        }
        if (!isPrimary) syncBinder(appCtx)
    }

    private fun safePingBinder(): Boolean = try {
        Shizuku.pingBinder()
    } catch (_: Throwable) {
        false
    }

    /**
     * Retries Sui attachment after binder death when Sui has been seen (in either process) and, in
     * non-provider processes (such as :home) where Sui was not seen, calls
     * ShizukuProvider.requestBinderForNonProviderProcess once without PackageManager gating (so Hide
     * My Applist and OEM app-list restrictions cannot block binder delivery) to avoid receiver leaks.
     */
    @JvmStatic fun syncBinder(context: Context) {
        if (safePingBinder() || (primary && !suiSeen && !Sui.isSui())) return
        val appCtx = context.applicationContext ?: context
        synchronized(syncLock) {
            if (safePingBinder()) return
            try {
                if (Sui.isSui()) suiSeen = true
                if (suiSeen || (!primary && !suiChecked)) {
                    suiChecked = true
                    if (Sui.init(appCtx.packageName)) {
                        suiSeen = true
                        return
                    }
                    if (suiSeen) return
                }
                if (primary || receiverRegistered) return
                ShizukuProvider.requestBinderForNonProviderProcess(appCtx)
                receiverRegistered = true
            } catch (e: Throwable) {
                android.util.Log.w("msh", "shizuku syncBinder: $e")
            }
        }
    }

    @JvmStatic fun isInstalled(context: Context): Boolean {
        if (suiSeen || Sui.isSui()) return true
        val pm = context.packageManager
        try { pm.getPackageInfo(SHIZUKU_PKG, 0); return true } catch (_: Throwable) { }
        try { pm.getApplicationInfo(SHIZUKU_PKG, 0); return true } catch (_: Throwable) { }
        try { pm.getPermissionInfo(ShizukuProvider.PERMISSION, 0); return true } catch (_: Throwable) { }
        return false
    }

    @JvmStatic fun peekStatus(context: Context): Status = try {
        if (safePingBinder() && !Shizuku.isPreV11()) {
            if (Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED) Status.READY else Status.NEEDS_PERMISSION
        } else if (isInstalled(context)) {
            Status.NOT_RUNNING
        } else {
            Status.NOT_INSTALLED
        }
    } catch (e: Throwable) {
        android.util.Log.w("msh", "shizuku status: $e")
        if (isInstalled(context)) Status.NOT_RUNNING else Status.NOT_INSTALLED
    }

    @JvmStatic fun status(context: Context): Status {
        if (!safePingBinder()) syncBinder(context)
        return peekStatus(context)
    }

    @JvmStatic fun isReady(): Boolean = try {
        val ctx = app
        if (ctx != null && !safePingBinder() && (!primary || suiSeen || Sui.isSui())) syncBinder(ctx)
        safePingBinder() && !Shizuku.isPreV11() && Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED
    } catch (_: Throwable) {
        false
    }

    @JvmStatic fun isShell(): Boolean = try {
        isReady() && Shizuku.getUid() == 2000
    } catch (_: Throwable) {
        false
    }

    @JvmStatic fun requestPermission() {
        try {
            if (safePingBinder() && !Shizuku.isPreV11() && Shizuku.checkSelfPermission() != PackageManager.PERMISSION_GRANTED) {
                Shizuku.requestPermission(REQ_CODE)
            }
        } catch (e: Throwable) {
            android.util.Log.w("msh", "shizuku requestPermission: $e")
        }
    }

    @JvmStatic fun openShizuku(context: Context) {
        if (suiSeen || Sui.isSui()) return
        val launch = try { context.packageManager.getLaunchIntentForPackage(SHIZUKU_PKG) } catch (_: Throwable) { null }
        val intent = launch ?: Intent(Intent.ACTION_VIEW, Uri.parse(SHIZUKU_URL))
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        try { context.startActivity(intent) } catch (e: Throwable) { android.util.Log.w("msh", "openShizuku: $e") }
    }

    private fun userServiceArgs(ctx: Context): Shizuku.UserServiceArgs {
        val vc = try { ctx.packageManager.getPackageInfo(ctx.packageName, 0).longVersionCode.toInt() } catch (_: Throwable) { 1 }
        return Shizuku.UserServiceArgs(ComponentName(ctx.packageName, PrivilegedService::class.java.name))
            .daemon(false)
            .processNameSuffix("shizuku")
            .debuggable(false)
            .version(vc)
    }

    fun ensureService(): IPrivilegedService? {
        if (!isReady()) return null
        val ctx = app ?: return null
        val latch: CountDownLatch
        synchronized(lock) {
            val cur = service
            if (cur != null && cur.asBinder().pingBinder()) return cur
            service = null
            val existing = binding
            if (existing != null) {
                latch = existing
            } else {
                latch = CountDownLatch(1)
                binding = latch
                val args = userServiceArgs(ctx)
                try {
                    Shizuku.bindUserService(args, conn)
                } catch (e: Throwable) {
                    binding = null
                    android.util.Log.w("msh", "shizuku bindUserService: $e")
                    return null
                }
            }
        }
        val ok = try { latch.await(6, TimeUnit.SECONDS) } catch (_: InterruptedException) { false }
        synchronized(lock) {
            if (!ok && service == null && binding === latch) {
                binding = null
                android.util.Log.w("msh", "shizuku user service bind timeout")
            }
            return service
        }
    }

    fun <T> withService(block: (IPrivilegedService) -> T): T? {
        val svc = ensureService() ?: return null
        return try {
            block(svc)
        } catch (e: Throwable) {
            android.util.Log.w("msh", "shizuku service call: $e")
            synchronized(lock) { service = null }
            null
        }
    }

    @JvmStatic fun unbind() {
        val ctx = app ?: return
        synchronized(lock) {
            if (service == null && binding == null) return
            service = null
            binding?.countDown()
            binding = null
        }
        try {
            if (safePingBinder()) {
                Shizuku.unbindUserService(userServiceArgs(ctx), conn, true)
            }
        } catch (_: Throwable) { }
    }
}
