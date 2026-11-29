package com.unode.monitor.ui

/** "5 s ago", "2 min ago", "1 h 3 min ago". Pure, unit-tested. */
fun formatAgo(millis: Long): String {
    val s = (millis / 1000).coerceAtLeast(0)
    return when {
        s < 2 -> "just now"
        s < 60 -> "$s s ago"
        s < 3600 -> "${s / 60} min ago"
        else -> "${s / 3600} h ${(s % 3600) / 60} min ago"
    }
}

/** Uptime in seconds as "45 s", "3 min 5 s", "2 h 10 min", "1 d 4 h". */
fun formatUptime(seconds: Long): String = when {
    seconds < 60 -> "$seconds s"
    seconds < 3600 -> "${seconds / 60} min ${seconds % 60} s"
    seconds < 86_400 -> "${seconds / 3600} h ${(seconds % 3600) / 60} min"
    else -> "${seconds / 86_400} d ${(seconds % 86_400) / 3600} h"
}
