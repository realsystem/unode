package com.unode.monitor.model

/** Where the UNODE node web server is. The IP is never hard-coded: it comes from discovery or from the user. */
data class Endpoint(val host: String, val port: Int = DEFAULT_PORT) {
    val baseUrl: String get() = "http://${hostForUrl()}:$port"
    val statusUrl: String get() = "$baseUrl/status"
    /** The page the "Open UNODE webpage" button opens. */
    val webUrl: String get() = "$baseUrl/"
    val display: String get() = host

    private fun hostForUrl(): String = if (host.contains(':') && !host.startsWith("[")) "[$host]" else host

    companion object {
        const val DEFAULT_PORT = 80

        private val ipv4 = Regex("""^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$""")
        private val hostname = Regex("""^[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?(\.[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?)*$""")

        /**
         * Parses what the user typed: `192.168.43.20`, `192.168.43.20:8080` or a host name such as `unode-camper-01.local`.
         * Returns null for anything else (empty text, bad octets, bad port).
         */
        fun parse(text: String): Endpoint? {
            val t = text.trim().removePrefix("http://").trimEnd('/')
            if (t.isEmpty()) return null
            val colon = t.lastIndexOf(':')
            val host: String
            val port: Int
            if (colon >= 0) {
                host = t.substring(0, colon)
                port = t.substring(colon + 1).toIntOrNull() ?: return null
                if (port !in 1..65535) return null
            } else {
                host = t
                port = DEFAULT_PORT
            }
            val m = ipv4.matchEntire(host)
            // Digits and dots only means "an IP address": it must then be a valid one ("192.168.1" is not a host name).
            val digitsAndDots = host.all { it.isDigit() || it == '.' }
            val valid = when {
                m != null -> m.groupValues.drop(1).all { it.toInt() in 0..255 }
                digitsAndDots -> false
                else -> hostname.matches(host)
            }
            return if (valid) Endpoint(host, port) else null
        }
    }
}
