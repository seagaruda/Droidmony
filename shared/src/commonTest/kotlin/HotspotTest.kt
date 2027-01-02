package droidmony

import kotlin.test.*
import droidmony.Hotspot.Action.*
import droidmony.Hotspot.Lease

class HotspotTest {
    private val first = "da:10:20:30:40:50"
    private val second = "60:af:43:00:00:02"
    private fun row(mac: String, name: String = "unknown", ip: String = "unknown") = "$mac $ip 0 0 0 0 0 0 $name\n"

    private fun Hotspot.Clients.hostnames(values: Map<String, String>) = leases(values.mapValues { Lease(it.value) })

    @Test fun rapidGuestRestartRequiresAConfirmedFreshProfile() {
        val h = Hotspot()
        h.observed(true)
        h.refreshConfig(true)
        val old = h.generation
        assertEquals(REQUEST, h.request(false, 0))
        h.observed(false)
        assertEquals(REQUEST, h.request(true, 182))
        h.refreshConfig(true)
        val gate = Hotspot.Start(h.generation)
        val saved = ByteArray(32) { 1 }
        gate.confirm(old, saved)
        gate.confirm(h.generation, ByteArray(0))
        assertNull(gate.revision)
        assertFalse(h.mirrorSettings(h.generation, 200))
        gate.confirm(h.generation, saved)
        assertContentEquals(saved, gate.revision)
        h.completed(true, true)
        assertTrue(h.sharing)
    }

    @Test fun androidRestartConsumesOnlyOneGuestStop() {
        val h = Hotspot()
        h.observed(true)
        h.refreshConfig(true)
        assertFalse(h.mirrorSettings(h.generation - 1, 5))
        assertTrue(h.mirrorSettings(h.generation, 5))
        assertFalse(h.mirrorSettings(h.generation, 6))
        assertEquals(ALREADY, h.request(false, 7))
        assertTrue(h.sharing)
        assertEquals(REQUEST, h.request(false, 8))
        h.completed(false, true)
        assertFalse(h.sharing)
        assertFalse(h.mirrorSettings(h.generation, 10))
    }

    @Test fun anOldRestartCannotSwallowAManualStop() {
        for (mode in 0..2) {
            val h = Hotspot()
            h.observed(true)
            h.refreshConfig(true)
            assertTrue(h.mirrorSettings(h.generation, 0))
            if (mode == 0) h.refreshConfig(false)
            if (mode == 1) { h.observed(false); h.observed(true) }
            assertEquals(REQUEST, h.request(false, if (mode == 2) 2100 else 50))
        }
    }

    @Test fun refreshingSettingsNeverReplaysTheSwitch() {
        val h = Hotspot()
        assertNull(h.refreshConfig(true)) // no interface observation yet
        assertEquals("on=0 host 1\nrefresh=1\n", h.observed(false))
        assertEquals(REQUEST, h.request(true, 1))
        assertEquals("on=0 host 1\nrefresh=2\n", h.refreshConfig(true))
        assertEquals("on=1 local 2\nrefresh=2\n", h.completed(true, true))
        assertEquals("on=1 local 2\n", h.refreshConfig(false))
        assertEquals("on=1 local 2\nrefresh=3\n", h.refreshConfig(true))
        assertEquals("on=0 host 3\nrefresh=3\n", h.observed(false))
        assertEquals("on=0 host 3\n", h.refreshConfig(false))
        assertEquals("on=1 host 4\n", h.observed(true))
    }

    @Test fun onlyActiveSharingAcceptsClients() {
        val h = Hotspot()
        val list = h.Clients()
        assertNull(list.stations(1, listOf(first)))
        h.observed(false)
        assertEquals(REQUEST, h.request(true, 10))
        assertNull(list.hostnames(mapOf(first to "stale")))
        assertNull(list.stations(1, listOf(first)))
        h.observed(true)
        assertEquals("", list.stations(0, null))
        assertEquals(row(first), list.stations(1, listOf(first)))
        assertEquals("", list.stations(0, null))
        h.observed(false)
        assertNull(list.stations(1, listOf(first)))
    }

    @Test fun clientCountCannotOverflowAnonymousSlotsOrDriveTheSwitch() {
        val h = Hotspot()
        val list = h.Clients()
        h.observed(false)
        assertEquals(REQUEST, h.request(true, 10))
        assertEquals("on=1 local 2\n", h.completed(true, true))
        assertNull(list.stations(-1, null))
        assertNull(list.stations(256, null))
        assertEquals(255, list.stations(255, null)!!.trim().lines().distinct().size)
        assertNull(h.observed(true))
        assertEquals(REQUEST, h.request(false, 2000))
        assertEquals("on=0 local 3\n", h.completed(false, true))
        assertNull(list.stations(0, null))
    }

    @Test fun namesFollowAssociationsByMacEvenAtTheSameCount() {
        val h = Hotspot().apply { observed(true) }
        val list = h.Clients()
        assertNull(list.hostnames(mapOf(first to "laptop", second to "tablet")))
        assertEquals(row(first, "laptop"), list.stations(1, listOf(first.uppercase())))
        assertEquals(row(second, "tablet"), list.stations(1, listOf(second)))
        assertEquals(row(second, "tablet") + row(first), list.stations(2, listOf(first, second)))
        assertNull(list.stations(2, listOf(second, first)))
        assertEquals(row(second) + row(first, "new"), list.hostnames(mapOf(first.uppercase() to "new")))
        assertEquals(row(second) + row(first), list.hostnames(emptyMap()))
        assertEquals("", list.stations(0, emptyList()))
        assertNull(list.hostnames(mapOf(first to "stale")))
        assertEquals(row(first), h.Clients().stations(1, listOf(first)))
    }

    @Test fun ipv4AndNameCanArriveIndependentlyAndChangeWithoutAJoin() {
        val list = Hotspot().apply { observed(true) }.Clients()
        val ip = byteArrayOf(192.toByte(), 168.toByte(), 1, 254.toByte())
        assertEquals(row(first), list.stations(1, listOf(first)))
        assertEquals(row(first, ip = "192.168.1.254"), list.leases(mapOf(first to Lease(null, ip))))
        assertEquals(row(first, "tablet", "192.168.1.254"), list.leases(mapOf(first to Lease("tablet", ip))))
        assertEquals(row(first, "tablet", "10.0.0.7"),
            list.leases(mapOf(first to Lease("tablet", byteArrayOf(10, 0, 0, 7)))))
        assertEquals(row(first, "tablet"), list.leases(mapOf(first to Lease("tablet", ByteArray(16)))))
        assertEquals(row(first), list.leases(emptyMap()))
    }

    @Test fun ipsFollowMacsAndDoNotSurviveDisconnects() {
        val list = Hotspot().apply { observed(true) }.Clients()
        val a = Lease("same", byteArrayOf(10, 0, 0, 9))
        val b = Lease("same", byteArrayOf(10, 0, 0, 8))
        assertNull(list.leases(mapOf(first to a, second to b)))
        assertEquals(row(second, "same", "10.0.0.8") + row(first, "same", "10.0.0.9"),
            list.stations(2, listOf(first, second)))
        assertEquals(row(first, "same", "10.0.0.9"), list.stations(1, listOf(first)))
        assertEquals(row(second), list.stations(1, listOf(second)))
    }

    @Test fun redactedAndInvalidAddressesNeverBorrowAnIdentity() {
        val list = Hotspot().apply { observed(true) }.Clients()
        val slot = "02:6d:73:68:01:01"
        list.hostnames(mapOf(slot to "real", "02:6d:73:68:01:02" to "wrong"))
        val addresses = listOf("", "00:00:00:00:00:00", "02:00:00:00:00:00", "ff:ff:ff:ff:ff:ff",
            "01:23:45:67:89:ab", "x\n$first", slot, slot)
        val rows = list.stations(addresses.size, addresses)!!.trim().lines()
        assertEquals(addresses.size, rows.distinct().size)
        assertEquals(row(slot, "real").trim(), rows.first())
        assertTrue(rows.drop(1).all { it.startsWith("02:6d:73:68:01:") && it.endsWith(" unknown") })
    }

    @Test fun dhcpNameFitsOneFieldAndCannotAddRows() {
        val list = Hotspot().apply { observed(true) }.Clients()
        list.stations(1, listOf(first))
        for (bad in listOf("a\n$second", "x\u0000y", "a\tb", "a\u202eb", "中".repeat(43), "x".repeat(128))) {
            assertNull(list.hostnames(mapOf(first to bad)))
        }
        assertEquals(row(first, "我的\u00a0Mac"), list.hostnames(mapOf(first to " 我的 Mac ")))
        assertEquals(row(first, "x".repeat(127)), list.hostnames(mapOf(first to "x".repeat(127))))
    }

    @Test fun optInIsPerContainerAndIndependentOfSimSupport() {
        for (kind in listOf("phone", "tablet", "pc")) {
            val original = Device("first", Settings("kind=$kind\n"))
            assertFalse(Hotspot.requested(original.conf, 37))
            original.conf[Settings.HOTSPOT] = "1"
            assertFalse(Hotspot.configRequested(original.conf, 37))
            original.conf[Settings.HOTSPOT_CONFIG] = "1"
            assertFalse(Hotspot.configRequested(original.conf, 37)) // no old read-only grant
            original.conf[Settings.HOTSPOT_CONFIG] = Hotspot.TWO_WAY
            val saved = Settings(original.conf.toString())
            assertTrue(Hotspot.configRequested(saved, 36))
            assertFalse(Hotspot.configRequested(saved, 35))
            assertTrue(Hotspot.requested(saved, 36))
            assertFalse(Hotspot.requested(saved, 35))
            val shared = Fleet.beside(original, "Second")
            assertFalse(Hotspot.requested(shared, 37))
            assertFalse(shared.has(Settings.HOTSPOT))
            assertFalse(shared.has(Settings.HOTSPOT_CONFIG))
            shared[Settings.HOTSPOT] = "1"
            assertFalse(Hotspot.configRequested(shared, 37))
            original.conf[Settings.HOTSPOT] = "0"
            assertFalse(Hotspot.configRequested(original.conf, 37))
            assertTrue(Hotspot.requested(shared, 37))
            assertFalse(Hotspot.requested(original.conf, 37))
            assertFalse(Hotspot.requested(Fleet.beside(Device("second", shared), "Third"), 37))
        }
    }

    @Test fun onlyTheCurrentContainersNetworkHelperMayReceiveTheProfile() {
        val root = "/files/d2/root"
        fun allowed(vararg words: String) = Hotspot.follower(words.joinToString("\u0000"), root)
        val follower = "/vendor/bin/msh_follow"
        assertTrue(allowed("msh", "+$root", follower, follower))
        assertTrue(allowed("msh", "+!$root", follower))
        assertFalse(allowed("msh", "+/files/d1/root", follower))
        assertFalse(allowed("msh", "+$root", "/system/bin/sh", follower))
        assertFalse(allowed("msh", "+$root", "$follower.old"))
        assertFalse(allowed("/app/libmsh.so", root, follower))
        assertFalse(allowed(""))
    }

    @Test fun configKeepsUtf8AndSpacesAndProjectsOneSupportedBand() {
        val name = (" 热点=" + "x".repeat(24)).encodeToByteArray()
        val pass = " pass=".padEnd(63, ' ')
        val frame = assertNotNull(Hotspot.config(name, pass, false, 3))
        assertEquals(100, frame.size)
        assertContentEquals(byteArrayOf(2, 2), frame.copyOfRange(0, 2))
        assertContentEquals(name + 0.toByte(), frame.copyOfRange(2, 35))
        assertContentEquals(pass.encodeToByteArray() + byteArrayOf(0, 0), frame.copyOfRange(35, 100))
        assertEquals(2, Hotspot.config(name, pass, false, 2)!![0].toInt())
        val open = assertNotNull(Hotspot.config(name, null, true, 1))
        assertContentEquals(byteArrayOf(1, 0), open.copyOfRange(0, 2))
        assertTrue(open.drop(35).all { it == 0.toByte() })
    }

    @Test fun partialOrMaskedProfilesNeverClearAKeyOrOpenTheGuestHotspot() {
        val name = "demo".encodeToByteArray()
        for (key in listOf(null, "", "*", "********", "short", "wrong\nkey", "bad\u0000data", "x".repeat(64))) {
            assertNull(Hotspot.config(name, key, false, 1))
        }
        for (bad in listOf(byteArrayOf(), byteArrayOf(-1), ByteArray(33) { 65 }, "a\u0000b".encodeToByteArray())) {
            assertNull(Hotspot.config(bad, "12345678", false, 1))
        }
        assertNull(Hotspot.config(name, "12345678", true, 2))
        for (bands in listOf(0, 4, 8)) assertNull(Hotspot.config(name, "12345678", false, bands))
    }

    private fun profile(name: String = "Guest", password: String? = "test 1234", band: Int = 3) =
        Hotspot.config(name.encodeToByteArray(), password, password == null, band)!!

    @Test fun openingSettingsDoesNotRenameTheHostOrHideOtherChanges() {
        val names = Hotspot.Names()
        val host = profile("Home")
        names.confirm(host) { "我的手机" }
        val automatic = profile("我的手机")
        names.filter(automatic)
        assertContentEquals(host, automatic)
        val save = profile("我的手机", "different key", 1)
        names.filter(save)
        assertContentEquals(profile("Home", "different key", 1), save)
        names.confirm(save) { error("unchanged name") }
        val rename = profile("我的手机 2")
        names.filter(rename)
        assertContentEquals(profile("我的手机 2"), rename)
        names.confirm(rename) { "我的手机 2" }
        val back = profile("我的手机")
        names.filter(back)
        assertContentEquals(profile("我的手机"), back)
    }

    @Test fun unknownDeviceNameDoesNotBlockGuestEdits() {
        for (alias in listOf(null, "", "a".repeat(33))) {
            val names = Hotspot.Names()
            names.confirm(profile("Host")) { alias }
            val guest = profile("Guest")
            names.filter(guest)
            assertContentEquals(profile("Guest"), guest)
        }
    }

    @Test fun androidWinsAtStartupAfterReconnectAndOnConcurrentEdits() {
        val version = byteArrayOf(1)
        val stale = profile("Older")
        assertEquals(0, Hotspot.changes(profile(), stale, null, version))
        assertEquals(0, Hotspot.changes(profile(), stale, byteArrayOf(2), version))
        assertEquals(0, Hotspot.changes(profile(), profile(), version, version))
        // Two host configurations can have the same single-band projection.
        assertEquals(0, Hotspot.changes(profile(band = 2), stale, version, byteArrayOf(3)))
    }

    @Test fun writeBackOnlyEditedFieldsAndDoNotEchoConfirmedChanges() {
        val original = profile()
        val version = byteArrayOf(4)
        fun changes(edit: ByteArray) = Hotspot.changes(original, edit, version, version.copyOf())
        assertEquals(Hotspot.NAME, changes(profile("我的热点")))
        assertEquals(Hotspot.PASSWORD, changes(profile(password = "updated pass")))
        assertEquals(Hotspot.BAND, changes(profile(band = 1)))
        val next = profile("Changed", "new password", 1)
        assertEquals(Hotspot.NAME or Hotspot.PASSWORD or Hotspot.BAND, changes(next))
        assertEquals(0, Hotspot.changes(next, next, version, version))
        assertEquals(Hotspot.NAME, Hotspot.changes(profile(password = null),
            profile("New", null), version, version))
    }

    @Test fun guestCannotChangeSecurityOrSendTruncatedOrMaskedFields() {
        val version = byteArrayOf(7)
        val host = profile()
        for (edit in listOf(profile("new", null), profile("new").copyOf(99),
            profile("new").apply { this[0] = 4 }, profile("new").apply { this[1] = 4 },
            profile("new").apply { this[3] = -1 }, profile("new").apply { this[41] = 0 },
            profile("new").apply { fill(65, 2, 35) }, profile("new").apply { fill(65, 35) },
            profile("new").apply { fill(42, 35, 44) }, profile("new").apply { this[98] = 1 })) {
            assertEquals(0, Hotspot.changes(host, edit, version, version))
        }
        assertEquals(0, Hotspot.changes(profile(password = null), host, version, version))
    }

    @Test fun changingContainersDoesNotCarryOverPendingCommands() {
        val first = Hotspot()
        val second = Hotspot()
        first.observed(false)
        assertEquals(REQUEST, first.request(true, 10))
        assertEquals(WAIT, second.request(false, 20))
        assertEquals("on=1 host 1\n", second.observed(true))
        assertEquals("on=1 local 2\n", first.completed(true, true))
        assertEquals(REQUEST, second.request(false, 30))
    }

    @Test fun waitForAndroidThenFollowWithoutEcho() {
        val h = Hotspot()
        assertEquals(WAIT, h.request(false, 20))
        assertEquals("on=1 host 1\n", h.observed(true))
        assertEquals(ALREADY, h.request(true, 10))
        assertNull(h.observed(true))
        assertEquals("on=0 host 2\n", h.observed(false))
        assertEquals(ALREADY, h.request(false, 20))
    }
    @Test fun onlyOneRequestAndOneAcknowledgement() {
        val h = Hotspot()
        h.observed(false)
        assertEquals(REQUEST, h.request(true, 10))
        assertEquals(WAIT, h.request(false, 20))
        assertEquals("on=1 local 2\n", h.observed(true))
        assertNull(h.completed(true, true))
        assertEquals(REQUEST, h.request(false, 20))
        assertEquals("on=0 local 3\n", h.completed(false, true))
        assertNull(h.observed(false))
    }
    @Test fun failuresReconcileAndLateRepliesCannotUndoAnExternalChange() {
        val h = Hotspot()
        h.observed(true)
        assertEquals(REQUEST, h.request(false, 20))
        assertEquals("on=1 host 2\n", h.completed(false, false))
        assertEquals(REQUEST, h.request(false, 20))
        h.observed(false)
        assertEquals("on=1 host 4\n", h.observed(true))
        assertNull(h.completed(false, true))
        assertEquals(ALREADY, h.request(true, 10))
    }
    @Test fun mirrorRollbackDoesNotStopTheHostOrLoop() {
        val h = Hotspot()
        h.observed(true)
        assertEquals(ALREADY, h.request(true, 100))
        assertEquals(RECONCILE, h.request(false, 240))
        assertEquals("on=1 host 2\n", h.retry())
        assertEquals(ALREADY, h.request(true, 1520))
        assertEquals(RECONCILE, h.request(false, 1900))
        assertNull(h.retry())
        assertEquals(REQUEST, h.request(false, 2650))
        assertEquals("on=0 local 3\n", h.completed(false, true))
    }
    @Test fun disabledByDefaultAndGuestMayUndoItsOwnStartImmediately() {
        assertFalse(Settings().on(Settings.HOTSPOT))
        val h = Hotspot()
        h.observed(false)
        assertEquals(REQUEST, h.request(true, 150))
        h.observed(true)
        assertEquals(REQUEST, h.request(false, 200))
    }
}
