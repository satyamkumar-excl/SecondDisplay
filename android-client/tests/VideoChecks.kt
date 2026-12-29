package dev.display.probe

import java.io.*
import java.nio.file.Files
import java.net.*
import java.nio.ByteBuffer
import kotlin.concurrent.thread

private fun record(type: Int, size: Int, pts: Long) = ByteBuffer.allocate(16)
    .putInt(type).putInt(size).putLong(pts).array()
private val end = record(2,0,0)
private val sample = byteArrayOf(0,0,1,103,1,0,0,1,104,1,0,0,1,101,1)
private val first = record(1,sample.size,0) + sample

fun main(args: Array<String>) {
    fun runCase(name: String, expected: Long?, countOffset: Long = 0,
                sinkFile: File? = null, send: (OutputStream) -> Unit) {
        val file = sinkFile?.outputStream()
        val server = ServerSocket(0,1,InetAddress.getLoopbackAddress())
        val result = java.util.concurrent.atomic.AtomicReference<Throwable?>()
        val runner = thread {
            try {
                server.accept().use { peer ->
                    val transport = TcpSessionTransport(peer)
                    var n = 0L
                    fun stream() = receiveVideo(transport, {}, object: VideoSink {
                        override fun poll() {}
                        override fun submit(data: ByteArray, ptsUs: Long, config: ByteArray?) {
                            check((n == 0L) == (config != null))
                            if (file != null) check(ptsUs == (n*1_000_000_000/60)/1000)
                            file?.write(data)
                            n++
                        }
                        override fun finish(): Long {
                            if (file == null) return n + countOffset
                            file.close()
                            val counts = Files.createTempFile("decoded-frames", ".txt").toFile()
                            try {
                                val job = ProcessBuilder("ffmpeg", "-v", "error", "-xerror", "-y",
                                    "-i", sinkFile!!.path, "-fps_mode", "passthrough", "-f", "framecrc",
                                    counts.path).inheritIO().start()
                                check(job.waitFor() == 0)
                                return counts.useLines { lines -> lines.count { !it.startsWith("#") }.toLong() }
                            } finally { counts.delete() }
                        }
                    })
                    if (file == null) stream() else handshake(transport, {}, { _: Closeable -> stream() }) {
                        "FFmpeg test sink" to Closeable {}
                    }
                }
            } catch (e: Throwable) { result.set(e) } finally { file?.close(); server.close() }
        }
        Socket(server.inetAddress,server.localPort).use { peer ->
            peer.soTimeout = 12000
            if (file != null) {
                peer.getOutputStream().write(byteArrayOf(83,68,83,80,0,2,7,0xd0.toByte(),4,0xb0.toByte(),0,60,0,1,0,0))
                val ack = ByteArray(12)
                DataInputStream(peer.getInputStream()).readFully(ack)
                check(ack.contentEquals(byteArrayOf(83,68,72,65,0,2,0,0,0,0,0,0)))
            }
            send(peer.getOutputStream())
            peer.shutdownOutput()
            val reply = peer.getInputStream().readBytes()
            if (expected == null) check(reply.isEmpty()) else check(reply.contentEquals(
                ByteBuffer.allocate(12).putInt(0x53444f4b).putLong(expected).array()))
        }
        runner.join()
        check((expected == null) == (result.get() != null)) { "$name: ${result.get()}" }
        println("PASS $name")
    }
    runCase("fragmented AU and EOS",1) { out -> (first+end).forEach { out.write(it.toInt()); Thread.sleep(1) } }
    runCase("unknown type",null) { it.write(record(3,0,0)) }
    runCase("oversize",null) { it.write(record(1,8388609,0)) }
    runCase("empty AU",null) { it.write(record(1,0,0)) }
    runCase("truncated AU",null) { it.write(first.copyOf(first.size-1)) }
    runCase("end before picture",null) { it.write(end) }
    runCase("malformed end",null) { it.write(first + record(2,0,1)) }
    runCase("missing end",null) { it.write(first) }
    runCase("first timestamp",null) { it.write(record(1,1,1)) }
    runCase("repeated timestamp",null) { it.write(first + record(1,1,0)) }
    runCase("reserved timestamp range",null) { it.write(first + record(1,1,-1000000001L)) }
    runCase("missing in-band parameters",null) { it.write(record(1,4,0) + byteArrayOf(0,0,1,101)) }
    runCase("count mismatch",null,-1) { it.write(first+end) }
    val sizes = File(args[1]).readLines().map { it.toInt() }
    runCase("bundled AVC over TCP, ${sizes.size} AUs",sizes.size.toLong(),sinkFile=File(args[2])) { out ->
        DataInputStream(File(args[0]).inputStream()).use { input ->
            for ((index,size) in sizes.withIndex()) {
                val au = ByteArray(size); input.readFully(au)
                out.write(record(1,size,index*1_000_000_000L/60)); out.write(au)
            }
        }
        out.write(end)
    }
}
