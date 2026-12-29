package dev.display.probe

import java.net.Inet4Address
import java.net.InetAddress

fun main() {
    val payload = announcementBytes("abc".toByteArray(), "Studio tablet")
    check(payload.decodeToString() ==
        "SDD1 ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad Studio tablet")
    println("PASS Android discovery format")
    for ((ip, prefix, broadcast) in listOf(
        Triple("172.23.26.8", 20, "172.23.31.255"),
        Triple("192.168.43.1", 24, "192.168.43.255"),
        Triple("10.42.0.12", 24, "10.42.0.255")
    )) {
        val endpoint = UsbEndpoint("wlan0", InetAddress.getByName(ip) as Inet4Address, prefix)
        check(broadcastAddress(endpoint).hostAddress == broadcast)
        check(endpoint.ip.hostAddress == ip)
        println("PASS Broadcast address for $ip/$prefix")
    }
}
