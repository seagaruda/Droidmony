package moe.n4tsu.ash;

import android.os.ResultReceiver;

interface IPrivilegedService {
    void destroy() = 16777114;
    boolean isWifiEnabled() = 3;
    boolean startWifiScan() = 4;
    String getWifiScanResults() = 5;
    int connectSavedWifi(String ssid, String bssid) = 6;
    int connectWifi(String ssid, String bssid, int sec, String pass) = 7;
    String getConnectedWifi() = 8;
    int setWifiHotspot(boolean enabled, in byte[] expected) = 9;
    boolean watchHotspotClients(in ResultReceiver receiver) = 10;
    byte[] syncWifiHotspotConfig(in byte[] guest, in byte[] acknowledged) = 11;
}
