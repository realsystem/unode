package com.unode.monitor

import com.unode.monitor.model.CheckResult
import com.unode.monitor.model.Endpoint
import com.unode.monitor.network.UnodeClient
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.runBlocking
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import okhttp3.OkHttpClient
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

/** Runs the real client against a fake UNODE node (a local web server) to check every failure mode of the health check. */
class UnodeClientTest {
    private lateinit var server: MockWebServer
    private val client = UnodeClient()

    @Before
    fun setUp() {
        server = MockWebServer()
        server.start()
    }

    @After
    fun tearDown() {
        server.close()
    }

    private fun endpoint() = Endpoint(server.hostName, server.port)

    private fun reply(body: String, code: Int = 200) =
        MockResponse.Builder().code(code).addHeader("Content-Type", "application/json").body(body).build()

    @Test
    fun `online device is connected and timed`() = runBlocking {
        server.enqueue(reply("""{"device":"unode-camper-01","status":"online","uptime":12345}"""))
        val r = client.check(endpoint())
        assertTrue("was $r", r is CheckResult.Online)
        r as CheckResult.Online
        assertEquals("unode-camper-01", r.status.device)
        assertEquals(12345L, r.status.uptimeSeconds)
        assertTrue(r.responseMs in 0..1500)
        assertEquals("/status", server.takeRequest().url.encodedPath)
    }

    @Test
    fun `http error is a failure`() = runBlocking {
        server.enqueue(reply("{}", code = 500))
        assertEquals(CheckResult.Failed("HTTP 500"), client.check(endpoint()))
    }

    @Test
    fun `status not online is a failure`() = runBlocking {
        server.enqueue(reply("""{"device":"unode-camper-01","status":"booting"}"""))
        assertTrue(client.check(endpoint()) is CheckResult.Failed)
    }

    @Test
    fun `html or malformed body is a failure and does not crash`() = runBlocking {
        server.enqueue(reply("<html><body>online</body></html>"))
        server.enqueue(reply("""{"status":"online"""))
        assertTrue(client.check(endpoint()) is CheckResult.Failed)
        assertTrue(client.check(endpoint()) is CheckResult.Failed)
    }

    @Test
    fun `slow device times out at about two seconds`() = runBlocking {
        server.enqueue(
            MockResponse.Builder().code(200).body("""{"status":"online"}""")
                .headersDelay(4, TimeUnit.SECONDS).build(),
        )
        val t0 = System.nanoTime()
        val r = client.check(endpoint())
        val seconds = (System.nanoTime() - t0) / 1e9
        assertEquals(CheckResult.Failed("Timeout"), r)
        assertTrue("took $seconds s", seconds in 1.5..3.5)
    }

    @Test
    fun `nothing listening is a failure`() = runBlocking {
        val port = server.port
        server.close()
        val r = client.check(Endpoint("127.0.0.1", port))
        assertTrue("was $r", r is CheckResult.Failed)
    }

    @Test
    fun `default client uses the two second timeouts`() {
        val http: OkHttpClient = UnodeClient.defaultClient()
        assertEquals(2000, http.connectTimeoutMillis)
        assertEquals(2000, http.readTimeoutMillis)
    }
}
