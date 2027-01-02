package moe.n4tsu.ash;

import android.database.sqlite.SQLiteDatabase;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.net.TetheringInterface;
import android.net.TetheringManager;
import android.os.Bundle;
import android.os.Process;
import android.os.ResultReceiver;
import android.os.RemoteException;
import android.os.SystemClock;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructPollfd;
import android.util.Log;
import droidmony.Hotspot;
import java.io.DataInputStream;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.LinkOption;
import java.nio.file.StandardOpenOption;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.ForkJoinPool;

/** Wi-Fi tethering only. Bluetooth, USB and local-only APs are not the personal hotspot. */
final class HotspotSync implements AutoCloseable, TetheringManager.TetheringEventCallback {
    private final Net net;
    private final TetheringManager manager;
    private final Hotspot state = new Hotspot();
    private boolean closed;
    private ResultReceiver subscription;
    private IPrivilegedService watching;
    private long retryAfter;
    private volatile Thread config;
    private LocalServerSocket serverSocket;
    private Hotspot.Start starting;

    // The guest sharing service writes these two flags before notifying Settings.
    // runtime/sys.cc redirects writes into this container's .fake tree.
    private static void forwarding(File root, String path) throws IOException {
        Path file = root.toPath();
        for (String part : (".fake/proc/sys/net/" + path).split("/")) {
            file = file.resolve(part);
            if (Files.isSymbolicLink(file)) throw new IOException("Unexpected guest forwarding path");
        }
        Files.createDirectories(file.getParent());
        Files.write(file, new byte[]{'0', '\n'}, LinkOption.NOFOLLOW_LINKS,
                StandardOpenOption.CREATE, StandardOpenOption.TRUNCATE_EXISTING);
    }

    HotspotSync(Net net) throws IOException {
        this.net = net;
        File root = net.out.getParentFile().getParentFile();
        forwarding(root, "ipv4/ip_forward");
        forwarding(root, "ipv6/conf/all/forwarding");
        manager = net.c.getSystemService(TetheringManager.class);
        manager.registerTetheringEventCallback(Runnable::run, this);
        try {
            if (net.wm != null && net.wm.isStaApConcurrencySupported()) {
                Net.write(net.out, "hotspot_coex", "1\n");
            }
        } catch (RuntimeException ignored) { /* Keep the single interface on unsupported hosts. */ }
    }

    @Override public synchronized void onTetheredInterfacesChanged(Set<TetheringInterface> interfaces) {
        if (closed) return;
        boolean active = false;
        for (TetheringInterface i : interfaces) if (i.getType() == TetheringManager.TETHERING_WIFI) active = true;
        publish(state.observed(active));
        notifyAll();
        monitorClients();
    }

    private IPrivilegedService takeWatched() {
        subscription = null;
        new File(net.out, "hotspot_clients").delete();
        IPrivilegedService old = watching;
        watching = null;
        return old;
    }

    private void unwatch(IPrivilegedService old) {
        if (old == null) return;
        try { net.scanBg.execute(() -> {
            try { old.watchHotspotClients(null); }
            catch (RemoteException | RuntimeException ignored) { }
        }); } catch (RuntimeException ignored) { }
    }

    // Binding can take seconds. Keep network callbacks and the AP switch independent.
    synchronized void monitorClients() {
        if (closed) return;
        if (watching != null && !watching.asBinder().isBinderAlive()) unwatch(takeWatched());
        if (!state.getSharing()) {
            if (subscription != null) unwatch(takeWatched());
            retryAfter = 0;
            return;
        }
        if (subscription != null || SystemClock.elapsedRealtime() < retryAfter) return;
        ResultReceiver receiver = new ResultReceiver(null) {
            private final Hotspot.Clients clients = state.new Clients();
            @Override protected void onReceiveResult(int n, Bundle data) {
                synchronized (HotspotSync.this) {
                    if (subscription != this || !net.syncReady()) return;
                    String value;
                    if (n == HotspotControl.LEASES && data != null) {
                        HashMap<String, Hotspot.Lease> leases = new HashMap<>();
                        for (String mac : data.keySet()) {
                            Bundle lease = data.getBundle(mac);
                            if (lease != null) leases.put(mac, new Hotspot.Lease(
                                    lease.getString("name"), lease.getByteArray("ip")));
                        }
                        value = clients.leases(leases);
                    } else {
                        value = clients.stations(n, data == null ? null : data.getStringArrayList("macs"));
                    }
                    if (value != null) Net.write(net.out, "hotspot_clients", value);
                }
            }
        };
        subscription = receiver;
        net.scanBg.execute(() -> {
            IPrivilegedService svc = ShizukuBridge.INSTANCE.withService(service -> service);
            boolean ok = svc != null && net.syncEnabled();
            boolean registered = false;
            if (ok) {
                try { registered = svc.watchHotspotClients(receiver); }
                catch (RemoteException | RuntimeException ignored) { }
            }
            boolean undo = false;
            synchronized (this) {
                if (subscription != receiver) {
                    undo = registered;
                } else if (registered) {
                    watching = svc;
                    return;
                } else {
                    // A rejected registration must not look like a live subscription.
                    // Let a later radio update retry without binding on every scan.
                    subscription = null;
                    retryAfter = SystemClock.elapsedRealtime() + 15000;
                }
            }
            if (undo) {
                try { svc.watchHotspotClients(null); }
                catch (RemoteException | RuntimeException ignored) { }
            }
        });
    }

    private boolean wantsConfig() {
        return Hotspot.Companion.configRequested(net.conf, android.os.Build.VERSION.SDK_INT) && net.syncEnabled();
    }

    private boolean wantsConfigLocked() {
        return Hotspot.Companion.configRequested(net.conf, android.os.Build.VERSION.SDK_INT) && net.syncReady();
    }

    // Do not wait for the next signal-strength update or do file I/O on the UI
    // thread. A delayed request must not reach a new opt-in or a closed server.
    void foreground() {
        Thread current = config;
        if (current == null) return;
        ForkJoinPool.commonPool().execute(() -> {
            boolean want = wantsConfig();
            synchronized (this) {
                if (config == current && starting == null && want) refreshConfig();
            }
        });
    }

    private void refreshConfig() {
        String value = state.refreshConfig(config != null);
        if (value != null && !closed) Net.write(net.out, "hotspot", value);
    }

    private static void closeServer(LocalServerSocket s) {
        if (s == null) return;
        try { s.close(); } catch (IOException ignored) { }
    }

    // Only the address goes in /dev/msh. Keep the password out of files, network
    // snapshots and logs. Each run and each opt-in gets a new endpoint.
    synchronized void monitorConfig() {
        // Net has already checked the shell UID before taking its lock.
        if (closed || !Hotspot.Companion.configRequested(net.conf, android.os.Build.VERSION.SDK_INT)) {
            if (config == null) return;
            config = null;
            LocalServerSocket s = serverSocket;
            serverSocket = null;
            notifyAll();
            closeServer(s);
            new File(net.out, "hotspot_config").delete();
            refreshConfig();
        } else if (config == null) {
            config = new Thread(this::serveConfig, "msh-hotspot-config");
            config.setDaemon(true);
            config.start();
        }
    }

    private int follower(LocalSocket socket) throws IOException {
        var peer = socket.getPeerCredentials();
        if (peer == null || peer.getUid() != Process.myUid()) return -1;
        String cmd = Files.readString(Path.of("/proc", Integer.toString(peer.getPid()), "cmdline"));
        return Hotspot.Companion.follower(cmd, net.out.getParentFile().getParent()) ? peer.getPid() : -1;
    }

    // HarmonyOS Settings also uses the device's display name for Bluetooth.
    // Only read it. A hotspot rename must not rename the whole device.
    private String deviceName() {
        try {
            File root = net.out.getParentFile().getParentFile().getCanonicalFile();
            File f = new File(root, "data/app/el1/0/database/com.ohos.settingsdata/entry/rdb/settingsdata.db");
            if (!f.isFile() || !f.getCanonicalFile().equals(f)) return null;
            try (SQLiteDatabase db = SQLiteDatabase.openDatabase(f.getPath(), null,
                    SQLiteDatabase.OPEN_READONLY | SQLiteDatabase.NO_LOCALIZED_COLLATORS, ignored -> {});
                 var c = db.rawQuery("SELECT VALUE FROM USER_SETTINGSDATA_SECURE_100 " +
                         "WHERE KEYWORD='settings.general.display_device_name' LIMIT 1", null)) {
                return c.moveToFirst() ? c.getString(0) : null;
            }
        } catch (IOException | RuntimeException e) { return null; }
    }

    private byte[] exchange(LocalSocket socket, byte[] previous, Hotspot.Names names) throws IOException {
        Thread me = Thread.currentThread();
        byte[] guest = new byte[Hotspot.PROFILE_SIZE], reply = null;
        try {
            socket.setSoTimeout(2500);
            DataInputStream input = new DataInputStream(socket.getInputStream());
            int request = input.readInt();
            input.readFully(guest);
            if (config != me || !wantsConfig()) return null;
            synchronized (this) {
                if (request != state.getGeneration()) return previous;
            }
            if (previous != null) names.filter(guest);
            reply = ShizukuBridge.INSTANCE.withService(service -> {
                if (config != me || !wantsConfig()) return null;
                try { return service.syncWifiHotspotConfig(guest, previous); }
                catch (RemoteException | RuntimeException e) { return null; }
            });
            if (config != me || !wantsConfig()) return null;
            if (reply == null || reply.length != Hotspot.PROFILE_SIZE + 32) return previous;
            socket.getOutputStream().write(reply, 0, Hotspot.PROFILE_SIZE);
            int status = input.read();
            if (status == 4) {
                // Android restarted with a different configuration. The guest
                // must stop to apply it, without turning Android off again.
                boolean mirror;
                synchronized (this) {
                    mirror = config == me && state.mirrorSettings(request, SystemClock.elapsedRealtime());
                }
                socket.getOutputStream().write(mirror ? 1 : 0);
            }
            if (status != 0 && status != 1) return previous;
            if (status == 1) Log.i("msh.ap", "HarmonyOS hotspot settings verified");
            if (previous == null) Log.i("msh.ap", "Hotspot settings in sync");
            names.confirm(reply, this::deviceName);
            byte[] saved = Arrays.copyOfRange(reply, Hotspot.PROFILE_SIZE, reply.length);
            synchronized (this) {
                if (config == me && starting != null) {
                    starting.confirm(request, saved);
                    notifyAll();
                }
            }
            return saved;
        } finally {
            Arrays.fill(guest, (byte)0);
            if (reply != null) Arrays.fill(reply, (byte)0);
        }
    }

    private void serveConfig() {
        Thread me = Thread.currentThread();
        String address = Process.myPid() + "." + UUID.randomUUID();
        int pid = -1;
        byte[] previous = null;
        Hotspot.Names names = new Hotspot.Names();
        try (LocalServerSocket server = new LocalServerSocket(address)) {
            try {
                synchronized (this) {
                    if (config != me || !wantsConfigLocked()) return;
                    Path cfg = net.out.toPath().resolve("hotspot_config");
                    if (Files.isSymbolicLink(cfg)) return;
                    Files.deleteIfExists(cfg);
                    serverSocket = server;
                    Files.writeString(cfg, "sync=" + address + "\n",
                            StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE, LinkOption.NOFOLLOW_LINKS);
                    refreshConfig();
                }
                StructPollfd fd = new StructPollfd();
                fd.fd = server.getFileDescriptor();
                fd.events = (short) OsConstants.POLLIN;
                StructPollfd[] poll = {fd};
                while (config == me) {
                    if (Os.poll(poll, 2000) <= 0) continue;
                    try (LocalSocket socket = server.accept()) {
                        int peer = follower(socket);
                        if (peer < 0 || config != me || !wantsConfig()) continue;
                        if (peer != pid) {
                            previous = null;
                            names = new Hotspot.Names();
                        }
                        pid = peer;
                        previous = exchange(socket, previous, names);
                    } catch (IOException ignored) {
                        // Keep the last confirmed revision through a short AP restart.
                    }
                }
            } finally {
                synchronized (this) {
                    if (serverSocket == server) serverSocket = null;
                }
            }
        } catch (IOException | ErrnoException | RuntimeException ignored) {
            Log.w("msh.ap", "Hotspot settings unavailable");
        } finally {
            synchronized (this) {
                if (config == me) {
                    config = null;
                    notifyAll();
                    new File(net.out, "hotspot_config").delete();
                    refreshConfig();
                }
            }
        }
    }

    private void publish(String value) {
        if (value == null || closed) return;
        Net.write(net.out, "hotspot", value);
        Log.i("msh.ap", value.trim());
    }

    // A DISABLE/ENABLE pair can leave less than 200 ms to install the new
    // settings. Wait on the connection worker, never on a binder callback.
    private synchronized byte[] beforeStart(Thread server) {
        if (server == null || server != config) return null;
        refreshConfig();
        starting = new Hotspot.Start(state.getGeneration());
        long deadline = SystemClock.elapsedRealtime() + 2000;
        try {
            while (!closed && server == config && !state.getSharing()) {
                long left = deadline - SystemClock.elapsedRealtime();
                if (left <= 0) break;
                if (starting.getRevision() != null) return starting.getRevision();
                wait(left);
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        } finally { starting = null; }
        return null;
    }

    int change(boolean enable) {
        if (!net.syncEnabled()) return -2;
        Thread server;
        boolean check;
        synchronized (this) {
            if (closed || !net.syncReady()) return -2;
            switch (state.request(enable, SystemClock.elapsedRealtime())) {
                case RECONCILE:
                    publish(state.retry());
                    return -1;
                case WAIT: return -1;
                case ALREADY: return 0;
                case REQUEST: break;
            }
            server = config;
            check = enable && wantsConfigLocked();
        }
        byte[] expected = check ? beforeStart(server) : null;
        if (check && expected == null) Log.w("msh.ap", "Starting hotspot without config sync");
        Integer changed = ShizukuBridge.INSTANCE.withService(service -> {
            if (check && expected != null && (config != server || !wantsConfig())) return -2;
            try { return net.syncEnabled() ? service.setWifiHotspot(enable, expected) : -2; }
            catch (android.os.RemoteException e) { return -1; }
        });
        int result = changed == null ? -2 : changed;
        synchronized (this) {
            publish(state.completed(enable, result == 0));
        }
        monitorClients();
        return result;
    }

    @Override public void close() {
        IPrivilegedService old;
        synchronized (this) {
            if (closed) return;
            closed = true;
            monitorConfig();
            new File(net.out, "hotspot").delete();
            new File(net.out, "hotspot_coex").delete();
            old = takeWatched();
        }
        unwatch(old);
        try { manager.unregisterTetheringEventCallback(this); }
        catch (RuntimeException ignored) { }
    }
}
