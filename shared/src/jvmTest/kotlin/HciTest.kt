import droidmony.*
import java.io.ByteArrayInputStream
import java.util.UUID
import kotlin.test.*

/** The made-up Bluetooth chip, asked as HarmonyOS asks it. */
class HciTest {
    private fun hex(s: String) = s.filter { it != ' ' }.chunked(2).map { it.toInt(16).toByte() }.toByteArray()
    private fun ByteArray.hex() = joinToString("") { "%02x".format(it) }
    private val a = "C0:11:22:33:44:55"; private val raw = "5544332211c0"
    private inner class Air : Radio { val did = ArrayList<String>(); var bond = false
        override fun scan(share: Int) { did += "scan $share" } override fun search(on: Boolean) { did += "search $on" } override fun name(address: String) = if (address == a) "Lamp" else null
        override fun bonded(address: String) = bond; override fun advertise(data: ByteArray?, more: ByteArray) { did += "advertise ${data?.hex()}" }
        override fun connect(address: String, type: Int) { did += "connect $address $type" } override fun disconnect(address: String) { did += "disconnect $address" } override fun mtu(address: String, size: Int) { did += "mtu $size" }
        override fun read(address: String, at: Gatt.Place) { did += "read ${at.service}.${at.characteristic}.${at.descriptor}" } override fun write(address: String, at: Gatt.Place, value: ByteArray, answer: Boolean) { did += "write ${at.characteristic} ${value.hex()} $answer" }
        override fun listen(address: String, at: Gatt.Place, how: Int) { did += "listen ${at.characteristic} $how" } override fun pair(address: String, classic: Boolean) { did += if (classic) "pair classic" else "pair" }
        var sound = false; var on = false; override fun sounds(address: String) = sound; override fun plays(address: String) = on; override fun await(address: String) { did += "await" }; override fun ready() { did += "ready" }; override fun loud(volume: Int) { did += "loud $volume" } }
    private val air = Air(); private val sent = ArrayList<String>(); private val hci = Hci(air, "HarmonyOS", "02:00:00:00:00:01") { sent += it.hex() }
    /** Each packet has its own stream here, and a stream's end resets the chip: so all of one go in one. `between` runs when the packets before have been read. */
    private inner class Talk : java.io.InputStream() { val parts = ArrayDeque<Any>(); private var now = ByteArrayInputStream(ByteArray(0))
        override fun read(): Int { while (true) { val b = now.read(); if (b >= 0) return b; when (val n = parts.removeFirstOrNull() ?: return -1) { is ByteArray -> now = ByteArrayInputStream(n); else -> @Suppress("UNCHECKED_CAST") (n as () -> Unit)() } } }
        override fun read(b: ByteArray, off: Int, len: Int): Int { val v = read(); if (v < 0) return -1; b[off] = v.toByte(); return 1 }
        fun say(s: String) = apply { parts += hex(s) }; fun then(f: () -> Unit) = apply { parts += f }; fun go() = hci.run(this) }
    private fun last() = sent.last()
    private fun att(s: String) = "020100" + "%02x00%02x000400".format(s.length / 2 + 4, s.length / 2) + s
    private fun heard(s: String) = "020120" + "%02x00%02x000400".format(s.length / 2 + 4, s.length / 2) + s
    private fun id(n: Int) = UUID.fromString("0000%04x-0000-1000-8000-00805f9b34fb".format(n))
    private val lamp = listOf(Gatt.Service(id(0x1800), listOf(Gatt.Characteristic(id(0x2a00), 2, emptyList()))), Gatt.Service(UUID.fromString("00112233-4455-6677-8899-aabbccddeeff"), listOf(Gatt.Characteristic(id(0xfff1), 0x1a, listOf(id(0x2902))))))

    @Test fun start() { Talk().say("01030c00").then { assertEquals("040e0401030c00", last()) }.say("01091000").then { assertEquals("040e0a01091000010000000002", last()) }.say("01021000").then { assertEquals(2 * (3 + 3 + 1 + 64), last().length) }.say("01420c00").then { assertEquals("040e0501420c0000", last()) }
        .say("0101fc0101").then { assertEquals("040e040101fc01", last()) }.say("0157fd020001").then { assertEquals("040e060157fd000001", last()) }.say("0157fd0401000000").then { assertEquals("040e070157fd00010020", last()) }.say("01350c0101").then { assertEquals(7, sent.size) }.say("01060400").then { assertEquals("040e0401060412", last()) }.go(); assertEquals(8, sent.size) }

    @Test fun around() { val name = "05094c616d70"; val flags = "020106"
        Talk().then { hci.advertised(a, 1, true, hex(flags), -50) }.then { assertTrue(sent.isEmpty()) }.say("010c20020101").then { hci.advertised(a, 1, true, hex(flags + name), -50) }.then { assertEquals("043e1502010001$raw" + "09$flags$name" + "ce", last()); val n = sent.size; hci.advertised(a, 1, true, hex(flags + name), -51); assertEquals(n, sent.size) }
            .say("010b200701120012000000").then { hci.advertised(a, 1, true, hex(flags), -50); assertEquals("043e0c02010401$raw" + "00ce", last()) }.say("010c20020000").say("010b200701200010000000").say("010c20020100").say("010c20020000").go(); assertEquals(listOf("scan 100", "scan 0", "scan 50", "scan 0"), air.did)
        val long = ByteArray(28) { if (it == 0) 27 else 7 }; val (x, y) = Hci.halves(hex(flags) + long + hex(name)); assertEquals(31, x.size); assertEquals(name, y.hex()); assertEquals(0 to 0, Hci.halves(ByteArray(62)).let { it.first.size to it.second.size }) }

    @Test fun classic() { Talk().say("01450c0102").say("01010405338b9e0800").then { assertEquals("040f0400010104", last()); hci.found(a, 0x240404, "Ears", -40) }.then { assertTrue(last().startsWith("042fff01$raw" + "0100040424" + "0000d8" + "050945617273")); assertEquals(2 * (3 + 255), last().length); hci.searched(); assertEquals("04010100", last()); hci.searched() }
        .say("0119040a$raw" + "01000000").then { assertTrue(last().startsWith("0407ff00$raw" + "4c616d70")) }.go(); assertEquals(listOf("search true"), air.did); assertEquals(6, sent.size) }

    /** Headphones: connect, pair through Android, encrypt, ask for services, leave; then again with the key. */
    private fun tell(c: String, s: String) = "020120" + "%02x00%02x00".format(s.length / 2 + 4, s.length / 2) + c + s
    private fun ask(c: String, s: String) = tell(c, s).replaceFirst("020120", "020100")
    @Test fun headphones() { val call = "0105040d${raw}18cc0200000001"
        val t = Talk().say(call).then { assertEquals("04030b000100${raw}0100", last()) }.say("011b04020100").then { assertTrue(last().startsWith("040b0b000100fffe")) }.say("011c0403010001").then { assertEquals("04230d00010001010100000000000000", last()) }
            .say("011104020100").then { assertEquals("041706$raw", last()) }.say("010c0406$raw").then { assertEquals("043106$raw", last()) }.say("012b0409${raw}010003").then { assertEquals(listOf("043209${raw}030003", "04330a${raw}00000000"), sent.takeLast(2)) }
            .say("012c0406$raw").then { assertEquals("pair classic", air.did.last()); air.bond = true; hci.paired(a, true); val l = sent.takeLast(3); assertEquals("04360700$raw", l[0]); assertTrue(l[1].startsWith("041817$raw") && l[1].endsWith("04")); assertEquals("040603000100", l[2]); val n = sent.size; hci.paired(a, true); assertEquals(n, sent.size) }
            .say("01130403010001").then { assertEquals("04080400010001", last()) }.say("010814020100").then { assertEquals("040e0701081400010010", last()) }
            .say(ask("0100", "0a0102000200")).then { assertEquals(tell("0100", "0b010800" + "0200000000000000"), last()) }.say(ask("0100", "020204000100" + "4100")).then { assertEquals(listOf(tell("0100", "030208004000410000000000"), tell("0100", "0401040041000000")), sent.takeLast(2)) }
            .say(ask("0100", "040304004000" + "0000")).then { assertEquals(tell("0100", "05030600410000000000"), last()) }.say(ask("4000", "0600010008" + "3503190100ffff00")).then { assertEquals(tell("4100", "07000100050002350000"), last()) }
            .say(ask("0100", "020404001900" + "4200")).then { assertEquals(tell("0100", "030408000000420002000000"), last()) }.say(ask("0100", "0605040040004100")).then { assertEquals(tell("0100", "0705040040004100"), last()) }
            .say("01060403010013").then { assertEquals("04050400010016", last()) }.say(call).say("011104020200").say("010b0416$raw" + "00".repeat(16)).then { assertEquals("040603000200", last()); air.bond = false }.say("010b0416$raw" + "00".repeat(16)).then { assertEquals("040603060200", last()) }
            .say("012b0409${raw}010003").say("012c0406$raw").then { hci.paired(a, false); assertEquals(listOf("04360705$raw", "040603050200"), sent.takeLast(2)) }.say("012d0406$raw").then { assertEquals("040603050200", last()) }; t.go() }

    /** They play, HarmonyOS connects them; they call when Android has them first. */
    @Test fun music() { val call = "0105040d${raw}18cc0200000001"; air.sound = true; air.bond = true
        Talk().say(call).say(ask("0100", "020104000100" + "4100")).say(ask("4000", "060001000f" + "350319110bffff35050a0000ffff00")).then { val l = last(); assertTrue(l.contains("09000135031911" + "0b")); assertTrue(l.contains("35061900190901" + "03")); assertEquals("00", l.takeLast(2)) }
            .say(ask("4000", "060002000d" + "3503191108" + "ffff" + "3503090001" + "00")).then { assertEquals(tell("4100", "07000200050002350000"), last()) }.say(ask("4000", "060003000d" + "3503190019" + "ffff" + "3503090311" + "00")).then { assertEquals(tell("4100", "070003000d000a35083506" + "0903110900" + "0100"), last()) }
            .say(ask("4000", "060004000f" + "350319110effff35050a0000ffff00")).then { assertTrue(last().contains("350619110e19110f")); assertTrue(last().contains("350319110c")); assertTrue(last().contains("0903110900" + "02")) }
            .say(ask("0100", "020b04001700" + "5000")).then { assertEquals(listOf(tell("0100", "030b08004100500000000000"), tell("0100", "0402040050000000")), sent.takeLast(2)) }.say(ask("4100", "00110e01480000195810000001" + "03")).then { assertEquals(tell("5000", "02110e0c480000195810000003" + "03010d"), last()) }
            .say(ask("4100", "10110e03480000195831000005" + "0d00000000")).then { assertEquals(tell("5000", "12110e0f480000195831000002" + "0d3c"), last()) }.say(ask("4100", "20110e00480000195850000001" + "7f")).then { assertEquals("loud 127", air.did.last()); assertEquals(tell("5000", "22110e09480000195850000001" + "7f"), last()) }.say(ask("0100", "060c04004100" + "5000"))
            .say(ask("0100", "020204001900" + "4200")).then { assertEquals(tell("0100", "030208000000420001000000"), last()); assertEquals("await", air.did.last()); air.on = true; hci.plays(a, 0x240404, true); assertEquals(listOf(tell("0100", "030208004100420000000000"), tell("0100", "0403040042000000")), sent.takeLast(2)) }
            .say(ask("4100", "1001")).then { assertEquals(tell("4200", "12010408"), last()) }.say(ask("4100", "200204")).then { assertEquals(tell("4200", "220201000706" + "00003fff0235"), last()) }.say(ask("4100", "3003040401000706" + "000011150235")).then { assertEquals(tell("4200", "3203"), last()) }.say(ask("4100", "4006" + "04")).say(ask("4100", "5007" + "04")).then { assertEquals(tell("4200", "5207"), last()) }
            .then { air.on = false; hci.plays(a, 0x240404, false); assertEquals("04050400010013", last()); val n = sent.size; hci.plays(a, 0x240404, false); assertEquals(n, sent.size) }
            .then { val n = sent.size; hci.plays(a, 0x240404, true); assertEquals(n, sent.size) }.say("011a0c0103").then { assertEquals("ready", air.did.last()); hci.plays(a, 0x240404, true); assertEquals("04040a${raw}04042401", last()) }.say("01090407${raw}01").then { assertEquals(listOf("04030b000200${raw}0100", "041706$raw"), sent.takeLast(2)) }.say("010b0416$raw" + "00".repeat(16)).then { assertEquals(listOf("04080400020001", tell("0100", "0201040019004000").replace("020120", "020220")), sent.takeLast(2)) }.say("011104020200").say("010b0416$raw" + "00".repeat(16)).then { assertEquals("040603000200", last()) }
            .say("01060403020013").then { val n = sent.size; hci.plays(a, 0x240404, true); assertEquals(n, sent.size); hci.plays(a, 0x240404, false); hci.plays(a, 0x240404, true); assertEquals("04040a${raw}04042401", last()) }.say("01090407${raw}01").say("010c0406$raw").then { assertEquals("04050400030005", last()) }.go() }

    private fun joined() = Talk().say("010d2019" + "60003000" + "00" + "01" + raw + "00" + "1800280000002a0000000000").then { assertEquals(listOf("connect $a 1"), air.did); air.did.clear(); hci.connected(a, lamp); assertEquals("043e13010001000001$raw" + "18000000f40100", last()) }
    @Test fun services() { joined()
        .say(att("020002")).then { assertEquals(listOf("mtu 512"), air.did); hci.sized(a, 100); assertEquals(heard("036400"), last()); assertEquals("0413050101000100", sent[sent.size - 2]) }
        .say(att("100100ffff0028")).then { assertEquals(heard("1106010003000018"), last()) }.say(att("100400ffff0028")).then { assertEquals(heard("11140400ffffffeeddccbbaa99887766554433221100"), last()) }
        .say(att("080400ffff0328")).then { assertEquals(heard("090705001a0600f1ff"), last()) }.say(att("080600ffff0328")).then { assertEquals(heard("010806000a"), last()) }
        .say(att("040600ffff")).then { assertEquals(heard("05010600f1ff07000229"), last()) }.say(att("060100ffff00280018")).then { assertEquals(heard("0701000300"), last()) }
        .say(att("0a0300")).then { assertEquals("read 0.0.-1", air.did.last()); hci.value(a, 0, "Lamp".toByteArray()); assertEquals(heard("0b4c616d70"), last()) }.say(att("0c03000200")).then { assertEquals(heard("0d6d70"), last()) }
        .say(att("0a0600")).then { hci.value(a, 5, ByteArray(0)); assertEquals(heard("010a060005"), last()) }.say(att("0a0900")).then { assertEquals(heard("010a090001"), last()) }
        .say(att("1206000102")).then { assertEquals("write 0 0102 true", air.did.last()); hci.written(a, 0); assertEquals(heard("13"), last()) }.say(att("52060003")).then { assertEquals("write 0 03 false", air.did.last()) }.say(att("12040001")).then { assertEquals(heard("0112040003"), last()) }
        .say(att("1606000000aa")).say(att("1606000100bb")).say(att("1801")).then { assertEquals("write 0 aabb true", air.did.last()); hci.written(a, 0); assertEquals(heard("19"), last()) }
        .then { val n = sent.size; hci.changed(a, Gatt.Place(1, 0), hex("07")); assertEquals(n, sent.size) }.say(att("1207000100")).then { assertEquals("listen 0 1", air.did.last()); hci.written(a, 0); hci.changed(a, Gatt.Place(1, 0), hex("07")); assertEquals(heard("1b060007"), last()) }
        .say("01060403010013").then { assertEquals("0405040001" + "0016", last()); assertEquals("disconnect $a", air.did.last()) }.go() }
    @Test fun pieces() { joined().say(att("020502")).then { hci.sized(a, 517) }.say(att("0a0300")).then { hci.value(a, 0, ByteArray(512) { 1 }); val l = sent.takeLast(3); assertEquals(listOf("020120fb00", "020110fb00", "0201100f00"), l.map { it.take(10) }); assertEquals(517, l.sumOf { it.length / 2 - 5 }) }
        .say("020120040003000400").say("02011003000a0300").then { assertEquals("read 0.0.-1", air.did.last()) }.go() }
    @Test fun nobody() { joined().then { hci.gone(a); assertEquals("04050400010008", last()) }.say("010d2019" + "60003000" + "00" + "01" + raw + "00" + "1800280000002a0000000000").say("010e2000").then { assertEquals("040e04010e2000", sent[sent.size - 2]); assertTrue(last().startsWith("043e130102")); val n = sent.size; hci.gone(a); hci.connected(a, lamp); assertEquals(n, sent.size) }.go() }

    /** The examples of the specification, volume 3 part H, 2.2.3 and 2.2.4. */
    @Test fun sums() { assertEquals("1e1e3fef878988ead2a74dc5bef13b86", Pairing.c1(ByteArray(16), hex("5783D52156AD6F0E6388274EC6702EE0"), hex("07071000000101"), hex("05000800000302"), 1, 0, hex("A1A2A3A4A5A6"), hex("B1B2B3B4B5B6")).hex())
        assertEquals("9a1fe1f0e8b0f49b5b4216ae796da062", Pairing.s1(ByteArray(16), hex("000F0E0D0C0B0A091122334455667788"), hex("010203040506070899AABBCCDDEEFF00")).hex()) }
    /** HarmonyOS' half is played here. */
    @Test fun pairing() { fun smp(s: String): String = "020100" + "%02x00%02x000600".format(s.length / 2 + 4, s.length / 2) + s
        val request = "01030001100003"; val mine = ByteArray(16) { it.toByte() }; lateinit var theirs: ByteArray; lateinit var response: ByteArray
        fun sum(r: ByteArray) = Pairing.c1(ByteArray(16), r.reversedArray(), hex(request).reversedArray(), response.reversedArray(), 0, 1, hex("020000000001"), hex("C01122334455")).reversedArray()
        val t = joined(); t.say(smp(request)).then { assertEquals("pair", air.did.last()); hci.paired(a, true); response = hex(last()).copyOfRange(9, 16); assertEquals("02030001100001", response.hex()); t.say(smp("03" + sum(mine).hex())).then { theirs = hex(last()).copyOfRange(10, 26); t.say(smp("04" + mine.hex())).then { val r = hex(last()).copyOfRange(10, 26); assertContentEquals(theirs, sum(r)); val key = Pairing.s1(ByteArray(16), r.reversedArray(), mine.reversedArray()).reversedArray()
                t.say("0119201c0100" + "00".repeat(10) + key.hex()).then { assertEquals("04080400010001", sent[sent.size - 3]); assertEquals(listOf("06", "07"), sent.takeLast(2).map { it.substring(18, 20) }) }
                    .say("0119201c0100" + "01".repeat(10) + key.hex()).then { assertEquals("043003060100", last()); air.bond = true }.say("0119201c0100" + "01".repeat(10) + key.hex()).then { assertEquals("043003000100", last()) } } } }.go(); assertEquals(1, air.did.count { it == "pair" }) }
}
