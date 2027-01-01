package droidmony

/** Platform-independent parsing, validation, and formatting for host Wi-Fi scan results and credentials. */
object WifiScan {
    const val PLACEHOLDER_PSK = "msh-no-password"
    const val MAX_APS = 64

    data class Ap(val ssid: String, val bssid: String, val freq: Int, val rssi: Int, val sec: Int, val std: Int)

    fun cleanSsid(raw: String): String {
        if (raw.isEmpty()) return ""
        val sanitized = buildString(raw.length) {
            for (ch in raw) append(if (ch == '\r' || ch == '\n' || ch == '\t') ' ' else ch)
        }
        if (sanitized.isEmpty()) return ""
        val out = StringBuilder()
        var bytes = 0
        var i = 0
        while (i < sanitized.length) {
            val ch = sanitized[i]
            val next = if (ch.isHighSurrogate() && i + 1 < sanitized.length && sanitized[i + 1].isLowSurrogate()) {
                sanitized.substring(i, i + 2)
            } else {
                ch.toString()
            }
            val add = next.encodeToByteArray().size
            if (bytes + add > 32) break
            out.append(next)
            bytes += add
            i += next.length
        }
        return out.toString()
    }

    fun validBssid(bssid: String): Boolean {
        val norm = bssid.trim().lowercase()
        val parts = norm.split(':')
        if (parts.size != 6) return false
        if (norm == "00:00:00:00:00:00") return false
        return parts.all { p -> p.length == 2 && p.all { it in '0'..'9' || it in 'a'..'f' } }
    }

    /** Synthesizes a deterministic locally-administered unicast BSSID when an OEM masks MAC bytes with '*'. */
    fun syntheticBssid(ssid: String, freq: Int): String {
        var h = 0x811c9dc5.toInt()
        for (b in "$ssid|$freq".encodeToByteArray()) {
            h = (h xor (b.toInt() and 0xff)) * 0x01000193
        }
        val b3 = (h ushr 16) and 0xff
        val b4 = (h ushr 8) and 0xff
        val b5 = h and 0xff
        val hex = "0123456789abcdef"
        fun byteHex(v: Int) = "${hex[(v ushr 4) and 0xf]}${hex[v and 0xf]}"
        return "02:6d:73:${byteHex(b3)}:${byteHex(b4)}:${byteHex(b5)}"
    }

    /** True for synthetic or placeholder MACs that must not be passed as a target BSSID lock when connecting. */
    fun isSyntheticBssid(bssid: String): Boolean {
        val norm = bssid.trim().lowercase()
        return norm == "02:00:00:00:00:00" || norm.startsWith("02:6d:73:")
    }

    fun inferStd(freq: Int): Int = when {
        freq >= 5945 -> 6
        freq >= 5000 -> 5
        freq > 0 -> 4
        else -> 0
    }

    fun secFromFlags(flags: String): Int {
        val u = flags.uppercase()
        return when {
            "SAE" in u -> 4
            "OWE" in u -> 6
            "EAP" in u -> 3
            "PSK" in u || "WPA" in u || "RSN" in u -> 2
            "WEP" in u -> 1
            else -> 0
        }
    }

    fun cmdSecArg(sec: Int): String = when (sec) {
        0 -> "open"
        6 -> "owe"
        4 -> "wpa3"
        1 -> "wep"
        else -> "wpa2"
    }

    fun isPlaceholderSecret(s: String): Boolean = s == PLACEHOLDER_PSK

    fun isRawHexPsk(s: String): Boolean =
        s.length == 64 && s.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }

    fun isRawWepHexKey(s: String): Boolean =
        (s.length == 10 || s.length == 26 || s.length == 58) &&
            s.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }

    fun validSecret(sec: Int, pass: String): Boolean = when (sec) {
        0, 6 -> true
        1 -> !isPlaceholderSecret(pass) && pass.isNotEmpty() && pass.length <= 64
        4 -> !isPlaceholderSecret(pass) && pass.encodeToByteArray().size in 1..63
        2 -> !isPlaceholderSecret(pass) && (isRawHexPsk(pass) || pass.encodeToByteArray().size in 8..63)
        else -> false
    }

    fun formatScan(aps: List<Ap>, max: Int = MAX_APS): String {
        val seen = HashSet<String>()
        val kept = ArrayList<Ap>(aps.size)
        for (ap in aps) {
            val bssid = ap.bssid.trim().lowercase()
            if (!validBssid(bssid) || ap.freq <= 0) continue
            val ssid = cleanSsid(ap.ssid)
            if (ssid.isEmpty()) continue
            val rssi = if (ap.rssi >= 0 || ap.rssi < -120) -60 else ap.rssi
            val std = if (ap.std > 0) ap.std else inferStd(ap.freq)
            kept += Ap(ssid, bssid, ap.freq, rssi, ap.sec, std)
        }
        kept.sortByDescending { it.rssi }
        val sb = StringBuilder()
        var n = 0
        for (ap in kept) {
            if (!seen.add(ap.bssid)) continue
            sb.append(ap.bssid).append('\t')
                .append(ap.freq).append('\t')
                .append(ap.rssi).append('\t')
                .append(ap.sec).append('\t')
                .append(ap.std).append('\t')
                .append(ap.ssid).append('\n')
            if (++n >= max) break
        }
        return sb.toString()
    }

    // Android 12+ / MIMO drivers append per-chain antenna RSSI directly to the RSSI column (e.g. "-87(0:-92/1:-89)").
    private val SCAN_HEAD_REGEX = Regex("""^([0-9a-fA-F*:]{17})\s+(\d+)\s+(-?\d+)\S*\s+(\S+)\s+(.*)$""")
    private val CAP_EXACT = setOf(
        "ESS", "IBSS", "WPS", "MFPC", "MFPR", "WEP", "OPEN", "PASSPOINT",
        "HS20", "UTF-8", "RRM", "P2P", "DPP", "TWT", "PREAUTH", "PRIVACY",
        "WPA", "WPA2", "WPA3", "RSN", "SAE", "OWE", "OSEN", "MLO", "UNKNOWN"
    )
    private val CAP_PREFIX = Regex("""^(?:WPA2?|WPA3|RSN|WAPI|OWE|SAE|OSEN|FILS|EAP|PSK|DPP|WFA|FT|SUITE|IEEE8021X|WEP|VENDOR|UNKNOWN)[-+/_]""")

    private fun isCapabilityFlag(token: String): Boolean {
        val u = token.uppercase()
        return u in CAP_EXACT || CAP_PREFIX.containsMatchIn(u)
    }

    fun parseCmdScanLine(raw: String): Ap? {
        val line = raw.trimStart(' ', '\t').trimEnd('\r', '\n', ' ', '\t')
        if (line.isEmpty() || line.startsWith("BSSID")) return null
        val m = SCAN_HEAD_REGEX.matchEntire(line) ?: return null
        val rawBssid = m.groupValues[1].lowercase()
        val freq = m.groupValues[2].toIntOrNull() ?: return null
        val rssi = m.groupValues[3].toIntOrNull() ?: return null
        // cmd wifi list-scan-results right-pads the SSID column with spaces; trimEnd() removes column padding.
        val rest = m.groupValues[5].trimEnd()
        if (rest.isEmpty()) return null
        // Strip only contiguous trailing recognized [FLAG] tokens so SSIDs like "My Home [5G]" stay intact.
        var end = rest.length
        var foundFlags = false
        while (end > 0 && rest[end - 1] == ']') {
            val open = rest.lastIndexOf('[', end - 1)
            if (open < 0) break
            val group = rest.substring(open + 1, end - 1)
            if ('[' in group || !isCapabilityFlag(group)) break
            if (open > 0 && rest[open - 1] != ']' && !rest[open - 1].isWhitespace()) break
            end = open
            foundFlags = true
        }
        val flags = if (foundFlags) rest.substring(end).trim() else ""
        val ssid = (if (foundFlags) rest.substring(0, end) else rest).trimEnd()
        if (ssid.isEmpty()) return null
        val bssid = when {
            validBssid(rawBssid) -> rawBssid
            '*' in rawBssid -> syntheticBssid(ssid, freq)
            else -> return null
        }
        return Ap(ssid, bssid, freq, rssi, secFromFlags(flags), inferStd(freq))
    }

    fun parseCmdScanResults(output: String): List<Ap> {
        val out = ArrayList<Ap>()
        for (raw in output.lineSequence()) {
            val ap = parseCmdScanLine(raw)
            if (ap != null) out += ap
        }
        return out
    }

    private fun parseWifiStandard(raw: String?): Int? {
        val v = raw?.trim()?.lowercase()?.replace("-", "")?.replace(" ", "") ?: return null
        return when {
            v == "11be" || v == "wifi7" -> 8
            v == "11ax" || v == "wifi6" -> 6
            v == "11ac" || v == "wifi5" -> 5
            v == "11n" || v == "wifi4" -> 4
            v == "legacy" || v == "11a" || v == "11b" || v == "11g" -> 1
            else -> v.toIntOrNull()?.takeIf { it in 1..8 }
        }
    }

    private fun primaryClientSection(output: String): String {
        val marker = "==== ClientModeManager instance:"
        val roleIdx = output.indexOf("ROLE_CLIENT_PRIMARY")
        if (roleIdx < 0) return output
        val start = output.lastIndexOf(marker, roleIdx).takeIf { it >= 0 } ?: 0
        val nextHeader = output.indexOf(marker, roleIdx)
        return if (nextHeader > start) output.substring(start, nextHeader) else output.substring(start)
    }

    /** Parses `cmd wifi status` output into /dev/msh/wifi key=value lines, or "" if disconnected. */
    fun parseCmdStatus(output: String): String {
        if (output.isEmpty() || "Wifi is disabled" in output) return ""
        val section = primaryClientSection(output)
        val ssidMatch = Regex("""(?m)^Wifi is connected to "(.+)"[ \t]*\r?$""").find(section)
            ?: Regex("""\bSSID:\s*"(.+)",\s*BSSID:""").find(section)
            ?: Regex("""\bSSID:\s*"([^"]+)"""").find(section)
            ?: return ""
        val ssid = cleanSsid(ssidMatch.groupValues[1])
        if (ssid.isEmpty() || ssid.equals("<unknown ssid>", ignoreCase = true)) return ""
        val rawBssid = Regex("""\bBSSID:\s*([0-9a-fA-F*:]{17})""").find(section)?.groupValues?.get(1)?.lowercase() ?: ""
        val bssid = if (validBssid(rawBssid)) rawBssid else "02:00:00:00:00:00"
        val rssiRaw = Regex("""\bRSSI:\s*(-?\d+)""").find(section)?.groupValues?.get(1)?.toIntOrNull() ?: -60
        val rssi = if (rssiRaw >= 0 || rssiRaw < -120) -60 else rssiRaw
        val freq = Regex("""\bFrequency:\s*(\d+)""").find(section)?.groupValues?.get(1)?.toIntOrNull()?.takeIf { it > 0 } ?: 5180
        val speed = Regex("""\bLink speed:\s*(\d+)""").find(section)?.groupValues?.get(1)?.toIntOrNull()?.takeIf { it > 0 } ?: 100
        val sec = Regex("""\b(?:Current security type|Security type):\s*(\d+)""").find(section)?.groupValues?.get(1)?.toIntOrNull() ?: 2
        val stdToken = Regex("""\bWi-Fi standard:\s*([^,\r\n]+)""").find(section)?.groupValues?.get(1)
        val std = parseWifiStandard(stdToken) ?: inferStd(freq)
        return "ssid=$ssid\nbssid=$bssid\nrssi=$rssi\nfreq=$freq\nspeed=$speed\nsecurity=$sec\nstandard=$std\n"
    }
}
