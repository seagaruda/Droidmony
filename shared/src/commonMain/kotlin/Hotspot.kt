package droidmony

/** Android owns the radio. Guest requests are not state changes until confirmed by Android. */
class Hotspot {
    companion object {
        const val MIN_SDK = 36
        private val mac = Regex("[0-9a-f][02468ace](:[0-9a-f]{2}){5}")
        // Personal hotspot control does not depend on a guest SIM or its display orientation.
        fun requested(conf: Settings, sdk: Int) = sdk >= MIN_SDK && conf.on(Settings.HOTSPOT)
        // Do not silently grant write access to a container using the old read-only preview.
        const val TWO_WAY = "both"
        fun configRequested(conf: Settings, sdk: Int) = requested(conf, sdk) && conf[Settings.HOTSPOT_CONFIG] == TWO_WAY

        // Guests share Android's app UID. Check the runtime's executable and
        // the exact container root as well as the socket's peer credentials.
        fun follower(cmdline: String, root: String): Boolean {
            val args = cmdline.split('\u0000', limit = 4)
            return args.size >= 3 && args[0] == "msh" && args[2] == "/vendor/bin/msh_follow" &&
                Fleet.runtimeRoot(cmdline) == root
        }

        const val PROFILE_SIZE = 100
        const val NAME = 1
        const val PASSWORD = 2
        const val BAND = 4

        /** One message for msh_follow, never a line in a settings file. HarmonyOS has a
         * single band selector. Prefer 5 GHz when Android also allows 2.4 GHz. */
        fun config(ssid: ByteArray, password: String?, open: Boolean, bands: Int): ByteArray? {
            val band = when {
                bands and 2 != 0 -> 2
                bands and 1 != 0 -> 1
                else -> return null
            }
            if (ssid.size !in 1..32) return null
            val name = ssid.decodeToString()
            if (name.any { it.isISOControl() } || !name.encodeToByteArray().contentEquals(ssid)) return null
            if (open && !password.isNullOrEmpty()) return null
            if (!open && (password.isNullOrEmpty() || password.all { it == '*' } || password.any { it.isISOControl() })) return null
            val key = password.orEmpty().encodeToByteArray()
            try {
                if (!open && key.size !in 8..63) return null
                return ByteArray(PROFILE_SIZE).also {
                    it[0] = band.toByte()
                    it[1] = if (open) 0 else 2 // WIFI_SEC_TYPE_OPEN or WIFI_SEC_TYPE_PSK
                    ssid.copyInto(it, 2)
                    key.copyInto(it, 35)
                }
            } finally {
                key.fill(0)
            }
        }

        /** Only a guest edit relative to an acknowledged Android snapshot may be
         * written back. On first contact, stale data, or a conflict Android wins.
         * Verify the entire frame, including NUL padding, before using either string. */
        fun changes(host: ByteArray, guest: ByteArray, acknowledged: ByteArray?, revision: ByteArray): Int {
            if (host.size != PROFILE_SIZE || guest.size != PROFILE_SIZE || acknowledged == null ||
                !acknowledged.contentEquals(revision) || guest.contentEquals(host)) return 0
            if (guest[1] != host[1] || guest[0].toInt() !in 1..2) return 0
            val end = (2 until 35).firstOrNull { guest[it] == 0.toByte() } ?: return 0
            val stop = (35 until PROFILE_SIZE).firstOrNull { guest[it] == 0.toByte() } ?: return 0
            val name = guest.copyOfRange(2, end)
            val pass = guest.decodeToString(35, stop)
            val checked = config(name, pass, guest[1].toInt() == 0, guest[0].toInt()) ?: return 0
            try {
                if (!checked.contentEquals(guest)) return 0
                var fields = 0
                if ((2 until 35).any { host[it] != guest[it] }) fields = fields or NAME
                if ((35 until PROFILE_SIZE).any { host[it] != guest[it] }) fields = fields or PASSWORD
                if (host[0] != guest[0]) fields = fields or BAND
                return fields
            } finally {
                checked.fill(0)
            }
        }

    }

    // Opening Settings can reapply the *existing* device name as the SSID,
    // without a user edit. Keep the last confirmed SSID for that echo only.
    // Remember no password. A new name can still be edited from either side.
    class Names {
        private var confirmed: ByteArray? = null
        private var device: ByteArray? = null

        fun confirm(reply: ByteArray, readDeviceName: () -> String?) {
            val name = reply.copyOfRange(2, 35)
            if (name.contentEquals(confirmed)) return
            confirmed = name
            device = readDeviceName()?.encodeToByteArray()
                ?.takeIf { it.size in 1..32 && 0.toByte() !in it }?.copyOf(33)
        }

        fun filter(guest: ByteArray) {
            val alias = device ?: return
            if (alias.indices.all { guest[it + 2] == alias[it] }) confirmed?.copyInto(guest, 2)
        }
    }

    enum class Action { WAIT, ALREADY, REQUEST, RECONCILE }
    private var active: Boolean? = null
    private var pending: Boolean? = null
    private var serial = 0
    private var lastSwitch = ""
    var generation = 0
        private set
    private var refresh = ""
    private var guestStopUntil = 0L

    // Restart only the guest when Android has already applied the new settings.
    // Only one stop may be acknowledged locally, and only for this AP session.
    fun mirrorSettings(request: Int, now: Long): Boolean {
        if (!sharing || pending != null || request != generation || refresh.isEmpty() || now < guestStopUntil) return false
        guestStopUntil = now + 2000
        return true
    }

    /** A start can only use the reply to its own refresh, never an earlier
     * exchange that happened to finish after the user pressed the switch. */
    class Start(val generation: Int) {
        var revision: ByteArray? = null
            private set
        fun confirm(request: Int, saved: ByteArray) {
            if (request == generation && saved.size == 32) revision = saved
        }
    }

    // On some firmware a failed AP startup sends REMOVE immediately after
    // ENABLE. Never let that tear down a hotspot Android just started.
    private var mirroringUntil = 0L
    private var retried = false

    val sharing: Boolean get() = active == true

    class Lease(val name: String?, val ipv4: ByteArray? = null)

    /** One subscription. Only Soft AP associations decide who is online.
     * DHCP details can arrive first, last, or never. */
    inner class Clients {
        private var count = -1
        private var connected = setOf<String>()
        private var details = mapOf<String, Lease>()
        private var previous: String? = null

        fun stations(count: Int, addresses: List<String>?): String? {
            if (!sharing || count !in 0..255) return null
            val next = mutableSetOf<String>()
            for (address in addresses.orEmpty().take(count)) {
                val a = address.lowercase()
                if (mac.matches(a) && a != "00:00:00:00:00:00" && a != "02:00:00:00:00:00") next.add(a)
            }
            details = details - (connected - next)
            connected = next
            this.count = count
            return snapshot()
        }

        fun leases(values: Map<String, Lease>): String? {
            if (!sharing) return null
            details = values.mapKeys { it.key.lowercase() }
            return snapshot()
        }

        // DHCP leases use space-delimited fields and a 128-byte name buffer.
        private fun hostname(value: String?): String {
            val name = value?.trim()?.replace(' ', '\u00a0') ?: return "unknown"
            if (name.isEmpty() || name.any { it.isISOControl() || it in '\u2028'..'\u202e' || it in '\u2066'..'\u2069' })
                return "unknown"
            return if (name.encodeToByteArray().size < 128) name else "unknown"
        }

        private fun snapshot(): String? {
            if (count < 0) return null
            // Fill redacted slots without colliding with any known address.
            val addresses = connected.sorted().toMutableList()
            var slot = 1
            while (addresses.size < count) {
                val address = "02:6d:73:68:01:" + (slot++).toString(16).padStart(2, '0')
                if (address !in connected) addresses.add(address)
            }
            // OpenHarmony looks up the MAC, IPv4 address and hostname in fields
            // 1, 2 and 9. Android owns the leases, including their lifetimes.
            val rows = buildString {
                for (address in addresses) {
                    val lease = if (address in connected) details[address] else null
                    val ip = lease?.ipv4?.takeIf { it.size == 4 }
                        ?.joinToString(".") { (it.toInt() and 255).toString() } ?: "unknown"
                    append("$address $ip 0 0 0 0 0 0 ${hostname(lease?.name)}\n")
                }
            }
            if (rows == previous) return null
            previous = rows
            return rows
        }
    }

    fun request(enable: Boolean, now: Long): Action {
        if (active == null || pending != null) return Action.WAIT
        if (!enable && now < guestStopUntil) {
            guestStopUntil = 0
            return Action.ALREADY
        }
        if (active == enable) {
            if (enable) mirroringUntil = now + 1000
            return Action.ALREADY
        }
        if (!enable && now < mirroringUntil) return Action.RECONCILE
        pending = enable
        return Action.REQUEST
    }

    /** A single retry per Android transition. Do not loop if the guest keeps failing. */
    fun retry(): String? {
        if (retried || active != true) return null
        retried = true
        return snapshot(false)
    }

    fun observed(enabled: Boolean): String? {
        if (active == enabled) return null
        active = enabled
        mirroringUntil = 0
        guestStopUntil = 0
        retried = false
        val echo = pending == enabled
        if (echo) pending = null
        return snapshot(echo)
    }

    /** The service also waits for a real interface callback. It may beat the app callback. */
    fun completed(enable: Boolean, success: Boolean): String? {
        if (pending != enable) return null
        pending = null
        if (success) active = enable
        return snapshot(success)
    }

    /** The follower already reads the switch. Change only the second line so
     * requesting the settings cannot replay a start, stop or acknowledgement. */
    fun refreshConfig(enabled: Boolean): String? {
        if (enabled) generation = if (generation == Int.MAX_VALUE) 1 else generation + 1
        if (!enabled) guestStopUntil = 0
        refresh = if (enabled) "refresh=$generation\n" else ""
        return if (lastSwitch.isEmpty()) null else lastSwitch + refresh
    }

    private fun snapshot(echo: Boolean): String {
        serial++
        lastSwitch = "on=" + (if (active == true) "1" else "0") + " " + (if (echo) "local" else "host") + " " + serial + "\n"
        return lastSwitch + refresh
    }
}
