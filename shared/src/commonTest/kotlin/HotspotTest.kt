package droidmony

import kotlin.test.*
import droidmony.Hotspot.Action.*
import droidmony.Hotspot.Lease

class HotspotTest {
    private val first = "da:10:20:30:40:50"
    private val second = "60:af:43:00:00:02"
    private fun row(mac: String, name: String = "unknown", ip: String = "unknown") = "$mac $ip 0 0 0 0 0 0 $name\n"

    private fun Hotspot.Clients.hostnames(values: Map<String, String>) = leases(values.mapValues { Lease(it.value) })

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
            val saved = Settings(original.conf.toString())
            assertTrue(Hotspot.requested(saved, 36))
            assertFalse(Hotspot.requested(saved, 35))
            val shared = Fleet.beside(original, "Second")
            assertFalse(Hotspot.requested(shared, 37))
            assertFalse(shared.has(Settings.HOTSPOT))
            shared[Settings.HOTSPOT] = "1"
            original.conf[Settings.HOTSPOT] = "0"
            assertTrue(Hotspot.requested(shared, 37))
            assertFalse(Hotspot.requested(original.conf, 37))
            assertFalse(Hotspot.requested(Fleet.beside(Device("second", shared), "Third"), 37))
        }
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
