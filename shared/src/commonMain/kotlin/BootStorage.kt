package droidmony

/** HarmonyOS rounds a volume above 1024 GB up to 2 TB unless it can read the boot device's sector count. */
object BootStorage {
    private const val GB = 1_000_000_000L
    private const val TB = 1024 * GB
    private const val TiB = 1L shl 40

    // Only query Android for a filesystem that just crossed the boundary. Leave other sizes alone.
    fun candidate(data: Long) = data in (TB + 1)..TiB

    /** Both the volume and Android's retail size must fit the 1 TB tier. Never advertise less than is free. */
    fun sectors(data: Long, free: Long, retail: Long): Long =
        if (candidate(data) && free in 0..TB && retail in (1000 * GB)..TiB) TB / 512 else 0
}
