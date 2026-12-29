package dev.display.probe

import java.io.ByteArrayInputStream
import java.io.Closeable
import java.io.IOException
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.net.SocketTimeoutException
import java.security.KeyFactory
import java.security.KeyStore
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import java.security.spec.PKCS8EncodedKeySpec
import java.util.Base64
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import javax.net.ssl.KeyManagerFactory
import javax.net.ssl.SSLContext
import javax.net.ssl.SSLPeerUnverifiedException
import javax.net.ssl.SSLSocket
import javax.net.ssl.TrustManagerFactory

internal object TlsLoopback {
    private fun certificate(encoded: String): X509Certificate =
        CertificateFactory.getInstance("X.509").generateCertificate(
            ByteArrayInputStream(Base64.getDecoder().decode(encoded))
        ) as X509Certificate

    private fun context(serverCertificate: String, serverKey: String, client: X509Certificate): SSLContext {
        val password = CharArray(0)
        val identity = KeyStore.getInstance("PKCS12").apply {
            load(null, null)
            val privateKey = KeyFactory.getInstance("RSA").generatePrivate(
                PKCS8EncodedKeySpec(Base64.getDecoder().decode(serverKey))
            )
            setKeyEntry("server", privateKey, password, arrayOf(certificate(serverCertificate)))
        }
        val keys = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm()).apply {
            init(identity, password)
        }
        val trust = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
            load(null, null)
            setCertificateEntry("client", client)
        }
        val peers = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm()).apply {
            init(trust)
        }
        return SSLContext.getInstance("TLSv1.3").apply {
            init(keys.keyManagers, peers.trustManagers, null)
        }
    }

    private fun authenticate(socket: Socket, secure: SSLSocket, client: X509Certificate) {
        val timer = Executors.newSingleThreadScheduledExecutor()
        val expired = AtomicBoolean(false)
        val deadline = timer.schedule({
            expired.set(true)
            socket.close()
        }, 3, TimeUnit.SECONDS)
        try {
            secure.useClientMode = false
            secure.enabledProtocols = arrayOf("TLSv1.3")
            secure.needClientAuth = true
            secure.startHandshake()
            if (!deadline.cancel(false) || expired.get()) throw SocketTimeoutException("TLS handshake deadline")
            if (secure.session.peerCertificates.firstOrNull() != client)
                throw SSLPeerUnverifiedException("Unexpected TLS client certificate")
        } catch (e: IOException) {
            if (expired.get()) throw SocketTimeoutException("TLS handshake deadline").apply { initCause(e) }
            throw e
        } finally {
            timer.shutdownNow()
        }
    }

    fun serve(port: Int, serverCertificate: String, serverKey: String, clientCertificate: String,
              report: (String) -> Unit) {
        val client = certificate(clientCertificate)
        val context = context(serverCertificate, serverKey, client)
        val loopback = InetAddress.getByName("127.0.0.1")
        ServerSocket(port, 1, loopback).use { listener ->
            listener.soTimeout = 10_000
            report("LISTENING ${listener.localPort}")
            listener.accept().use { socket ->
                val secure = context.socketFactory.createSocket(socket, "127.0.0.1", socket.port, true) as SSLSocket
                secure.use {
                    try {
                        authenticate(socket, secure, client)
                    } catch (e: IOException) {
                        report("TLS_REJECTED ${e.message}")
                        return
                    }
                    val transport = TcpSessionTransport(secure)
                    transport.writeReply(byteArrayOf('A'.code.toByte()))
                    report("VIDEO_PARSER_ENTERED")
                    report(handshake(transport, {}, { sink: TestSink -> receiveVideo(transport, {}, sink) }) {
                        "test sink" to TestSink()
                    })
                }
            }
        }
    }

    private class TestSink : VideoSink, Closeable {
        private var frames = 0L
        override fun poll() {}
        override fun submit(data: ByteArray, ptsUs: Long, config: ByteArray?) {
            check(frames == 0L && ptsUs == 0L && config != null)
            frames++
        }
        override fun finish() = frames
        override fun close() {}
    }
}

fun main(args: Array<String>) {
    TlsLoopback.serve(args[0].toInt(), args[1], args[2], args[3], ::println)
}
