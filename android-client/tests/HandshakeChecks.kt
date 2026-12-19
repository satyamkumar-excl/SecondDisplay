package dev.display.probe

import java.io.Closeable
import java.net.*
import java.util.concurrent.atomic.AtomicInteger
import kotlin.concurrent.thread

fun main() {
    val valid = byteArrayOf(83,68,83,80,0,2,7,0xd0.toByte(),4,0xb0.toByte(),0,60,0,1,0,0)
    fun test(name: String, bytes: ByteArray, status: Int?, fail: Boolean = false,
             stall: Boolean = false, abort: Boolean = false) {
        val endpoint = UsbEndpoint("fixture", InetAddress.getByName("127.0.0.1") as Inet4Address, 8)
        val count = AtomicInteger()
        val released = AtomicInteger()
        val listening = java.util.concurrent.CountDownLatch(1)
        val listener = UsbListener { endpoint }
        val port = ServerSocket(0, 1, endpoint.ip).use { it.localPort }
        val receiver = thread {
            listener.run(port, { peer, verify -> handshake(peer, verify) {
                count.incrementAndGet()
                if (fail) error("injected setup failure")
                if (abort) Thread.sleep(100)
                "mock hardware" to Closeable { released.incrementAndGet() }
            } }) { if (it.startsWith("Listening")) listening.countDown() }
        }
        try {
            check(listening.await(2, java.util.concurrent.TimeUnit.SECONDS))
            Socket(endpoint.ip, port).use { host ->
                host.soTimeout = 5000
                for (byte in bytes) { host.getOutputStream().write(byte.toInt()); Thread.sleep(2) }
                if (abort) host.setSoLinger(true, 0)
                else {
                    if (!stall) host.shutdownOutput()
                    val got = host.getInputStream().readBytes()
                    val expected = if (status == null) byteArrayOf()
                        else byteArrayOf(83,68,72,65,0,2,0,status.toByte(),0,0,0,0)
                    check(got.contentEquals(expected)) { "$name: unexpected reply" }
                }
            }
            receiver.join(5000)
            check(!receiver.isAlive)
            check(count.get() == if (status == 0 || fail || abort) 1 else 0)
            check(released.get() == if (status == 0 || abort) 1 else 0)
            println("PASS $name")
        } finally { listener.stop(); receiver.join() }
    }
    test("fragmented valid hello", valid, 0)
    test("unsupported version", valid.clone().apply { this[5] = 1 }, 1)
    for (i in listOf(7,9,11,13,15)) test("invalid field at $i", valid.clone().apply { this[i]++ }, 2)
    test("bad magic", valid.clone().apply { this[1] = 0 }, null)
    test("truncated EOF", valid.copyOf(15), null)
    test("partial hello deadline", valid.copyOf(8), null, stall = true)
    test("decoder setup failure", valid, 3, fail = true)
    test("peer reset during setup", valid, null, abort = true)
}
