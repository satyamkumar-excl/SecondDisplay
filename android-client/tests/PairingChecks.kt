package dev.display.probe

import java.net.InetAddress
import java.net.ServerSocket
import java.nio.file.Files
import java.nio.file.Path
import java.security.KeyFactory
import java.security.spec.PKCS8EncodedKeySpec
import java.util.concurrent.TimeUnit

fun main(args: Array<String>) {
    val cert = pairingCertificate(Files.readAllBytes(Path.of(args[0])))
    val key = KeyFactory.getInstance("EC").generatePrivate(PKCS8EncodedKeySpec(Files.readAllBytes(Path.of(args[1]))))
    val mode = args[2]
    ServerSocket(0, 1, InetAddress.getByName("127.0.0.1")).use { listener ->
        listener.soTimeout = 5000
        println(listener.localPort)
        listener.accept().use { socket ->
            val deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(if (mode == "timeout") 650 else 5000)
            try {
                pairUsb(socket, PairingIdentity(cert, key), deadline, {}, { mode != "timeout" }, { linux, tablet ->
                    println("FINGERPRINTS $linux $tablet")
                    if (mode == "decline") socket.close()
                }) { println("SAVED ${pairingFingerprint(it)}") }
            } catch (e: Exception) {
                println("REJECTED ${e.javaClass.simpleName}: ${e.message}")
            }
        }
    }
}
