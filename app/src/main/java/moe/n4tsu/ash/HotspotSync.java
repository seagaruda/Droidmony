package moe.n4tsu.ash;

import android.net.TetheringInterface;
import android.net.TetheringManager;
import android.os.Bundle;
import android.os.ResultReceiver;
import android.os.RemoteException;
import android.os.SystemClock;
import android.util.Log;
import droidmony.Hotspot;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.LinkOption;
import java.nio.file.StandardOpenOption;
import java.util.HashMap;
import java.util.Set;

/** Wi-Fi tethering only. Bluetooth, USB and local-only APs are not the personal hotspot. */
final class HotspotSync implements AutoCloseable, TetheringManager.TetheringEventCallback {
    private final Net net;
    private final TetheringManager manager;
    private final Hotspot state = new Hotspot();
    private boolean closed;
    private ResultReceiver subscription;
    private IPrivilegedService watching;
    private long retryAfter;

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
        monitorClients();
    }

    private void stopClients() {
        subscription = null;
        new File(net.out, "hotspot_clients").delete();
        if (watching == null) return;
        try { watching.watchHotspotClients(null); }
        catch (RemoteException | RuntimeException ignored) { }
        watching = null;
    }

    // Binding can take seconds. Keep network callbacks and the AP switch independent.
    synchronized void monitorClients() {
        if (closed) return;
        if (watching != null && !watching.asBinder().isBinderAlive()) stopClients();
        if (!state.getSharing()) {
            if (subscription != null) stopClients();
            retryAfter = 0;
            return;
        }
        if (subscription != null || SystemClock.elapsedRealtime() < retryAfter) return;
        ResultReceiver receiver = new ResultReceiver(null) {
            private final Hotspot.Clients clients = state.new Clients();
            @Override protected void onReceiveResult(int n, Bundle data) {
                synchronized (HotspotSync.this) {
                    if (subscription != this || !net.syncEnabled()) return;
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
            synchronized (this) {
                if (subscription != receiver) return;
                if (svc != null && net.syncEnabled()) {
                    try {
                        if (svc.watchHotspotClients(receiver)) {
                            watching = svc;
                            return;
                        }
                    } catch (RemoteException | RuntimeException ignored) { }
                }
                // A rejected registration must not look like a live subscription.
                // Let a later radio update retry without binding on every scan.
                subscription = null;
                retryAfter = SystemClock.elapsedRealtime() + 15000;
            }
        });
    }

    private void publish(String value) {
        if (value == null || closed) return;
        Net.write(net.out, "hotspot", value);
        Log.i("msh.ap", value.trim());
    }

    int change(boolean enable) {
        synchronized (this) {
            if (closed || !net.syncEnabled()) return -2;
            switch (state.request(enable, SystemClock.elapsedRealtime())) {
                case RECONCILE:
                    publish(state.retry());
                    return -1;
                case WAIT: return -1;
                case ALREADY: return 0;
                case REQUEST: break;
            }
        }
        Integer changed = ShizukuBridge.INSTANCE.withService(service -> {
            try { return net.syncEnabled() ? service.setWifiHotspot(enable) : -2; }
            catch (android.os.RemoteException e) { return -1; }
        });
        int result = changed == null ? -2 : changed;
        synchronized (this) {
            publish(state.completed(enable, result == 0));
            monitorClients();
        }
        return result;
    }

    @Override public void close() {
        synchronized (this) {
            if (closed) return;
            closed = true;
            new File(net.out, "hotspot").delete();
            new File(net.out, "hotspot_coex").delete();
            stopClients();
        }
        try { manager.unregisterTetheringEventCallback(this); }
        catch (RuntimeException ignored) { }
    }
}
