package moe.n4tsu.ash;

import android.app.AppOpsManager;
import android.content.Context;
import android.content.pm.PackageManager;
import android.net.LinkAddress;
import android.net.MacAddress;
import android.net.TetheringInterface;
import android.net.TetheringManager;
import android.net.wifi.SoftApConfiguration;
import android.net.wifi.WifiManager;
import android.net.wifi.WifiSsid;
import android.os.Bundle;
import android.os.Process;
import android.os.ResultReceiver;
import android.os.SystemClock;
import android.util.SparseIntArray;
import droidmony.Hotspot;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.net.Inet4Address;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collection;
import java.util.List;
import java.util.Set;
import java.util.concurrent.Executor;

/** Only called in the Shizuku UserService on API 36+. A plain Wi-Fi tethering
 * request leaves Android's saved Soft AP configuration in charge. */
final class HotspotControl {
    private static final int WIFI = TetheringManager.TETHERING_WIFI;
    private static final int ERROR = -1, UNAVAILABLE = -2, PENDING = -3;

    // createPackageContext can retain the parent process's op package.
    // TetheringService validates the attribution against the actual calling uid.
    private static Context shell(Context base) throws ReflectiveOperationException {
        String name = "com.android.shell";
        if (base == null || Process.myUid() != 2000) return null;
        Class<?> at = Class.forName("android.app.ActivityThread");
        Object thread = at.getMethod("currentActivityThread").invoke(null);
        Class<?> compat = Class.forName("android.content.res.CompatibilityInfo");
        Object info = at.getMethod("getPackageInfo", String.class, compat, int.class)
                .invoke(thread, name, compat.getField("DEFAULT_COMPATIBILITY_INFO").get(null), 0);
        Method create = Class.forName("android.app.ContextImpl")
                .getDeclaredMethod("createAppContext", at, Class.forName("android.app.LoadedApk"));
        create.setAccessible(true);
        Context context = (Context)create.invoke(null, thread, info);
        if (!name.equals(context.getOpPackageName())) return null;
        context.getSystemService(AppOpsManager.class).checkPackage(Process.myUid(), name);
        return context.checkSelfPermission("android.permission.TETHER_PRIVILEGED") ==
                PackageManager.PERMISSION_GRANTED ? context : null;
    }

    // SoftApCallback is a system API. Use it only under the same shell identity as
    // tethering. The aggregate callback already includes every band of a bridged AP.
    private static WifiManager owner;
    private static TetheringManager tethering;
    private static TetheringManager.TetheringEventCallback listener;

    // Lease updates only supply details for an association reported by SoftApCallback.
    static final int LEASES = -1;

    private static byte[] profile(SoftApConfiguration ap) {
        boolean open;
        switch (ap.getSecurityType()) {
            case SoftApConfiguration.SECURITY_TYPE_OPEN -> open = true;
            case SoftApConfiguration.SECURITY_TYPE_WPA2_PSK,
                 SoftApConfiguration.SECURITY_TYPE_WPA3_SAE_TRANSITION,
                 SoftApConfiguration.SECURITY_TYPE_WPA3_SAE -> open = false;
            default -> { return null; }
        }
        var channels = ap.getChannels();
        int bands = 0;
        for (int i = 0; i < channels.size(); i++) bands |= channels.keyAt(i);
        var ssid = ap.getWifiSsid();
        return ssid == null ? null : Hotspot.Companion.config(
                ssid.getBytes(), ap.getPassphrase(), open, bands);
    }

    // The guest cannot represent the full Android channel list or security mode.
    // Include both in the in-memory revision so a host-only change wins a race.
    private static byte[] revision(SoftApConfiguration ap, byte[] profile) throws NoSuchAlgorithmException {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        digest.update(profile);
        digest.update((byte)ap.getSecurityType());
        return digest.digest(ap.getChannels().toString().getBytes(StandardCharsets.US_ASCII));
    }

    private static boolean idle(WifiManager wifi) {
        return Integer.valueOf(11).equals(read(wifi, "getWifiApState")); // WIFI_AP_STATE_DISABLED
    }

    private static boolean current(Context context, byte[] expected) throws NoSuchAlgorithmException {
        WifiManager wifi = context.getSystemService(WifiManager.class);
        if (!idle(wifi) || !(read(wifi, "getSoftApConfiguration") instanceof SoftApConfiguration ap)) return false;
        byte[] bytes = profile(ap);
        if (bytes == null) return false;
        try { return Arrays.equals(revision(ap, bytes), expected); }
        finally { Arrays.fill(bytes, (byte)0); }
    }

    // Copy the host profile. In particular a rename must leave bridged bands,
    // client limits and WPA3 settings alone. Never change the security mode.
    private static boolean update(WifiManager wifi, SoftApConfiguration ap, int fields, byte[] guest)
            throws ReflectiveOperationException {
        var builder = SoftApConfiguration.Builder.class.getConstructor(SoftApConfiguration.class).newInstance(ap);
        if ((fields & Hotspot.NAME) != 0) {
            int end = 2;
            while (guest[end] != 0) end++;
            builder.setWifiSsid(WifiSsid.fromBytes(Arrays.copyOfRange(guest, 2, end)));
        }
        if ((fields & Hotspot.PASSWORD) != 0) {
            int end = 35;
            while (guest[end] != 0) end++;
            builder.setPassphrase(new String(guest, 35, end - 35, StandardCharsets.UTF_8), ap.getSecurityType());
        }
        if ((fields & Hotspot.BAND) != 0) {
            SparseIntArray channels = new SparseIntArray();
            channels.put(guest[0], 0); // automatic channel on the requested band
            builder.setChannels(channels);
        }
        var next = builder.build();
        if (!ap.equals(read(wifi, "getSoftApConfiguration")) || !idle(wifi)) return false;
        return Boolean.TRUE.equals(WifiManager.class.getMethod("setSoftApConfiguration",
                SoftApConfiguration.class).invoke(wifi, next));
    }

    // Serialize writeback with hotspot start/stop. Only an acknowledged, still
    // current Android snapshot may accept a guest edit. Always return readback.
    static synchronized byte[] config(Context base, byte[] guest, byte[] acknowledged) {
        byte[] host = null;
        try {
            Context c = shell(base);
            if (c == null || guest == null || guest.length != Hotspot.PROFILE_SIZE) return null;
            WifiManager wifi = c.getSystemService(WifiManager.class);
            Object state = read(wifi, "getWifiApState");
            boolean stopped = Integer.valueOf(11).equals(state);
            if (!stopped && !Integer.valueOf(13).equals(state)) return null; // transitioning
            if (!(read(wifi, "getSoftApConfiguration") instanceof SoftApConfiguration ap)) return null;
            host = profile(ap);
            if (host == null) return null;
            byte[] rev = revision(ap, host);
            int fields = Hotspot.Companion.changes(host, guest, acknowledged, rev);
            if (fields != 0) {
                // A guest save can precede its DISABLE by a few milliseconds.
                // Leave both the edit and its acknowledged baseline intact.
                if (!stopped || !update(wifi, ap, fields, guest)) return null;
                if (!idle(wifi) || !(read(wifi, "getSoftApConfiguration") instanceof SoftApConfiguration saved)) return null;
                Arrays.fill(host, (byte)0);
                host = profile(saved);
                if (!Arrays.equals(guest, host)) return null;
                rev = revision(saved, host);
                android.util.Log.i("msh.ap", "Android hotspot settings verified");
            }
            byte[] reply = Arrays.copyOf(host, host.length + rev.length);
            System.arraycopy(rev, 0, reply, host.length, rev.length);
            return reply;
        } catch (ReflectiveOperationException | NoSuchAlgorithmException | RuntimeException | LinkageError ignored) {
            return null;
        } finally {
            if (host != null) Arrays.fill(host, (byte)0);
        }
    }

    private static Object read(Object target, String method) {
        try { return target.getClass().getMethod(method).invoke(target); }
        catch (ReflectiveOperationException | RuntimeException ignored) { return null; }
    }

    private static String address(Object client) {
        Object mac = read(client, "getMacAddress");
        return mac instanceof MacAddress ? mac.toString() : "";
    }

    private static Bundle leases(Collection<?> clients) {
        Bundle leases = new Bundle();
        for (Object client : clients) {
            if (!Integer.valueOf(WIFI).equals(read(client, "getTetheringType"))) continue;
            String mac = address(client);
            if (mac.isEmpty() || !(read(client, "getAddresses") instanceof Collection<?> addresses)) continue;
            Bundle lease = new Bundle();
            for (Object info : addresses) {
                if (read(info, "getHostname") instanceof String name && !name.isBlank())
                    lease.putString("name", name);
                if (read(info, "getAddress") instanceof LinkAddress link &&
                        link.getAddress() instanceof Inet4Address ip && !ip.isAnyLocalAddress())
                    lease.putByteArray("ip", ip.getAddress());
                if (lease.size() == 2) break;
            }
            if (!lease.isEmpty()) leases.putBundle(mac, lease);
        }
        return leases;
    }

    static synchronized boolean watch(Context base, ResultReceiver receiver) {
        try {
            Class<?> callback = Class.forName("android.net.wifi.WifiManager$SoftApCallback");
            if (listener != null) {
                if (tethering != null) {
                    try { tethering.unregisterTetheringEventCallback(listener); }
                    catch (RuntimeException ignored) { }
                    tethering = null;
                }
                WifiManager.class.getMethod("unregisterSoftApCallback", callback).invoke(owner, listener);
                listener = null;
                owner = null;
            }
            if (receiver == null) return true;
            Context c = shell(base);
            if (c == null) return false;
            WifiManager wifi = c.getSystemService(WifiManager.class);
            // The SDK also hides onClientsChanged(Collection<TetheredClient>).
            Class<?> events = TetheringManager.TetheringEventCallback.class;
            Object next = Proxy.newProxyInstance(callback.getClassLoader(), new Class<?>[]{callback, events},
                    (proxy, method, args) -> {
                        switch (method.getName()) {
                            case "hashCode": return System.identityHashCode(proxy);
                            case "equals": return proxy == args[0];
                            case "toString": return "HotspotClients";
                            case "onConnectedClientsChanged":
                                if (args != null && args.length == 1 && args[0] instanceof List<?> clients) {
                                    ArrayList<String> macs = new ArrayList<>();
                                    for (Object client : clients) macs.add(address(client));
                                    Bundle data = new Bundle();
                                    data.putStringArrayList("macs", macs);
                                    receiver.send(clients.size(), data);
                                }
                                break;
                            case "onClientsChanged":
                                if (args != null && args.length == 1 && args[0] instanceof Collection<?> clients)
                                    receiver.send(LEASES, leases(clients));
                        }
                        return null;
                    });
            WifiManager.class.getMethod("registerSoftApCallback", Executor.class, callback)
                    .invoke(wifi, (Executor)Runnable::run, next);
            owner = wifi;
            listener = (TetheringManager.TetheringEventCallback)next;
            try {
                TetheringManager tm = c.getSystemService(TetheringManager.class);
                tm.registerTetheringEventCallback(Runnable::run, listener);
                tethering = tm;
            } catch (RuntimeException | LinkageError ignored) { /* Associations still work without DHCP. */ }
            return true;
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            android.util.Log.w("msh.ap", "No client count: " + e.getClass().getSimpleName());
            return false;
        }
    }

    private static final class State implements TetheringManager.TetheringEventCallback {
        int result = PENDING;
        volatile Boolean active;
        @Override public synchronized void onTetheredInterfacesChanged(Set<TetheringInterface> interfaces) {
            boolean wifi = false;
            for (TetheringInterface iface : interfaces) if (iface.getType() == WIFI) wifi = true;
            active = wifi;
            notifyAll();
        }
        synchronized void result(int code) { result = code; notifyAll(); }
        synchronized boolean await(Boolean wanted, long millis) throws InterruptedException {
            long end = SystemClock.elapsedRealtime() + millis;
            for (;;) {
                if (active != null && (wanted == null || active.equals(wanted))) return true;
                long left = end - SystemClock.elapsedRealtime();
                if (left <= 0 || (result != PENDING && result != 0)) return false;
                wait(left);
            }
        }
    }

    static synchronized int set(Context base, boolean enable, byte[] expected) {
        try {
            Context c = shell(base);
            if (c == null) return UNAVAILABLE;
            TetheringManager tm = c.getSystemService(TetheringManager.class);
            State state = new State();
            tm.registerTetheringEventCallback(Runnable::run, state);
            try {
                if (!state.await(null, 1300)) return ERROR;
                if (state.active == enable) return 0;
                TetheringManager.TetheringRequest request = new TetheringManager.TetheringRequest.Builder(WIFI).build();
                if (enable) {
                    if (expected != null && !current(c, expected)) return ERROR;
                    tm.startTethering(request, Runnable::run, new TetheringManager.StartTetheringCallback() {
                        public void onTetheringStarted() { state.result(0); }
                        public void onTetheringFailed(int error) { state.result(error); }
                    });
                } else {
                    tm.stopTethering(request, Runnable::run, new TetheringManager.StopTetheringCallback() {
                        public void onStopTetheringSucceeded() { state.result(0); }
                        public void onStopTetheringFailed(int error) { state.result(error); }
                    });
                }
                boolean success = state.await(enable, 7600);
                android.util.Log.i("msh.ap", "Wi-Fi sharing requested=" + enable + " confirmed=" + success);
                return success ? 0 : ERROR;
            } finally { tm.unregisterTetheringEventCallback(state); }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return ERROR;
        } catch (ReflectiveOperationException | NoSuchAlgorithmException | RuntimeException | LinkageError e) {
            android.util.Log.w("msh.ap", "Tethering unavailable: " + e.getClass().getSimpleName());
            return UNAVAILABLE;
        }
    }
}
