package moe.n4tsu.ash;

import android.content.AttributionSource;
import android.content.Context;
import android.net.wifi.ScanResult;
import android.net.wifi.WifiConfiguration;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;
import android.os.Bundle;
import android.os.IBinder;
import android.system.Os;
import android.util.Log;
import droidmony.WifiScan;
import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;

/** Shizuku UserService running inside Shizuku's privileged process (shell UID 2000 or root UID 0). */
@SuppressWarnings({"deprecation", "unchecked"})
public class PrivilegedService extends IPrivilegedService.Stub {
  private static final String TAG = "msh.shizuku";
  protected final Context context;

  public PrivilegedService() {
    this.context = null;
  }

  public PrivilegedService(Context context) {
    this.context = context;
  }

  @Override public void destroy() { System.exit(0); }

  @Override public int setWifiHotspot(boolean enabled, byte[] expected) {
    Context base = baseContext();
    if (android.os.Build.VERSION.SDK_INT < droidmony.Hotspot.MIN_SDK || !isShell() || base == null || !isAllowedCaller()) return -2;
    long token = android.os.Binder.clearCallingIdentity();
    try { return HotspotControl.set(base, enabled, expected); }
    finally { android.os.Binder.restoreCallingIdentity(token); }
  }

  @Override public boolean watchHotspotClients(android.os.ResultReceiver receiver) {
    Context base = baseContext();
    if (android.os.Build.VERSION.SDK_INT < droidmony.Hotspot.MIN_SDK || !isShell() || base == null || !isAllowedCaller()) return false;
    long token = android.os.Binder.clearCallingIdentity();
    try { return HotspotControl.watch(base, receiver); }
    finally { android.os.Binder.restoreCallingIdentity(token); }
  }

  @Override public byte[] syncWifiHotspotConfig(byte[] guest, byte[] acknowledged) {
    try {
      Context base = baseContext();
      if (android.os.Build.VERSION.SDK_INT < droidmony.Hotspot.MIN_SDK || !isShell() || base == null || !isAllowedCaller()) return null;
      long token = android.os.Binder.clearCallingIdentity();
      try { return HotspotControl.config(base, guest, acknowledged); }
      finally { android.os.Binder.restoreCallingIdentity(token); }
    } finally {
      if (guest != null) java.util.Arrays.fill(guest, (byte)0);
    }
  }

  private boolean isShell() { return Os.getuid() == 2000; }

  private Context baseContext() {
    Context base = this.context;
    if (base == null) {
      try {
        Class<?> at = Class.forName("android.app.ActivityThread");
        base = (Context) at.getMethod("currentApplication").invoke(null);
      } catch (Throwable t) {
        Log.w(TAG, "currentApplication: " + t);
      }
    }
    return base;
  }

  private boolean isAllowedCaller() {
    Context base = baseContext();
    if (base == null) return false;
    int calling = android.os.Binder.getCallingUid();
    if (this.context != null) return calling == this.context.getApplicationInfo().uid;
    try {
      return calling == base.getPackageManager().getPackageUid("moe.n4tsu.ash", 0);
    } catch (Throwable t) {
      return calling == base.getApplicationInfo().uid;
    }
  }

  private Context opContext() {
    Context base = baseContext();
    if (base == null) return null;
    // Only map UID 2000 -> com.android.shell. UID 0 (root) does NOT own "android" (UID 1000) and uses cmd wifi / IWifiManager("root").
    if (isShell()) {
      try {
        return base.createPackageContext("com.android.shell", 0);
      } catch (Throwable t) {
        Log.w(TAG, "createPackageContext(com.android.shell): " + t);
      }
    }
    return base;
  }

  private WifiManager wifi() {
    Context ctx = opContext();
    return ctx == null ? null : ctx.getSystemService(WifiManager.class);
  }

  private interface StreamReader { void read(InputStream in) throws Exception; }

  private static int runProcess(long timeoutMs, StreamReader readerTask, String... args) {
    Process p = null;
    Thread reader = null;
    AtomicReference<Throwable> readErr = new AtomicReference<>();
    try {
      ProcessBuilder pb = new ProcessBuilder(args);
      pb.redirectErrorStream(true);
      p = pb.start();
      final InputStream in = p.getInputStream();
      reader = new Thread(() -> {
        try (InputStream s = in) {
          readerTask.read(s);
        } catch (Throwable t) {
          readErr.compareAndSet(null, t);
        }
      }, "msh-cmd-read");
      reader.setDaemon(true);
      reader.start();
      if (!p.waitFor(timeoutMs, TimeUnit.MILLISECONDS)) {
        p.destroyForcibly();
        try { in.close(); } catch (Throwable ignored) { }
        try { reader.join(500); } catch (InterruptedException ie) { Thread.currentThread().interrupt(); }
        Log.w(TAG, "cmd timeout: " + (args.length > 2 ? args[2] : args[0]));
        return -1;
      }
      try { reader.join(1000); } catch (InterruptedException ie) { Thread.currentThread().interrupt(); }
      Throwable err = readErr.get();
      if (err != null) Log.w(TAG, "cmd read: " + err);
      return p.exitValue();
    } catch (InterruptedException ie) {
      Thread.currentThread().interrupt();
      return -1;
    } catch (Throwable t) {
      Log.w(TAG, "runProcess: " + t);
      return -1;
    } finally {
      if (p != null && p.isAlive()) p.destroyForcibly();
      if (reader != null && reader.isAlive()) reader.interrupt();
    }
  }

  private static String runCmd(String... args) {
    ByteArrayOutputStream out = new ByteArrayOutputStream();
    int code = runProcess(5000, in -> {
      byte[] buf = new byte[4096];
      int n;
      while ((n = in.read(buf)) >= 0) {
        if (out.size() < 65536) out.write(buf, 0, Math.min(n, 65536 - out.size()));
      }
    }, args);
    if (code != 0) return null;
    try {
      return out.toString(StandardCharsets.UTF_8.name());
    } catch (Throwable t) {
      return null;
    }
  }

  private static int runCmdExit(String... args) {
    ByteArrayOutputStream out = new ByteArrayOutputStream();
    int code = runProcess(6000, in -> {
      byte[] buf = new byte[1024];
      int n;
      while ((n = in.read(buf)) >= 0) {
        if (out.size() < 2048) out.write(buf, 0, Math.min(n, 2048 - out.size()));
      }
    }, args);
    if (code > 0) {
      try {
        Log.w(TAG, "runCmdExit(" + code + "): " + out.toString(StandardCharsets.UTF_8.name()).trim());
      } catch (Throwable ignored) { }
    }
    return code;
  }

  private static boolean needsHexSsid(String s) {
    for (int i = 0; i < s.length(); i++) {
      char ch = s.charAt(i);
      if (ch == '"' || ch == '\\' || ch < 0x20 || ch > 0x7e) return true;
    }
    return false;
  }

  private static String toHexUtf8(String s) {
    byte[] bytes = s.getBytes(StandardCharsets.UTF_8);
    char[] hex = "0123456789abcdef".toCharArray();
    char[] out = new char[bytes.length * 2];
    for (int i = 0; i < bytes.length; i++) {
      int v = bytes[i] & 0xff;
      out[i * 2] = hex[v >>> 4];
      out[i * 2 + 1] = hex[v & 0x0f];
    }
    return new String(out);
  }

  private static String quote(String s) {
    return "\"" + s + "\"";
  }

  private static String stripQuotes(String s) {
    if (s != null && s.length() >= 2 && s.startsWith("\"") && s.endsWith("\"")) {
      return s.substring(1, s.length() - 1);
    }
    return s == null ? "" : s;
  }

  private int invokeConnect(WifiManager wm, Class<?> argType, Object arg) {
    try {
      Class<?> listenerCls = Class.forName("android.net.wifi.WifiManager$ActionListener");
      Method connect = wm.getClass().getMethod("connect", argType, listenerCls);
      CountDownLatch latch = new CountDownLatch(1);
      AtomicInteger res = new AtomicInteger(-1);
      Object listener = Proxy.newProxyInstance(
          listenerCls.getClassLoader(),
          new Class<?>[]{listenerCls},
          (proxy, method, args) -> {
            String name = method.getName();
            if ("onSuccess".equals(name)) {
              res.set(0);
              latch.countDown();
            } else if ("onFailure".equals(name)) {
              int reason = (args != null && args.length > 0 && args[0] instanceof Integer r) ? r : -1;
              Log.w(TAG, "WifiManager.connect failed: reason=" + reason);
              res.set(-1);
              latch.countDown();
            } else if (method.getDeclaringClass() == Object.class) {
              return switch (name) {
                case "equals" -> proxy == (args != null && args.length > 0 ? args[0] : null);
                case "hashCode" -> System.identityHashCode(proxy);
                case "toString" -> "WifiActionListener@" + Integer.toHexString(System.identityHashCode(proxy));
                default -> null;
              };
            }
            return null;
          });
      connect.invoke(wm, arg, listener);
      if (!latch.await(3, TimeUnit.SECONDS)) return -1;
      return res.get();
    } catch (Throwable t) {
      Log.w(TAG, "WifiManager.connect: " + t);
      return -2;
    }
  }

  private static Object getIWifiManager() {
    try {
      Class<?> sm = Class.forName("android.os.ServiceManager");
      IBinder b = (IBinder) sm.getMethod("getService", String.class).invoke(null, "wifi");
      if (b == null) return null;
      Class<?> stub = Class.forName("android.net.wifi.IWifiManager$Stub");
      return stub.getMethod("asInterface", IBinder.class).invoke(null, b);
    } catch (Throwable t) {
      Log.w(TAG, "getIWifiManager: " + t);
      return null;
    }
  }

  private static Bundle attributionExtras(String pkg) {
    Bundle extras = new Bundle();
    try {
      Object key = WifiManager.class.getField("EXTRA_PARAM_KEY_ATTRIBUTION_SOURCE").get(null);
      if (key instanceof String k) {
        AttributionSource src = new AttributionSource.Builder(Os.getuid())
            .setPackageName(pkg)
            .build();
        extras.putParcelable(k, src);
      }
    } catch (Throwable t) {
      Log.w(TAG, "attributionExtras: " + t);
    }
    return extras;
  }

  private static List<WifiConfiguration> getConfigsFromIWifiManager(Object iwifi, String pkg) {
    if (iwifi == null) return null;
    Bundle extras = attributionExtras(pkg);
    for (String name : new String[]{"getPrivilegedConfiguredNetworks", "getConfiguredNetworks"}) {
      for (Method m : iwifi.getClass().getMethods()) {
        if (!name.equals(m.getName())) continue;
        Class<?>[] pt = m.getParameterTypes();
        try {
          Object slice = null;
          if (pt.length == 3 && pt[0] == String.class && pt[1] == String.class && pt[2] == Bundle.class) {
            slice = m.invoke(iwifi, pkg, null, extras);
          } else if (pt.length == 3 && pt[0] == String.class && pt[1] == String.class && pt[2] == boolean.class) {
            slice = m.invoke(iwifi, pkg, null, false);
          } else if (pt.length == 2 && pt[0] == String.class && pt[1] == String.class) {
            slice = m.invoke(iwifi, pkg, null);
          } else if (pt.length == 1 && pt[0] == String.class) {
            slice = m.invoke(iwifi, pkg);
          }
          if (slice != null) {
            Object list = slice.getClass().getMethod("getList").invoke(slice);
            if (list instanceof List<?> l && !l.isEmpty()) return (List<WifiConfiguration>) l;
          }
        } catch (Throwable t) {
          Log.w(TAG, name + "(" + pkg + "): " + t);
        }
      }
    }
    return null;
  }

  private boolean wifiEnabled() {
    try {
      WifiManager wm = wifi();
      if (wm != null) return wm.isWifiEnabled();
    } catch (Throwable t) {
      Log.w(TAG, "isWifiEnabled: " + t);
    }
    String out = runCmd("/system/bin/cmd", "wifi", "status");
    return out != null && out.contains("Wifi is enabled");
  }

  @Override public boolean isWifiEnabled() {
    return isAllowedCaller() && wifiEnabled();
  }

  @Override public boolean startWifiScan() {
    if (!isAllowedCaller() || !wifiEnabled()) return false;
    if (isShell()) {
      try {
        WifiManager wm = wifi();
        if (wm != null && wm.startScan()) return true;
      } catch (Throwable t) {
        Log.w(TAG, "startScan: " + t);
      }
    }
    return runCmdExit("/system/bin/cmd", "wifi", "start-scan") == 0;
  }

  @Override public String getWifiScanResults() {
    if (!isAllowedCaller() || !wifiEnabled()) return "";
    if (isShell()) {
      try {
        WifiManager wm = wifi();
        if (wm != null) {
          List<ScanResult> res = wm.getScanResults();
          if (res != null && !res.isEmpty()) {
            ArrayList<WifiScan.Ap> aps = new ArrayList<>(res.size());
            for (ScanResult sr : res) {
              if (sr == null || sr.BSSID == null || sr.frequency <= 0) continue;
              String name = sr.SSID == null ? "" : sr.SSID;
              if (name.isEmpty()) continue;
              int sec = WifiScan.INSTANCE.secFromFlags(sr.capabilities == null ? "" : sr.capabilities);
              int std = 0;
              try { std = sr.getWifiStandard(); } catch (Throwable t) { }
              aps.add(new WifiScan.Ap(name, sr.BSSID, sr.frequency, sr.level, sec, std));
            }
            return WifiScan.INSTANCE.formatScan(aps, WifiScan.MAX_APS);
          }
        }
      } catch (Throwable t) {
        Log.w(TAG, "getScanResults: " + t);
      }
    }
    ArrayList<WifiScan.Ap> aps = new ArrayList<>();
    int code = runProcess(5000, in -> {
      BufferedReader br = new BufferedReader(new InputStreamReader(in, StandardCharsets.UTF_8));
      String line;
      while ((line = br.readLine()) != null) {
        WifiScan.Ap ap = WifiScan.INSTANCE.parseCmdScanLine(line);
        if (ap != null) {
          synchronized (aps) { aps.add(ap); }
        }
      }
    }, "/system/bin/cmd", "wifi", "list-scan-results");
    if (code != 0) return "";
    synchronized (aps) {
      return WifiScan.INSTANCE.formatScan(aps, WifiScan.MAX_APS);
    }
  }

  @Override public String getConnectedWifi() {
    if (!isAllowedCaller()) return "";
    if (isShell()) {
      if (!wifiEnabled()) return "";
      try {
        WifiManager wm = wifi();
        if (wm != null) {
          WifiInfo i = wm.getConnectionInfo();
          if (i != null && i.getNetworkId() != -1 && i.getFrequency() > 0) {
            String s = i.getSSID();
            if (s != null && s.startsWith("\"") && s.length() > 2) {
              String ssid = s.substring(1, s.length() - 1).replace('\n', ' ');
              if (!ssid.isEmpty() && !"<unknown ssid>".equalsIgnoreCase(ssid)) {
                String bssid = i.getBSSID();
                if (bssid == null || !WifiScan.INSTANCE.validBssid(bssid)) bssid = "02:00:00:00:00:00";
                return "ssid=" + ssid
                    + "\nbssid=" + bssid
                    + "\nrssi=" + i.getRssi()
                    + "\nfreq=" + i.getFrequency()
                    + "\nspeed=" + i.getLinkSpeed()
                    + "\nsecurity=" + i.getCurrentSecurityType()
                    + "\nstandard=" + i.getWifiStandard()
                    + "\n";
              }
            }
          }
        }
      } catch (Throwable t) {
        Log.w(TAG, "getConnectedWifi(wm): " + t);
      }
    }
    String out = runCmd("/system/bin/cmd", "wifi", "status");
    return out == null ? "" : WifiScan.INSTANCE.parseCmdStatus(out);
  }

  private WifiConfiguration findSaved(List<WifiConfiguration> configs, String ssid, String bssid) {
    if (configs == null || configs.isEmpty()) return null;
    WifiConfiguration best = null;
    boolean wantBssid = bssid != null && !bssid.isEmpty();
    for (WifiConfiguration cfg : configs) {
      if (cfg == null || cfg.networkId < 0) continue;
      if (!ssid.equals(stripQuotes(cfg.SSID))) continue;
      if (wantBssid && cfg.BSSID != null && bssid.equalsIgnoreCase(cfg.BSSID)) return cfg;
      if (best == null) best = cfg;
    }
    return best;
  }

  private int connectConfigByCmd(WifiConfiguration cfg, String ssid, String bssid) {
    String psk = stripQuotes(cfg.preSharedKey);
    boolean hasPsk = !psk.isEmpty() && !"*".equals(psk) && !WifiScan.INSTANCE.isRawHexPsk(psk);
    String rawWep = cfg.wepKeys != null && cfg.wepTxKeyIndex >= 0 && cfg.wepTxKeyIndex < cfg.wepKeys.length
        ? cfg.wepKeys[cfg.wepTxKeyIndex]
        : (cfg.wepKeys != null && cfg.wepKeys.length > 0 ? cfg.wepKeys[0] : null);
    String wepKey = stripQuotes(rawWep);
    boolean isWep = rawWep != null && !rawWep.isEmpty();
    boolean hasWep = !wepKey.isEmpty() && !"*".equals(wepKey);
    boolean isSae = cfg.allowedKeyManagement != null && cfg.allowedKeyManagement.get(8);
    boolean isOwe = cfg.allowedKeyManagement != null && cfg.allowedKeyManagement.get(9);
    boolean isOpen = cfg.allowedKeyManagement != null && cfg.allowedKeyManagement.get(0) && !hasPsk && !isWep;
    int sec = isSae ? 4 : isOwe ? 6 : isWep ? 1 : isOpen ? 0 : 2;
    if (sec == 1) return hasWep ? runConnectCmd(ssid, bssid, 1, wepKey) : -1;
    if ((sec == 2 || sec == 4) && !hasPsk) return -1;
    return runConnectCmd(ssid, bssid, sec, hasPsk ? psk : "");
  }

  @Override public int connectSavedWifi(String ssid, String bssid) {
    if (!isAllowedCaller() || ssid == null || ssid.isEmpty() || !wifiEnabled()) return -1;
    if (isShell()) {
      try {
        WifiManager wm = wifi();
        if (wm != null) {
          WifiConfiguration best = findSaved(wm.getConfiguredNetworks(), ssid, bssid);
          if (best != null && invokeConnect(wm, int.class, best.networkId) == 0) return 0;
        }
      } catch (Throwable t) {
        Log.w(TAG, "connectSavedWifi(shell): " + t);
      }
    }
    // Root (UID 0) or fallback path: query IWifiManager, enableNetwork, or reconnect via cmd wifi.
    try {
      Object iwifi = getIWifiManager();
      String pkg = isShell() ? "com.android.shell" : "root";
      WifiConfiguration best = findSaved(getConfigsFromIWifiManager(iwifi, pkg), ssid, bssid);
      if (best != null) {
        if (isShell()) {
          WifiManager wm = wifi();
          if (wm != null && invokeConnect(wm, int.class, best.networkId) == 0) return 0;
        }
        if (iwifi != null) {
          try {
            Method en = iwifi.getClass().getMethod("enableNetwork", int.class, boolean.class, String.class);
            if (Boolean.TRUE.equals(en.invoke(iwifi, best.networkId, true, pkg))) return 0;
          } catch (Throwable t) {
            Log.w(TAG, "iwifi.enableNetwork: " + t);
          }
        }
        return connectConfigByCmd(best, ssid, bssid);
      }
    } catch (Throwable t) {
      Log.w(TAG, "connectSavedWifi(iwifi): " + t);
    }
    return -1;
  }

  private int runConnectCmd(String ssid, String bssid, int sec, String pass) {
    String kind = WifiScan.INSTANCE.cmdSecArg(sec);
    boolean hexSsid = android.os.Build.VERSION.SDK_INT >= 33 && needsHexSsid(ssid);
    ArrayList<String> cmd = new ArrayList<>();
    cmd.add("/system/bin/cmd");
    cmd.add("wifi");
    cmd.add("connect-network");
    cmd.add(hexSsid ? toHexUtf8(ssid) : ssid);
    cmd.add(kind);
    if (sec != 0 && sec != 6) cmd.add(pass);
    if (hexSsid) cmd.add("-x");
    if (bssid != null && WifiScan.INSTANCE.validBssid(bssid) && !WifiScan.INSTANCE.isSyntheticBssid(bssid)) {
      cmd.add("-b");
      cmd.add(bssid.toLowerCase(Locale.ROOT));
    }
    return runCmdExit(cmd.toArray(new String[0])) == 0 ? 0 : -1;
  }

  @Override public int connectWifi(String ssid, String bssid, int sec, String pass) {
    if (!isAllowedCaller() || ssid == null || ssid.isEmpty() || !wifiEnabled()) return -1;
    String p = pass == null ? "" : pass;
    if (!WifiScan.INSTANCE.validSecret(sec, p)) return -1;
    boolean rawHexPsk = sec == 2 && WifiScan.INSTANCE.isRawHexPsk(p);
    boolean rawHexWep = sec == 1 && WifiScan.INSTANCE.isRawWepHexKey(p);
    if (isShell() || rawHexPsk) {
      try {
        WifiManager wm = wifi();
        if (wm != null) {
          WifiConfiguration cfg = new WifiConfiguration();
          cfg.SSID = quote(ssid);
          if (bssid != null && WifiScan.INSTANCE.validBssid(bssid) && !WifiScan.INSTANCE.isSyntheticBssid(bssid)) {
            cfg.BSSID = bssid.toLowerCase(Locale.ROOT);
          }
          int secType = switch (sec) {
            case 0 -> 0; // SECURITY_TYPE_OPEN
            case 1 -> 1; // SECURITY_TYPE_WEP
            case 4 -> 4; // SECURITY_TYPE_SAE
            case 6 -> 6; // SECURITY_TYPE_OWE
            default -> 2; // SECURITY_TYPE_PSK
          };
          try {
            Method sp = cfg.getClass().getMethod("setSecurityParams", int.class);
            sp.invoke(cfg, secType);
          } catch (Throwable t) {
            Log.w(TAG, "setSecurityParams: " + t);
          }
          if (sec == 2) {
            cfg.preSharedKey = rawHexPsk ? p : quote(p);
          } else if (sec == 4) {
            cfg.preSharedKey = quote(p);
          } else if (sec == 1) {
            cfg.wepKeys[0] = rawHexWep ? p : quote(p);
            cfg.wepTxKeyIndex = 0;
          }
          int r = invokeConnect(wm, WifiConfiguration.class, cfg);
          if (r == 0) return 0;
          if (r == -1 && rawHexPsk) return -1;
        }
      } catch (Throwable t) {
        Log.w(TAG, "connectWifi: " + t);
      }
    }
    if (rawHexPsk) return -1;
    return runConnectCmd(ssid, bssid, sec, p);
  }
}
