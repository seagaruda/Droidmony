package droidmony

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class BootStorageTest {
    private val gb = 1_000_000_000L
    private val tb = 1024 * gb
    private val tib = 1L shl 40
    private val xiaomi = 254_794_736L * 4096

    @Test fun sharedXiaomiVolume() {
        val free = 59_019_258L * 4096
        assertEquals(1_043_639_238_656L, xiaomi)
        for (host in listOf(1000 * gb, tb, 1_073_741_824_000L, tib)) {
            val sectors = BootStorage.sectors(xiaomi, free, host)
            assertEquals(2_000_000_000L, sectors)
            assertEquals(tb, sectors * 512)
        }
    }

    @Test fun onlyAboveTheRoundingBoundary() {
        for (n in listOf(-1L, 0L, 59_936_789L * 4096, 512 * gb, tb, tib + 1, 2 * tb, Long.MAX_VALUE)) {
            assertFalse(BootStorage.candidate(n))
            assertEquals(0L, BootStorage.sectors(n, 0, tb))
        }
        assertTrue(BootStorage.candidate(tb + 1))
        assertTrue(BootStorage.candidate(tib))
        assertEquals(tb / 512, BootStorage.sectors(tb + 4096, tb, tb))
    }

    @Test fun unknownOrConflictingSizes() {
        for (host in listOf(-1L, 0L, 512 * gb, 1000 * gb - 1, tib + 1, 2 * tb, Long.MAX_VALUE))
            assertEquals(0L, BootStorage.sectors(xiaomi, 0, host))
        assertEquals(0L, BootStorage.sectors(xiaomi, -1, tb))
        assertEquals(0L, BootStorage.sectors(xiaomi, tb + 1, tb))
    }
}
