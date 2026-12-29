package dev.display.probe

import java.io.ByteArrayInputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.EOFException
import java.net.Socket
import java.net.SocketTimeoutException
import java.security.MessageDigest
import java.security.PrivateKey
import java.security.Principal
import java.security.cert.CertificateException
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import java.util.concurrent.TimeUnit
import javax.net.ssl.KeyManager
import javax.net.ssl.SSLContext
import javax.net.ssl.SSLSocket
import javax.net.ssl.X509KeyManager
import javax.net.ssl.X509TrustManager

internal const val PAIRING_PORT = 47993
internal const val PAIRING_SECONDS = 45L
private const val PAIR_MAGIC = 0x53445031
private const val PAIR_FINISH = 0x53445046
private const val APPROVE = 65

internal data class PairingIdentity(val certificate: X509Certificate, val key: PrivateKey)

internal fun pairingFingerprint(der: ByteArray): String =
    MessageDigest.getInstance("SHA-256").digest(der).joinToString(":") { "%02X".format(it) }

internal fun pairingCertificate(der: ByteArray): X509Certificate =
    (CertificateFactory.getInstance("X.509")
        .generateCertificate(ByteArrayInputStream(der)) as X509Certificate).also {
        require(it.encoded.contentEquals(der)) { "Invalid pairing certificate encoding" }
        it.checkValidity()
    }

private class PairingKeyManager(private val identity: PairingIdentity) : X509KeyManager {
    override fun getClientAliases(type: String?, issuers: Array<out Principal>?) = null
    override fun chooseClientAlias(types: Array<out String>?, issuers: Array<out Principal>?, socket: Socket?) = null
    override fun getServerAliases(type: String?, issuers: Array<out Principal>?): Array<String>? =
        if (type == identity.key.algorithm) arrayOf("tablet") else null
    override fun chooseServerAlias(type: String?, issuers: Array<out Principal>?, socket: Socket?) =
        getServerAliases(type, issuers)?.firstOrNull()
    override fun getCertificateChain(alias: String?) = if (alias == "tablet") arrayOf(identity.certificate) else null
    override fun getPrivateKey(alias: String?) = if (alias == "tablet") identity.key else null
}

internal fun pairingContext(identity: PairingIdentity, client: X509Certificate): SSLContext {
    val trust = object : X509TrustManager {
        override fun getAcceptedIssuers() = arrayOf(client)
        override fun checkServerTrusted(chain: Array<out X509Certificate>?, authType: String?) {
            throw CertificateException("Expected a TLS client")
        }
        override fun checkClientTrusted(chain: Array<out X509Certificate>?, authType: String?) {
            val leaf = chain?.firstOrNull()
            if (leaf != client) throw CertificateException("Linux certificate changed during pairing")
            client.checkValidity()
        }
    }
    return SSLContext.getInstance("TLSv1.3").apply {
        init(arrayOf<KeyManager>(PairingKeyManager(identity)), arrayOf(trust), null)
    }
}

internal fun pairUsb(
    socket: Socket,
    identity: PairingIdentity,
    deadline: Long,
    verify: () -> Unit,
    approved: () -> Boolean,
    show: (linux: String, tablet: String) -> Unit,
    save: (ByteArray) -> Unit
) {
    fun checkDeadline(limit: Long): Int {
        verify()
        val left = limit - System.nanoTime()
        if (left <= 0) throw SocketTimeoutException("Pairing expired")
        return ((left + 999_999) / 1_000_000).toInt()
    }

    val exchangeDeadline = minOf(deadline, System.nanoTime() + TimeUnit.SECONDS.toNanos(3))
    val input = DataInputStream(socket.getInputStream())
    val output = DataOutputStream(socket.getOutputStream())
    val certificate = identity.certificate.encoded
    socket.soTimeout = checkDeadline(exchangeDeadline)
    output.writeInt(PAIR_MAGIC)
    output.writeShort(certificate.size)
    output.write(certificate)
    // Read exact bytes without buffering, leaving the next TLS record on the socket.
    fun read(size: Int): ByteArray {
        val data = ByteArray(size)
        var offset = 0
        while (offset < size) {
            socket.soTimeout = checkDeadline(exchangeDeadline)
            val n = input.read(data, offset, size - offset)
            if (n < 0) throw EOFException("Linux disconnected")
            offset += n
        }
        return data
    }

    val header = java.nio.ByteBuffer.wrap(read(6))
    check(header.int == PAIR_MAGIC) { "Invalid USB pairing message" }
    val size = header.short.toInt() and 0xffff
    require(size in 1..8192) { "Invalid pairing certificate length" }
    val remoteDer = read(size)
    val remote = pairingCertificate(remoteDer)
    show(pairingFingerprint(remoteDer), pairingFingerprint(certificate))

    var sent = false
    var received = false
    while (!sent || !received) {
        socket.soTimeout = minOf(checkDeadline(deadline), 200)
        if (!sent && approved()) {
            output.writeByte(APPROVE)
            sent = true
            if (received) break
        }
        val value = try { input.read() } catch (_: SocketTimeoutException) { continue }
        if (value != APPROVE || received) throw EOFException("Linux declined or disconnected")
        received = true
    }

    val context = pairingContext(identity, remote)
    val secure = context.socketFactory.createSocket(socket, socket.inetAddress.hostAddress, socket.port, true) as SSLSocket
    secure.use {
        secure.useClientMode = false
        secure.enabledProtocols = arrayOf("TLSv1.3")
        secure.needClientAuth = true
        val tlsDeadline = minOf(deadline, System.nanoTime() + TimeUnit.SECONDS.toNanos(3))
        secure.soTimeout = checkDeadline(tlsDeadline)
        secure.startHandshake()
        secure.soTimeout = checkDeadline(tlsDeadline)
        check(secure.session.peerCertificates.firstOrNull() == remote) { "Unexpected Linux certificate" }
        val finish = DataInputStream(secure.inputStream)
        // Wait for Linux to confirm its checks, then confirm ours on the same encrypted socket.
        check(finish.readInt() == PAIR_FINISH) { "Invalid authenticated pairing confirmation" }
        checkDeadline(tlsDeadline)
        DataOutputStream(secure.outputStream).writeInt(PAIR_FINISH)
        secure.soTimeout = checkDeadline(tlsDeadline)
        check(finish.readInt() == PAIR_FINISH) { "Missing final pairing confirmation" }
        checkDeadline(deadline)
        save(remoteDer)
    }
}
