package com.unode.monitor

import com.unode.monitor.ui.formatAgo
import com.unode.monitor.ui.formatUptime
import org.junit.Assert.assertEquals
import org.junit.Test

class FormatTest {
    @Test
    fun ago() {
        assertEquals("just now", formatAgo(500))
        assertEquals("just now", formatAgo(-3000))
        assertEquals("12 s ago", formatAgo(12_000))
        assertEquals("3 min ago", formatAgo(185_000))
        assertEquals("1 h 3 min ago", formatAgo(3_780_000))
    }

    @Test
    fun uptime() {
        assertEquals("45 s", formatUptime(45))
        assertEquals("3 min 5 s", formatUptime(185))
        assertEquals("3 h 25 min", formatUptime(12_345))
        assertEquals("1 d 3 h", formatUptime(100_000)) // 27 h 46 min
    }
}
