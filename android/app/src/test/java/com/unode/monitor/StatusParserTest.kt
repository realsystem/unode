package com.unode.monitor

import com.unode.monitor.network.StatusParser
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

class StatusParserTest {
    @Test
    fun `valid online response`() {
        val s = StatusParser.parse("""{"device":"unode-camper-01","status":"online","uptime":12345}""")
        assertNotNull(s)
        assertEquals("unode-camper-01", s!!.device)
        assertEquals(12345L, s.uptimeSeconds)
    }

    @Test
    fun `status is case insensitive and extra fields are ignored`() {
        val s = StatusParser.parse("""{"status":"ONLINE","rssi":-60}""")
        assertNotNull(s)
        assertNull(s!!.device)
        assertNull(s.uptimeSeconds)
    }

    @Test
    fun `not online is rejected`() {
        assertNull(StatusParser.parse("""{"device":"unode-camper-01","status":"error","uptime":1}"""))
        assertNull(StatusParser.parse("""{"device":"unode-camper-01"}"""))
    }

    @Test
    fun `malformed bodies are rejected without throwing`() {
        assertNull(StatusParser.parse(""))
        assertNull(StatusParser.parse("<html>online</html>"))
        assertNull(StatusParser.parse("""{"status":"online""")) // truncated
        assertNull(StatusParser.parse("[1,2,3]"))
    }

    @Test
    fun `bad uptime is ignored but the device is still online`() {
        val s = StatusParser.parse("""{"status":"online","uptime":-5}""")
        assertNotNull(s)
        assertNull(s!!.uptimeSeconds)
        assertNull(StatusParser.parse("""{"status":"online","uptime":null}""")!!.uptimeSeconds)
    }
}
