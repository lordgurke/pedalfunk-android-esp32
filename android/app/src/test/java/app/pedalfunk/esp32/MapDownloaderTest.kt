// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import com.sun.net.httpserver.HttpExchange
import com.sun.net.httpserver.HttpServer
import app.pedalfunk.esp32.map.DownloadCancelledException
import app.pedalfunk.esp32.map.MapDownloader
import app.pedalfunk.esp32.map.MapRegion
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.IOException
import java.net.InetSocketAddress
import java.security.MessageDigest
import java.util.Random

/**
 * Download gegen einen lokalen HTTP-Server, der sich wie die Bucket-Website verhält (Range-Anfragen)
 */
class MapDownloaderTest {
    @get:Rule
    val folder = TemporaryFolder()

    private lateinit var server: HttpServer
    private lateinit var downloader: MapDownloader
    private val content = ByteArray(300_000).also { Random(7).nextBytes(it) }
    private val requestedRanges = mutableListOf<String?>()
    // Was der Server unter dem Namen der Region ausliefert
    private var served = content
    private var supportsRange = true

    private val region = MapRegion(
        id = "DE-NW", name = "Nordrhein-Westfalen", country = "DE",
        file = "DE-NW-${sha256(content).take(16)}.cbrm", size = content.size.toLong(), sha256 = sha256(content),
        serial = 1, osmTimestamp = "2026-10-09T20:21:04Z",
    )

    private fun sha256(bytes: ByteArray) = MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }

    @Before
    fun startServer() {
        server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/v2/${region.file}") { exchange -> serve(exchange, served) }
        server.createContext("/v2/index.json") { exchange -> serve(exchange, "der Index".toByteArray()) }
        server.createContext("/v2/redirect.cbrm") { exchange ->
            exchange.responseHeaders.add("Location", "http://127.0.0.1:${server.address.port}/v2/${region.file}")
            exchange.sendResponseHeaders(302, -1)
            exchange.close()
        }
        server.start()
        downloader = MapDownloader("http://127.0.0.1:${server.address.port}", allowHttp = true)
    }

    @After
    fun stopServer() = server.stop(0)

    private fun serve(exchange: HttpExchange, body: ByteArray) {
        val range = exchange.requestHeaders.getFirst("Range")
        requestedRanges.add(range)
        val start = range?.removePrefix("bytes=")?.removeSuffix("-")?.toIntOrNull()
        if (start != null && supportsRange && start < body.size) {
            exchange.responseHeaders.add("Content-Range", "bytes $start-${body.size - 1}/${body.size}")
            exchange.sendResponseHeaders(206, (body.size - start).toLong())
            exchange.responseBody.use { it.write(body, start, body.size - start) }
        } else {
            exchange.sendResponseHeaders(200, body.size.toLong())
            exchange.responseBody.use { it.write(body) }
        }
    }

    private fun target(): File = File(folder.root, region.file + ".part")

    @Test
    fun downloadsAndVerifiesARegion() {
        val progress = mutableListOf<Long>()
        downloader.fetchRegion(region, target(), progress = progress::add)
        assertArrayEquals(content, target().readBytes())
        assertEquals(content.size.toLong(), progress.last())
        assertEquals(listOf<String?>(null), requestedRanges)
    }

    @Test
    fun resumesAnInterruptedDownload() {
        target().writeBytes(content.copyOf(100_000))
        val progress = mutableListOf<Long>()
        downloader.fetchRegion(region, target(), progress = progress::add)
        assertArrayEquals(content, target().readBytes())
        assertEquals(listOf<String?>("bytes=100000-"), requestedRanges)
        // Der Fortschritt beginnt beim schon Vorhandenen
        assertEquals(100_000L, progress.first())
    }

    @Test
    fun startsOverWhenTheServerIgnoresTheRange() {
        supportsRange = false
        target().writeBytes(content.copyOf(100_000))
        downloader.fetchRegion(region, target())
        assertArrayEquals(content, target().readBytes())
    }

    @Test
    fun completeFileIsOnlyVerified() {
        target().writeBytes(content)
        downloader.fetchRegion(region, target())
        assertTrue(requestedRanges.isEmpty())
        assertArrayEquals(content, target().readBytes())
    }

    @Test
    fun rejectsContentThatDoesNotMatchTheIndex() {
        // Gleiche Größe, anderer Inhalt: Der Server liefert nicht, was der Index verspricht
        served = content.copyOf().also { it[1234] = (it[1234] + 1).toByte() }
        assertThrows(IOException::class.java) { downloader.fetchRegion(region, target()) }
        assertFalse(target().exists())

        // Ein falscher Anfang auf der Platte fällt nach dem Fortsetzen ebenfalls auf und wird verworfen
        served = content
        target().writeBytes(ByteArray(100_000))
        assertThrows(IOException::class.java) { downloader.fetchRegion(region, target()) }
        assertFalse(target().exists())
        // Der nächste Versuch beginnt von vorn und gelingt
        downloader.fetchRegion(region, target())
        assertArrayEquals(content, target().readBytes())
    }

    @Test
    fun rejectsMoreDataThanAnnouncedAndOversizedLeftovers() {
        served = content + ByteArray(10)
        assertThrows(IOException::class.java) { downloader.fetchRegion(region, target()) }

        // Liegt mehr auf der Platte als die Region groß ist, wird neu geladen
        served = content
        target().writeBytes(ByteArray(content.size + 5))
        downloader.fetchRegion(region, target())
        assertArrayEquals(content, target().readBytes())
    }

    @Test
    fun cancellingKeepsThePartialFileForResuming() {
        var calls = 0
        assertThrows(DownloadCancelledException::class.java) {
            downloader.fetchRegion(region, target(), cancelled = { ++calls > 2 })
        }
        assertTrue(target().isFile)
        assertTrue(target().length() < content.size)
        downloader.fetchRegion(region, target())
        assertArrayEquals(content, target().readBytes())
    }

    @Test
    fun reportsMissingFilesAndDoesNotFollowRedirects() {
        val missing = region.copy(file = "DE-NW-0000000000000000.cbrm")
        assertThrows(IOException::class.java) { downloader.fetchRegion(missing, File(folder.root, "missing.part")) }
        assertThrows(IOException::class.java) { downloader.fetchRegion(region.copy(file = "redirect.cbrm"), File(folder.root, "redirect.part")) }
        assertFalse(File(folder.root, "redirect.part").exists())
    }

    @Test
    fun fetchesTheIndexAndInsistsOnHttps() {
        assertEquals("der Index", String(downloader.fetchIndex()))
        assertThrows(IllegalArgumentException::class.java) { MapDownloader("http://mapdownload.example") }
        assertThrows(IllegalArgumentException::class.java) { MapDownloader("ftp://mapdownload.example", allowHttp = true) }
        MapDownloader("https://mapdownload.example")
    }
}
