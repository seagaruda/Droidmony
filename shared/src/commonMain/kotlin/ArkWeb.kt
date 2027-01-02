package droidmony

/**
 * With what HarmonyOS' web engine draws. It reads etc/web/web_config.xml from each layer of the system except the first when an app opens its first web page: an entry below "initConfig" adds an argument, the same one below "deleteArgsConfig" takes it away.
 * sys_prod comes after the system's own layers and is there in every container. What Droidmony adds stands between two comments, so it can be taken out to the letter.
 */
object ArkWeb {
    const val FILE = "sys_prod/etc/web/web_config.xml"
    private const val BEGIN = "<!--droidmony-->"; private const val END = "<!--/droidmony-->"
    private const val VULKAN = "<enableVulkanConfig><enableVulkan>true</enableVulkan></enableVulkanConfig>"
    /** For firmware without this file. */
    private const val SHELL = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- made by Droidmony -->\n<WEB>\n</WEB>\n"
    private val ours = Regex("$BEGIN[\\s\\S]*?$END"); private val comment = Regex("<!--[\\s\\S]*?-->")

    /** The file for this choice (Settings.WEB) out of the file as it is, "" for none; anything but "vulkan" and "gles" gives the firmware's. A file that is not understood stays as it is. */
    fun config(now: String, choice: String): String {
        val was = ours.replace(now, "").let { if (it == SHELL) "" else it }
        if (choice != "vulkan" && choice != "gles") return was
        val t = was.ifEmpty { SHELL }; val plain = comment.replace(t) { " ".repeat(it.value.length) }
        fun behind(tag: String) = Regex("<$tag\\s*>").find(plain)?.let { it.range.last + 1 }
        fun put(at: Int, x: String) = t.substring(0, at) + BEGIN + x + END + t.substring(at)
        val root = behind("WEB") ?: return was
        if (choice == "vulkan") return behind("initConfig")?.let { put(it, VULKAN) } ?: put(root, "<initConfig>$VULKAN</initConfig>")
        return behind("deleteArgsConfig")?.let { put(it, VULKAN) } ?: put(root, "<deleteArgsConfig>$VULKAN</deleteArgsConfig>")
    }
}
