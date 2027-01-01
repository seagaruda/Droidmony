package moe.n4tsu.ash;

import android.app.AppOpsManager;
import android.content.Context;
import android.content.pm.PackageManager;
import android.net.LinkAddress;
import android.net.MacAddress;
import android.net.TetheringInterface;
import android.net.TetheringManager;
import android.net.wifi.WifiManager;
import android.os.Bundle;
import android.os.Process;
import android.os.ResultReceiver;
import android.os.SystemClock;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.net.Inet4Address;
import java.util.ArrayList;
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

    static synchronized int set(Context base, boolean enable) {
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
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            android.util.Log.w("msh.ap", "Tethering unavailable: " + e.getClass().getSimpleName());
            return UNAVAILABLE;
        }
    }
}
