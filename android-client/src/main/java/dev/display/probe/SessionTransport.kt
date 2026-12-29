package dev.display.probe

import java.net.Socket
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

internal interface SessionTransport {
    fun read(data: ByteArray, offset: Int, length: Int, timeoutMs: Int): Int
    fun writeReply(bytes: ByteArray)
}

// The listener owns the socket and closes it when the session ends.
internal class TcpSessionTransport(private val socket: Socket) : SessionTransport {
    override fun read(data: ByteArray, offset: Int, length: Int, timeoutMs: Int): Int {
        socket.soTimeout = timeoutMs
        return socket.getInputStream().read(data, offset, length)
    }

    override fun writeReply(bytes: ByteArray) {
        val timer = Executors.newSingleThreadScheduledExecutor()
        try {
            val timeout = timer.schedule({ socket.close() }, 3, TimeUnit.SECONDS)
            socket.getOutputStream().write(bytes)
            timeout.cancel(false)
        } finally { timer.shutdownNow() }
    }
}
