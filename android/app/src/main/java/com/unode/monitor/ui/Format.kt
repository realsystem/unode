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

/** "21.7 °C (71.1 °F)", "-" when unknown. */
fun formatTemperature(celsius: Double?): String =
    if (celsius == null) "-" else String.format(java.util.Locale.US, "%.1f °C (%.1f °F)", celsius, celsius * 9 / 5 + 32)

/** "13.25 V": the number with [decimals] places and the unit, "-" when unknown. */
fun formatNumber(value: Double?, unit: String, decimals: Int): String =
    if (value == null) "-" else String.format(java.util.Locale.US, "%.${decimals}f", value) + unit

/** `photo_20261129_093516.jpg` -> "2026-11-29 09:35:16"; any other name is shown as it is; null gives "". */
fun formatPhotoName(name: String?): String {
    if (name == null) return ""
    val m = Regex("""^photo_(\d{4})(\d{2})(\d{2})_(\d{2})(\d{2})(\d{2})\.jpg$""").matchEntire(name) ?: return name
    val g = m.groupValues
    return "${g[1]}-${g[2]}-${g[3]} ${g[4]}:${g[5]}:${g[6]}"
}

/** Uptime in seconds as "45 s", "3 min 5 s", "2 h 10 min", "1 d 4 h". */
fun formatUptime(seconds: Long): String = when {
    seconds < 60 -> "$seconds s"
    seconds < 3600 -> "${seconds / 60} min ${seconds % 60} s"
    seconds < 86_400 -> "${seconds / 3600} h ${(seconds % 3600) / 60} min"
    else -> "${seconds / 86_400} d ${(seconds % 86_400) / 3600} h"
}
