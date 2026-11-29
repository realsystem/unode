package com.unode.monitor.network

import java.security.MessageDigest
import java.security.SecureRandom
import okhttp3.Authenticator
import okhttp3.Request
import okhttp3.Response
import okhttp3.Route

/**
 * HTTP Digest authentication (RFC 2617, MD5, qop=auth): what the ESPHome web_server asks for.
 * It answers a 401 once; if the answer is refused too (wrong password) it gives up, so there is no retry loop.
 * The password is only used to compute the answer; it never travels over the network.
 */
class DigestAuthenticator(
    private val user: String,
    private val password: String,
    private val random: () -> String = ::randomCnonce,
) : Authenticator {

    override fun authenticate(route: Route?, response: Response): Request? {
        if (response.request.header("Authorization") != null) return null // already tried
        val challenge = response.headers("WWW-Authenticate").firstOrNull { it.startsWith("Digest ", ignoreCase = true) }
            ?: return null
        val params = parseChallenge(challenge)
        val realm = params["realm"] ?: return null
        val nonce = params["nonce"] ?: return null
        val url = response.request.url
        val uri = url.encodedPath + (url.encodedQuery?.let { "?$it" } ?: "")
        val header = answer(
            user = user, password = password, method = response.request.method, uri = uri,
            realm = realm, nonce = nonce, opaque = params["opaque"], qop = params["qop"], cnonce = random(),
        )
        return response.request.newBuilder().header("Authorization", header).build()
    }

    companion object {
        /** Builds the `Authorization` header value. Pure, so it is unit-tested against the RFC 2617 example. */
        fun answer(
            user: String, password: String, method: String, uri: String, realm: String, nonce: String,
            opaque: String?, qop: String?, cnonce: String, nc: String = "00000001",
        ): String {
            val ha1 = md5("$user:$realm:$password")
            val ha2 = md5("$method:$uri")
            val useQop = qop != null && qop.split(',').map { it.trim() }.contains("auth")
            val response = if (useQop) md5("$ha1:$nonce:$nc:$cnonce:auth:$ha2") else md5("$ha1:$nonce:$ha2")
            return buildString {
                append("Digest username=\"").append(escape(user)).append("\", realm=\"").append(escape(realm))
                append("\", nonce=\"").append(nonce).append("\", uri=\"").append(uri).append("\", response=\"").append(response).append('"')
                if (useQop) append(", qop=auth, nc=").append(nc).append(", cnonce=\"").append(cnonce).append('"')
                if (opaque != null) append(", opaque=\"").append(opaque).append('"')
            }
        }

        fun parseChallenge(header: String): Map<String, String> {
            val out = HashMap<String, String>()
            val re = Regex("""(\w+)=(?:"([^"]*)"|([^\s,]+))""")
            for (m in re.findAll(header.substringAfter(' '))) {
                out[m.groupValues[1].lowercase()] = m.groupValues[2].ifEmpty { m.groupValues[3] }
            }
            return out
        }

        private fun escape(s: String) = s.replace("\\", "\\\\").replace("\"", "\\\"")

        internal fun md5(s: String): String =
            MessageDigest.getInstance("MD5").digest(s.toByteArray(Charsets.UTF_8)).joinToString("") { "%02x".format(it) }

        private fun randomCnonce(): String {
            val b = ByteArray(8)
            SecureRandom().nextBytes(b)
            return b.joinToString("") { "%02x".format(it) }
        }
    }
}
