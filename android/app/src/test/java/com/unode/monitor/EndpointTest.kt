package com.unode.monitor

import com.unode.monitor.model.Endpoint
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class EndpointTest {
    @Test
    fun `plain ipv4 uses port 80`() {
        assertEquals(Endpoint("192.168.43.20", 80), Endpoint.parse("192.168.43.20"))
    }

    @Test
    fun `ipv4 with port and surrounding noise`() {
        assertEquals(Endpoint("10.177.215.56", 8080), Endpoint.parse("  http://10.177.215.56:8080/ "))
    }

    @Test
    fun `host names are accepted`() {
        assertEquals(Endpoint("unode-camper-01.local", 80), Endpoint.parse("unode-camper-01.local"))
        assertEquals(Endpoint("unode-gen-01.local", 8080), Endpoint.parse("unode-gen-01.local:8080"))
    }

    @Test
    fun `invalid input is rejected`() {
        assertNull(Endpoint.parse(""))
        assertNull(Endpoint.parse("   "))
        assertNull(Endpoint.parse("300.1.1.1"))
        assertNull(Endpoint.parse("192.168.1"))
        assertNull(Endpoint.parse("192.168.1.5:99999"))
        assertNull(Endpoint.parse("192.168.1.5:abc"))
        assertNull(Endpoint.parse("bad host"))
        assertNull(Endpoint.parse("-bad.local"))
    }

    @Test
    fun `urls`() {
        val e = Endpoint("192.168.43.20", 80)
        assertEquals("http://192.168.43.20:80/status", e.statusUrl)
        assertEquals("http://192.168.43.20:80/", e.webUrl)
    }
}
