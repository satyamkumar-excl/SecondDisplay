package dev.display.probe

import java.net.Socket
import java.nio.ByteBuffer
import java.io.Closeable
import java.io.EOFException
import java.net.SocketTimeoutException
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

internal fun <T : Closeable> handshake(peer: Socket, verifyPath: () -> Unit, accepted: ((T) -> String)? = null, setup: () -> Pair<String, T>): String {
    val hello = ByteArray(16)
    val deadline = System.nanoTime() + 3_000_000_000L
    var used = 0
    while (used < hello.size) {
        val left = deadline - System.nanoTime()
        if (left <= 0) throw SocketTimeoutException("Incomplete hello: deadline")
        peer.soTimeout = ((left + 999_999) / 1_000_000).toInt()
        val n = peer.getInputStream().read(hello, used, hello.size - used)
        if (n < 0) throw EOFException("Incomplete hello ($used/16)")
        used += n
    }
    val fields = ByteBuffer.wrap(hello)
    if (fields.int != 0x53445350) return "Unknown magic; closed without reply"
    val version = fields.short.toInt() and 0xffff
    val config = List(5) { fields.short.toInt() and 0xffff }
    var reason = ""
    var decoder: T? = null
    try {
        val status = when {
            version != 2 -> { reason = "Unsupported version $version"; 1 }
            config != listOf(2000, 1200, 60, 1, 0) -> { reason = "Unsupported configuration $config"; 2 }
            else -> {
                verifyPath()
                try {
                    val (name, resource) = setup()
                    decoder = resource
                    reason = "Accepted with $name"
                    0
                } catch (e: Exception) { reason = "Decoder unavailable: $e"; 3 }
            }
        }
        verifyPath()
        val reply = ByteBuffer.allocate(12).putInt(0x53444841).putShort(2).putShort(status.toShort()).putInt(0).array()
        writeReply(peer, reply)
        if (status == 0 && accepted != null) return "$reason. " + accepted(requireNotNull(decoder))
        return "$reason. Sent SDHA status $status; handshake test ended."
    } finally { decoder?.close() }
}

internal fun writeReply(peer: Socket, bytes: ByteArray) {
    val timer = Executors.newSingleThreadScheduledExecutor()
    try {
        val timeout = timer.schedule({ peer.close() }, 3, TimeUnit.SECONDS)
        peer.getOutputStream().write(bytes)
        timeout.cancel(false)
    } finally { timer.shutdownNow() }
}
