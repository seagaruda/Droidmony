package moe.n4tsu.ash

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.*
import android.bluetooth.le.*
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.ParcelFileDescriptor
import android.os.ParcelUuid
import android.util.Log
import droidmony.Gatt
import droidmony.Hci
import droidmony.Radio
import java.security.MessageDigest
import java.util.UUID

/**
 * HarmonyOS' Bluetooth, done with Android's: shared's Hci.kt plays the chip, this is its radio.
 * Everything Android is asked runs on one thread, as its answers do. Without the permission, or with Android's Bluetooth off, the air is empty.
 */
@SuppressLint("MissingPermission") // go() catches what Android refuses
class Bluetooth private constructor(private val c: Context, own: String) : Radio {
    private val h = Handler(HandlerThread("msh-bt").apply { start() }.looper)
    private val adapter: BluetoothAdapter? = c.getSystemService(BluetoothManager::class.java)?.adapter
    private val hci: Hci
    private val peers = HashMap<String, Peer>()
    private val near = object : LinkedHashMap<String, BluetoothDevice>(64, .75f, true) { override fun removeEldestEntry(e: MutableMap.MutableEntry<String, BluetoothDevice>) = size > 500 }
    private val pairing = HashSet<String>()
    private var searching = false; private var scanning = 0
    @Volatile private var stream: java.io.OutputStream? = null
    private val writeLock = Any()

    init {
        hci = Hci(this, "HarmonyOS", own, { Log.i(TAG, it) }) { b -> synchronized(writeLock) { try { stream?.write(b) } catch (_: java.io.IOException) { } } }
        val filter = IntentFilter().apply { addAction(BluetoothDevice.ACTION_FOUND); addAction(BluetoothAdapter.ACTION_DISCOVERY_FINISHED); addAction(BluetoothDevice.ACTION_BOND_STATE_CHANGED); addAction(BluetoothA2dp.ACTION_CONNECTION_STATE_CHANGED) }
        val receiver = object : BroadcastReceiver() { override fun onReceive(x: Context, i: Intent) { heard(i) } }
        if (Build.VERSION.SDK_INT >= 33) c.registerReceiver(receiver, filter, null, h, Context.RECEIVER_EXPORTED)
        else @Suppress("UnspecifiedRegisterReceiverFlag") c.registerReceiver(receiver, filter, null, h)
        Thread({ while (true) { val fd = ParcelFileDescriptor.adoptFd(Main.chipNext(0)); Log.i(TAG, "HarmonyOS has opened its Bluetooth"); synchronized(writeLock) { stream = java.io.FileOutputStream(fd.fileDescriptor) }
            try { hci.run(java.io.BufferedInputStream(java.io.FileInputStream(fd.fileDescriptor))) } catch (_: java.io.IOException) { } finally { synchronized(writeLock) { stream = null }; try { fd.close() } catch (_: java.io.IOException) { } }; Log.i(TAG, "and closed it") } }, "msh-bt-hci").apply { isDaemon = true }.start()
    }

    private fun go(what: String, onError: (() -> Unit)? = null, f: () -> Unit) { h.post { try { f() } catch (e: SecurityException) { Log.w(TAG, "$what: no permission"); onError?.invoke() } catch (e: RuntimeException) { Log.w(TAG, "$what: $e"); onError?.invoke() } } }
    private fun on() = adapter?.isEnabled == true
    private fun device(address: String, type: Int = 1): BluetoothDevice? = synchronized(near) { near[address] } ?: if (Build.VERSION.SDK_INT >= 33) adapter?.getRemoteLeDevice(address, type and 1) else adapter?.getRemoteDevice(address)

    // ---- BLE devices around ----
    private val results = object : ScanCallback() {
        override fun onScanResult(t: Int, r: ScanResult) { synchronized(near) { near[r.device.address] = r.device }; hci.advertised(r.device.address, type(r.device), r.isConnectable, r.scanRecord?.bytes ?: ByteArray(0), r.rssi) }
        override fun onScanFailed(e: Int) { Log.w(TAG, "scan: error $e"); scanning = 0 } }
    private val rest = Runnable { scanning = 0; try { adapter?.bluetoothLeScanner?.stopScan(results) } catch (e: RuntimeException) { Log.w(TAG, "scan: $e") } }
    /** HarmonyOS switches it on and off all the time; Android lets an app start five times in 30 seconds. So it goes on for a while. */
    override fun scan(share: Int) = go("scan") { h.removeCallbacks(rest); if (share == 0) { h.postDelayed(rest, 8000); return@go }; val mode = if (share > 50) 3 else if (share > 15) 2 else 1; if (scanning >= mode || !on()) return@go // a faster one serves as well
        if (scanning != 0) adapter?.bluetoothLeScanner?.stopScan(results)
        adapter?.bluetoothLeScanner?.startScan(null, ScanSettings.Builder().setScanMode(mode - 1).setLegacy(false).build(), results); scanning = mode }
    private fun type(d: BluetoothDevice) = if (Build.VERSION.SDK_INT >= 35) (if (d.addressType == BluetoothDevice.ADDRESS_TYPE_PUBLIC) 0 else 1) else when (d.address[0]) { in '4'..'7', in 'C'..'F' -> 1; else -> 0 }

    // ---- classic devices around ----
    override fun search(on: Boolean) = go("search", { if (on) { searching = false; hci.searched() } }) { searching = on; if (on) { if (!on() || adapter?.startDiscovery() != true) { searching = false; hci.searched() } } else adapter?.cancelDiscovery() }
    private fun classic(address: String) = synchronized(near) { near[address] } ?: adapter?.getRemoteDevice(address)
    override fun name(address: String): String? = try { classic(address)?.name } catch (_: SecurityException) { null }
    override fun bonded(address: String) = try { adapter?.bondedDevices?.any { it.address == address } == true } catch (_: SecurityException) { false }
    @Suppress("DEPRECATION") private fun heard(i: Intent) { val d = if (Build.VERSION.SDK_INT >= 33) i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java) else i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE)
        when (i.action) {
            BluetoothDevice.ACTION_FOUND -> if (d != null) { synchronized(near) { near.putIfAbsent(d.address, d) }; try { if (d.type == BluetoothDevice.DEVICE_TYPE_CLASSIC || d.type == BluetoothDevice.DEVICE_TYPE_DUAL) hci.found(d.address, i.getParcelableExtra<BluetoothClass>(BluetoothDevice.EXTRA_CLASS)?.hashCode() ?: 0, i.getStringExtra(BluetoothDevice.EXTRA_NAME), i.getShortExtra(BluetoothDevice.EXTRA_RSSI, -70).toInt()) } catch (_: SecurityException) { } }
            BluetoothAdapter.ACTION_DISCOVERY_FINISHED -> if (searching) { searching = false; hci.searched() }
            BluetoothA2dp.ACTION_CONNECTION_STATE_CHANGED -> if (d != null) when (i.getIntExtra(BluetoothProfile.EXTRA_STATE, 0)) { BluetoothProfile.STATE_CONNECTED -> { playing += d.address; told(d.address) }; BluetoothProfile.STATE_DISCONNECTED -> { playing -= d.address; told(d.address) } }
            BluetoothDevice.ACTION_BOND_STATE_CHANGED -> if (d != null && d.address in pairing) when (i.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, 0)) { BluetoothDevice.BOND_BONDED -> { pairing -= d.address; fresh = d.address; h.postDelayed({ fresh = null }, 20000); hci.paired(d.address, true) }; BluetoothDevice.BOND_NONE -> { pairing -= d.address; hci.paired(d.address, false) } } } }
    override fun pair(address: String, classic: Boolean) = go("pair", { if (pairing.remove(address)) hci.paired(address, false) }) { val d = if (classic) classic(address) else device(address); if (classic) adapter?.cancelDiscovery(); pairing += address; if (d == null || d.bondState != BluetoothDevice.BOND_BONDING && !d.createBond()) { pairing -= address; hci.paired(address, false) } }

    // ---- headphones: Android's own, HarmonyOS is told about them ----
    private val playing = java.util.concurrent.ConcurrentHashMap.newKeySet<String>(); private var sound: BluetoothProfile? = null; @Volatile private var fresh: String? = null
    private fun kind(address: String) = try { classic(address)?.bluetoothClass } catch (_: SecurityException) { null }
    override fun sounds(address: String) = address in playing || kind(address)?.majorDeviceClass == BluetoothClass.Device.Major.AUDIO_VIDEO
    override fun plays(address: String) = address in playing
    private fun told(address: String) = hci.plays(address, kind(address)?.hashCode() ?: 0x240404, address in playing)
    override fun await(address: String) { h.postDelayed({ told(address) }, if (address == fresh) 12000 else 0) } // right after the pairing Android connects it by itself
    override fun ready() = go("headphones") { if (sound != null) { all(); return@go }
        adapter?.getProfileProxy(c, object : BluetoothProfile.ServiceListener { override fun onServiceConnected(p: Int, x: BluetoothProfile) = go("headphones") { sound = x; all() }
            override fun onServiceDisconnected(p: Int) = go("headphones") { sound = null; val l = playing.toList(); playing.clear(); l.forEach { told(it) } } }, BluetoothProfile.A2DP) }
    override fun loud(volume: Int) = Main.btVolume(volume)
    private fun all() { sound?.connectedDevices?.forEach { playing += it.address }; playing.forEach { told(it) } }

    // ---- HarmonyOS makes itself known ----
    private var told: AdvertiseCallback? = null
    override fun advertise(data: ByteArray?, more: ByteArray) = go("advertise") { val a = adapter?.bluetoothLeAdvertiser ?: return@go; told?.let { a.stopAdvertising(it) }; told = null; if (data == null) return@go
        val x = object : AdvertiseCallback() { override fun onStartFailure(e: Int) { Log.w(TAG, "advertise: error $e") } }; told = x
        a.startAdvertising(AdvertiseSettings.Builder().setAdvertiseMode(AdvertiseSettings.ADVERTISE_MODE_BALANCED).setConnectable(false).build(), parts(data), parts(more), x) }
    /** Android wants the data by its kinds. The flags it sets itself, and a name could only be the phone's. */
    private fun parts(d: ByteArray): AdvertiseData { val b = AdvertiseData.Builder(); var p = 0
        fun u(i: Int) = d[i].toInt() and 255
        fun uuid16(i: Int) = ParcelUuid(UUID((u(i) or (u(i + 1) shl 8)).toLong() shl 32 or 0x1000, -0x7fffff7fa064cb05L))
        fun uuid(i: Int): ParcelUuid { var l = 0L; var m = 0L; for (k in 7 downTo 0) { l = l shl 8 or u(i + k).toLong(); m = m shl 8 or u(i + 8 + k).toLong() }; return ParcelUuid(UUID(m, l)) }
        while (p < d.size) { val n = u(p); val at = p + 2; val end = p + 1 + n; if (n == 0 || end > d.size) break
            when (u(p + 1)) {
                2, 3 -> for (i in at until end - 1 step 2) b.addServiceUuid(uuid16(i))
                6, 7 -> for (i in at..end - 16 step 16) b.addServiceUuid(uuid(i))
                0x0a -> b.setIncludeTxPowerLevel(true)
                0x16 -> if (n >= 3) b.addServiceData(uuid16(at), d.copyOfRange(at + 2, end))
                0x21 -> if (n >= 17) b.addServiceData(uuid(at), d.copyOfRange(at + 16, end))
                0xff -> if (n >= 3) b.addManufacturerData(u(at) or (u(at + 1) shl 8), d.copyOfRange(at + 2, end)) }
            p = end }
        return b.build() }

    // ---- a BLE device's services ----
    /** One connection. Android does one thing at a time for it; the others wait in `jobs`. A job says whether Android has begun it. */
    private inner class Peer(val address: String) : BluetoothGattCallback() { var g: BluetoothGatt? = null; private val jobs = ArrayDeque<Pair<() -> Boolean, () -> Unit>>(); private var busy = false; private var quiet = false; private var open = false; var mtuPending = false
        fun job(refused: () -> Unit, f: (BluetoothGatt) -> Boolean) { jobs += { g?.let(f) == true } to refused; next() }
        private fun next() { while (!busy) { val (f, no) = jobs.removeFirstOrNull() ?: return; if (f()) busy = true else no() } }
        private fun did() { busy = false; next() }
        fun characteristic(at: Gatt.Place) = g?.services?.getOrNull(at.service)?.characteristics?.getOrNull(at.characteristic)
        private fun place(x: BluetoothGattCharacteristic): Gatt.Place? { g?.services?.forEachIndexed { s, v -> val k = v.characteristics.indexOfFirst { it === x || it.uuid == x.uuid && it.instanceId == x.instanceId && v.instanceId == x.service.instanceId && v.uuid == x.service.uuid }; if (k >= 0) return Gatt.Place(s, k) }; return null }
        fun put(x: BluetoothGatt, t: BluetoothGattCharacteristic, v: ByteArray, answer: Boolean): Boolean { val how = if (answer) BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT else BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE; quiet = !answer
            return if (Build.VERSION.SDK_INT >= 33) x.writeCharacteristic(t, v, how) == BluetoothStatusCodes.SUCCESS else { t.writeType = how; @Suppress("DEPRECATION") t.value = v; @Suppress("DEPRECATION") x.writeCharacteristic(t) } }
        fun put(x: BluetoothGatt, t: BluetoothGattDescriptor, v: ByteArray): Boolean { quiet = false; return if (Build.VERSION.SDK_INT >= 33) x.writeDescriptor(t, v) == BluetoothStatusCodes.SUCCESS else { @Suppress("DEPRECATION") t.value = v; @Suppress("DEPRECATION") x.writeDescriptor(t) } }
        override fun onConnectionStateChange(x: BluetoothGatt, status: Int, state: Int) { if (state == BluetoothProfile.STATE_CONNECTED) { try { if (!x.discoverServices()) x.disconnect() } catch (_: SecurityException) { try { x.close() } catch (_: RuntimeException) { }; if (peers[address] === this) peers -= address; hci.gone(address) } } else if (state == BluetoothProfile.STATE_DISCONNECTED) { Log.i(TAG, "a device has gone: $status"); try { x.close() } catch (_: RuntimeException) { }; if (peers[address] === this) peers -= address; hci.gone(address) } }
        override fun onServicesDiscovered(x: BluetoothGatt, status: Int) { if (open) return; if (status != 0) { try { x.disconnect() } catch (_: RuntimeException) { try { x.close() } catch (_: RuntimeException) { }; if (peers[address] === this) peers -= address; hci.gone(address) }; return }; open = true
            hci.connected(address, x.services.map { s -> Gatt.Service(s.uuid, s.characteristics.map { k -> Gatt.Characteristic(k.uuid, k.properties, k.descriptors.map { it.uuid }) }) }) }
        override fun onMtuChanged(x: BluetoothGatt, mtu: Int, status: Int) { if (!open || !mtuPending) return; mtuPending = false; hci.sized(address, if (status == 0) mtu else 23); did() }
        override fun onCharacteristicRead(x: BluetoothGatt, t: BluetoothGattCharacteristic, v: ByteArray, status: Int) { hci.value(address, status, v); did() }
        override fun onDescriptorRead(x: BluetoothGatt, t: BluetoothGattDescriptor, status: Int, v: ByteArray) { hci.value(address, status, v); did() }
        override fun onCharacteristicChanged(x: BluetoothGatt, t: BluetoothGattCharacteristic, v: ByteArray) { place(t)?.let { hci.changed(address, it, v) } }
        // Android 12
        @Deprecated("") @Suppress("DEPRECATION") override fun onCharacteristicRead(x: BluetoothGatt, t: BluetoothGattCharacteristic, status: Int) = onCharacteristicRead(x, t, t.value ?: ByteArray(0), status)
        @Deprecated("") @Suppress("DEPRECATION") override fun onDescriptorRead(x: BluetoothGatt, t: BluetoothGattDescriptor, status: Int) = onDescriptorRead(x, t, status, t.value ?: ByteArray(0))
        @Deprecated("") @Suppress("DEPRECATION") override fun onCharacteristicChanged(x: BluetoothGatt, t: BluetoothGattCharacteristic) = onCharacteristicChanged(x, t, t.value ?: ByteArray(0))
        override fun onCharacteristicWrite(x: BluetoothGatt, t: BluetoothGattCharacteristic, status: Int) { if (!quiet) hci.written(address, status); did() }
        override fun onDescriptorWrite(x: BluetoothGatt, t: BluetoothGattDescriptor, status: Int) { hci.written(address, status); did() } }

    override fun connect(address: String, type: Int) = go("connect", { peers.remove(address)?.g?.close(); hci.gone(address) }) { val d = device(address, type); val p = Peer(address); peers.put(address, p)?.g?.close(); p.g = if (on()) d?.connectGatt(c, false, p, BluetoothDevice.TRANSPORT_LE, BluetoothDevice.PHY_LE_1M_MASK, h) else null; if (p.g == null) { peers -= address; hci.gone(address) } }
    override fun disconnect(address: String) = go("disconnect") { peers.remove(address)?.g?.let { it.disconnect(); it.close() } }
    private fun job(address: String, refused: () -> Unit, f: Peer.(BluetoothGatt) -> Boolean) = go("device", refused) { val p = peers[address]; if (p == null) refused() else p.job(refused) { try { p.f(it) } catch (e: RuntimeException) { Log.w(TAG, "device: $e"); false } } }
    override fun mtu(address: String, size: Int) = job(address, { peers[address]?.mtuPending = false; hci.sized(address, 23) }) { mtuPending = true; val ok = it.requestMtu(size); if (!ok) mtuPending = false; ok }
    override fun read(address: String, at: Gatt.Place) = job(address, { hci.value(address, REFUSED, ByteArray(0)) }) { g -> val t = characteristic(at); if (at.descriptor < 0) t != null && g.readCharacteristic(t) else t?.descriptors?.getOrNull(at.descriptor)?.let { g.readDescriptor(it) } == true }
    override fun write(address: String, at: Gatt.Place, value: ByteArray, answer: Boolean) = job(address, { if (answer) hci.written(address, REFUSED) }) { g -> val t = characteristic(at); if (at.descriptor < 0) t != null && put(g, t, value, answer) else t?.descriptors?.getOrNull(at.descriptor)?.let { put(g, it, value) } == true }
    override fun listen(address: String, at: Gatt.Place, how: Int) = job(address, { hci.written(address, REFUSED) }) { g -> val t = characteristic(at); val s = t?.descriptors?.getOrNull(at.descriptor); t != null && s != null && g.setCharacteristicNotification(t, how != 0) && put(g, s, byteArrayOf(how.toByte(), 0)) }

    companion object { private const val TAG = "msh-bt"; private const val REFUSED = 0x0e
        @JvmField val NEEDS = arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT, Manifest.permission.BLUETOOTH_ADVERTISE)
        private var one: Bluetooth? = null
        /** Android does not tell an app the phone's address: each container has a made-up one, always the same. */
        @JvmStatic @SuppressLint("HardwareIds") fun start(c: Context, id: String) { if (one != null || !c.packageManager.hasSystemFeature(PackageManager.FEATURE_BLUETOOTH)) return
            val b = MessageDigest.getInstance("SHA-256").digest(("bluetooth " + android.provider.Settings.Secure.getString(c.contentResolver, android.provider.Settings.Secure.ANDROID_ID) + id).toByteArray()); b[0] = (b[0].toInt() and 0xfc or 2).toByte()
            one = Bluetooth(c.applicationContext, b.take(6).joinToString(":") { "%02X".format(it) }) } }
}
