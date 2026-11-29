package com.unode.monitor

import com.unode.monitor.model.CamperResult
import com.unode.monitor.model.Endpoint
import com.unode.monitor.model.Login
import com.unode.monitor.network.CamperClient
import com.unode.monitor.network.CamperParser
import com.unode.monitor.network.DigestAuthenticator
import com.unode.monitor.ui.formatNumber
import com.unode.monitor.ui.formatPhotoName
import com.unode.monitor.ui.formatTemperature
import kotlinx.coroutines.runBlocking
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

class CamperTest {
    private lateinit var server: MockWebServer

    @Before fun setUp() { server = MockWebServer().also { it.start() } }
    @After fun tearDown() { server.close() }

    private fun endpoint() = Endpoint(server.hostName, server.port)
    private val login = Login("admin", "secret")

    @Test
    fun `digest answer matches the RFC 2617 example`() {
        val h = DigestAuthenticator.answer(
            user = "Mufasa", password = "Circle Of Life", method = "GET", uri = "/dir/index.html",
            realm = "testrealm@host.com", nonce = "dcd98b7102dd2f0e8b11d0f600bfb0c093",
            opaque = "5ccc069c403ebaf9f0171e9517f40e41", qop = "auth", cnonce = "0a4f113b",
        )
        assertTrue(h, h.contains("response=\"6629fae49393a05397450978507c4ef1\""))
        assertTrue(h, h.contains("qop=auth, nc=00000001, cnonce=\"0a4f113b\""))
    }

    @Test
    fun `parses the camper json with stats`() {
        val d = CamperParser.parse(
            """{"temp_c":21.7,"humidity_pct":48,"photo":"photo_20261129_093516.jpg","photo_busy":false,"sd":"ok",
               "stats":{"date":"2026-11-29","time":"23:55","battery_v":13.1,"soc_pct":null,"generation_wh":520,
               "consumption_wh":310,"charge_ah":18,"cabin_c":21.8,"cabin_humidity_pct":47,"wifi_dbm":-70}}""",
        )
        assertNotNull(d)
        d!!
        assertEquals(21.7, d.tempC!!, 0.001)
        assertEquals("photo_20261129_093516.jpg", d.photo)
        assertEquals(13.1, d.stats!!.batteryV!!, 0.001)
        assertNull(d.stats!!.socPct)
        assertEquals("23:55", d.stats!!.time)
    }

    @Test
    fun `parses a json without photo or stats, rejects other json`() {
        val d = CamperParser.parse("""{"temp_c":null,"humidity_pct":null,"photo":null,"photo_busy":true,"sd":"ok"}""")!!
        assertNull(d.tempC)
        assertNull(d.photo)
        assertTrue(d.photoBusy)
        assertNull(d.stats)
        assertNull(CamperParser.parse("""{"device":"x"}"""))
        assertNull(CamperParser.parse("<html>"))
    }

    @Test
    fun `answers the digest challenge and reads the data`() = runBlocking {
        server.enqueue(
            MockResponse.Builder().code(401)
                .addHeader("WWW-Authenticate", """Digest realm="Login Required", qop="auth", nonce="abc123", opaque="op"""")
                .body("Unauthorized").build(),
        )
        server.enqueue(
            MockResponse.Builder().code(200).body("""{"temp_c":20.0,"humidity_pct":50,"photo":null,"photo_busy":false}""").build(),
        )
        val r = CamperClient().data(endpoint(), login)
        assertTrue("was $r", r is CamperResult.Ok)
        server.takeRequest() // the first request, without credentials
        val second = server.takeRequest()
        val auth = second.headers["Authorization"]
        assertNotNull(auth)
        assertTrue(auth!!, auth.startsWith("Digest username=\"admin\""))
        assertTrue(auth, !auth.contains("secret"))
    }

    @Test
    fun `wrong password is reported and not retried forever`() = runBlocking {
        repeat(2) {
            server.enqueue(
                MockResponse.Builder().code(401)
                    .addHeader("WWW-Authenticate", """Digest realm="Login Required", qop="auth", nonce="n$it"""").build(),
            )
        }
        val r = CamperClient().data(endpoint(), login)
        assertTrue("was $r", r is CamperResult.Failed && r.needsLogin)
        assertEquals(2, server.requestCount)
    }

    @Test
    fun `take photo posts with a body`() = runBlocking {
        server.enqueue(MockResponse.Builder().code(202).body("""{"ok":true}""").build())
        assertTrue(CamperClient().takePhoto(endpoint(), login) is CamperResult.Ok)
        val req = server.takeRequest()
        assertEquals("POST", req.method)
        assertEquals("/camper/photo", req.url.encodedPath)
    }

    @Test
    fun `no login means no request`() = runBlocking {
        val r = CamperClient().data(endpoint(), Login())
        assertTrue(r is CamperResult.Failed && r.needsLogin)
        assertEquals(0, server.requestCount)
    }

    @Test
    fun `formats`() {
        assertEquals("21.7 °C (71.1 °F)", formatTemperature(21.7))
        assertEquals("-", formatTemperature(null))
        assertEquals("13.10 V", formatNumber(13.1, " V", 2))
        assertEquals("-", formatNumber(null, " V", 2))
        assertEquals("2026-11-29 09:35:16", formatPhotoName("photo_20261129_093516.jpg"))
        assertEquals("photo_up12.jpg", formatPhotoName("photo_up12.jpg"))
        assertEquals("", formatPhotoName(null))
    }
}
