import droidmony.Chip
import java.io.File
import java.io.IOException
import java.nio.file.Files
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import kotlin.test.*

class ChipTest {
    @Test fun copyForData() {
        val d = Files.createTempDirectory("chip-copy-").toFile()
        try {
            val root = File(d, "source/root").apply { mkdirs() }
            val chip = File(root, "dev/msh_tee")
            fun target(name: String) = File(d, "$name/root").apply { mkdirs() }
            for (missing in listOf("dev", "chip")) {
                if (missing == "chip") chip.parentFile.mkdirs()
                val to = target(missing)
                Chip.copyForData(root, to) { _, _ -> fail("no source chip") }
                assertEquals(32L, File(to, "dev/msh_tee/huks/root").length())
                assertFalse(chip.exists())
            }
            chip.mkdirs(); File(chip, "marker").writeText("original")
            val to = target("copy")
            Chip.copyForData(root, to) { source, dev ->
                assertEquals(chip, source); assertEquals(File(to, "dev"), dev)
                assertTrue(source.copyRecursively(File(dev, source.name)))
            }
            assertEquals("original", File(to, "dev/msh_tee/marker").readText())
            val failed = target("failed")
            assertFailsWith<IOException> { Chip.copyForData(root, failed) { _, _ -> throw IOException("copy error") } }
            assertFalse(File(failed, "dev/msh_tee").exists())
            assertFailsWith<IOException> { Chip.copyForData(root, target("missing-copy")) { _, _ -> } }
            assertFailsWith<IOException> { Chip.copyForData(root, target("empty-copy")) { src, dev -> File(dev, src.name).mkdir() } }
            assertEquals("original", File(chip, "marker").readText())
        } finally { d.deleteRecursively() }
    }

    @Test fun rejectInvalidCopySource() {
        val d = Files.createTempDirectory("chip-invalid-").toFile()
        try {
            val root = File(d, "root"); val to = File(d, "target").apply { mkdirs() }
            fun reject() {
                assertFailsWith<IOException> { Chip.copyForData(root, to) { _, _ -> fail("invalid source copied") } }
                assertTrue(to.list()!!.isEmpty())
            }
            reject() // missing root
            val outside = File(d, "outside").apply { mkdirs() }
            File(outside, "marker").writeText("untouched")
            for (node in listOf(root, File(root, "dev"), File(root, "dev/msh_tee"))) {
                node.writeText("file"); reject(); assertTrue(node.delete())
                for (link in listOf(outside, File(d, "missing"))) {
                    Files.createSymbolicLink(node.toPath(), link.toPath())
                    try { reject() } finally { Files.delete(node.toPath()) }
                }
                assertTrue(node.mkdir())
            }
            reject() // empty chip
            val chip = File(root, "dev/msh_tee")
            File(chip, "marker").writeText("original")
            if (Files.getFileStore(chip.toPath()).supportsFileAttributeView("posix")) for (node in listOf(File(root, "dev"), chip)) {
                val permissions = Files.getPosixFilePermissions(node.toPath())
                Files.setPosixFilePermissions(node.toPath(), emptySet())
                try { if (!node.canRead()) reject() } finally { Files.setPosixFilePermissions(node.toPath(), permissions) }
            }
            assertEquals("untouched", File(outside, "marker").readText())
            assertEquals("original", File(chip, "marker").readText())
        } finally { d.deleteRecursively() }
    }

    /** The chains hold, checked by Java and by OpenSSL, which also reads the keys as the chip's software does. */
    @Test fun secrets() {
        val d = File(System.getProperty("java.io.tmpdir"), "chip-test-" + System.nanoTime()); val f = File(d, "tee")
        try {
            Chip.provision(f); assertFailsWith<IllegalStateException> { Chip.provision(f) }
            val sym = File(d, "dangling"); Files.createSymbolicLink(sym.toPath(), File(d, "nope").toPath()); assertFailsWith<IllegalStateException> { Chip.provision(sym) }
            assertEquals(listOf("dangling", "tee"), d.list()!!.sorted())
            fun c(n: String) = File(f, "huks/$n.der").inputStream().use { CertificateFactory.getInstance("X.509").generateCertificate(it) as X509Certificate }
            for ((a, b) in listOf("device" to "ca", "ca" to "root", "root" to "root", "anon_dev" to "anon_ca", "anon_ca" to "anon_root", "anon_root" to "anon_root")) { c(a).verify(c(b).publicKey); assertEquals(c(b).subjectX500Principal, c(a).issuerX500Principal); assertTrue(c(a).subjectX500Principal.name.contains("not a Huawei device")); assertTrue(c(a).basicConstraints >= 0) }
            fun sh(s: String): Pair<Int, String> { val p = ProcessBuilder("/bin/sh", "-c", s).directory(File(f, "huks")).redirectErrorStream(true).start(); val t = p.inputStream.bufferedReader().readText(); return p.waitFor() to t }
            val r = sh("set -e; O=/usr/bin/openssl; for k in root ca device anon_root anon_ca anon_dev; do \$O x509 -inform DER -in \$k.der -out \$k.pem; done; \$O verify -CAfile root.pem -untrusted ca.pem device.pem; \$O verify -CAfile anon_root.pem -untrusted anon_ca.pem anon_dev.pem; [ \"\$(\$O rsa -inform DER -in device.key -pubout)\" = \"\$(\$O x509 -in device.pem -noout -pubkey)\" ]; for k in anon_ca anon_dev; do [ \"\$(\$O ec -inform DER -in \$k.key -pubout)\" = \"\$(\$O x509 -in \$k.pem -noout -pubkey)\" ]; done; rm *.pem")
            assertEquals(0, r.first, r.second); assertEquals(64, File(f, "huks/token").length()); assertContentEquals(File(f, "huks/token").readBytes(), File(f, "user_auth/token").readBytes()); assertEquals(11, File(f, "huks").list()!!.size)
        } finally { d.deleteRecursively() }
    }
}
