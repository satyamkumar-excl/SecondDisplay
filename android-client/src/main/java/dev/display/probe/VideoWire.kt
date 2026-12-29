package dev.display.probe

import java.io.EOFException
import java.net.SocketTimeoutException
import java.nio.ByteBuffer

internal interface VideoSink {
    val traceEnabled: Boolean get() = false
    fun traceReceived(ptsUs: Long, bytes: Int, readStartNs: Long, firstByteNs: Long, completeNs: Long) {}
    fun poll()
    fun submit(data: ByteArray, ptsUs: Long, config: ByteArray?)
    fun finish(): Long
}

// Annex B byte-stream start codes are prevented inside NAL payloads by emulation prevention.
internal fun inspectAu(data: ByteArray, first: Boolean): ByteArray? {
    var i = 0
    var start = -1
    var hasVcl = false
    var sps = false
    var pps = false
    var idr = false
    val config = java.io.ByteArrayOutputStream()
    fun nal(end: Int) {
        require(start >= 0 && start < end) { "Empty or missing Annex B NAL" }
        val header = data[start].toInt() and 255
        require(header and 128 == 0)
        when (header and 31) {
            7, 8 -> {
                if (header and 31 == 7) sps = true else pps = true
                if (first) {
                    config.write(byteArrayOf(0,0,0,1))
                    config.write(data, start, end - start)
                }
            }
            5 -> { require(sps && pps) { "IDR missing in-band SPS/PPS" }; idr = true; hasVcl = true }
            in 1..4 -> { require(!first) { "First picture must be IDR" }; hasVcl = true }
        }
    }
    while (i < data.size) {
        if (data[i] != 0.toByte()) {
            require(start >= 0) { "Expected Annex B start code" }
            i++
            continue
        }
        val zero = i
        while (i < data.size && data[i] == 0.toByte()) i++
        if (i < data.size && data[i] == 1.toByte() && i-zero >= 2) {
            if (start >= 0) nal(zero)
            start = ++i
        }
    }
    nal(data.size)
    require(hasVcl && (!first || idr)) { "Missing picture" }
    return if (first) config.toByteArray() else null
}

internal fun receiveVideo(transport: SessionTransport, verify: () -> Unit, sink: VideoSink): String {
    var nextCheck = 0L
    fun read(data: ByteArray, offset: Int, end: Int, deadline: Long) {
        var pos = offset
        while (pos < end) {
            sink.poll()
            val now = System.nanoTime()
            if (now >= nextCheck) { verify(); nextCheck = now + 250_000_000L }
            val left = if (deadline == 0L) 25_000_000L else deadline - now
            if (left <= 0) throw SocketTimeoutException("Video receive deadline")
            val timeoutMs = minOf(25L, (left+999999)/1000000).toInt()
            val n = try { transport.read(data, pos, end-pos, timeoutMs) } catch (_: SocketTimeoutException) { continue }
            if (n < 0) throw EOFException("Disconnected before complete end record")
            pos += n
        }
    }
    var frames = 0L
    var previous = 0uL
    val header = ByteArray(16)
    while (true) {
        val readStart = if (sink.traceEnabled) System.nanoTime() else 0L
        read(header, 0, 1, 0L)
        val firstByte = if (sink.traceEnabled) System.nanoTime() else 0L
        val deadline = System.nanoTime()+3_000_000_000L
        read(header, 1, 16, deadline)
        val fields = ByteBuffer.wrap(header)
        val type = fields.int
        val size = fields.int
        val pts = fields.long.toULong()
        if (type == 2) {
            require(size == 0 && pts == 0uL && frames > 0) { "Invalid end record" }
            val decoded = sink.finish()
            check(decoded == frames) { "Received $frames but decoded $decoded" }
            verify()
            transport.writeReply(ByteBuffer.allocate(12).putInt(0x53444f4b).putLong(decoded).array())
            return "SDOK sent: $decoded frames decoded and released to Surface."
        }
        require(type == 1 && size in 1..8388608) { "Invalid record type or length" }
        require(pts < ULong.MAX_VALUE - 1000000000uL &&
            (if (frames == 0L) pts == 0uL else pts > previous)) { "Invalid presentation timestamp" }
        val data = ByteArray(size)
        read(data, 0, size, deadline)
        val ptsUs = (pts/1000uL).toLong()
        if (sink.traceEnabled) sink.traceReceived(ptsUs, size, readStart, firstByte, System.nanoTime())
        sink.submit(data, ptsUs, inspectAu(data, frames == 0L))
        frames++
        previous = pts
    }
}
