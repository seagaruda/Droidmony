package droidmony

/** Android owns the radio. Guest requests are not state changes until confirmed by Android. */
class Hotspot {
    companion object {
        const val MIN_SDK = 36
        private val mac = Regex("[0-9a-f][02468ace](:[0-9a-f]{2}){5}")
        // Personal hotspot control does not depend on a guest SIM or its display orientation.
        fun requested(conf: Settings, sdk: Int) = sdk >= MIN_SDK && conf.on(Settings.HOTSPOT)
    }

    enum class Action { WAIT, ALREADY, REQUEST, RECONCILE }
    private var active: Boolean? = null
    private var pending: Boolean? = null
    private var serial = 0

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

    private fun snapshot(echo: Boolean): String {
        serial++
        return "on=" + (if (active == true) "1" else "0") + " " + (if (echo) "local" else "host") + " " + serial + "\n"
    }
}
