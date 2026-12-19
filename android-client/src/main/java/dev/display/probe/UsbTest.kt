package dev.display.probe

import android.app.Activity
import android.os.Bundle
import android.widget.*

class UsbTest : Activity() {
    private lateinit var status: TextView
    private var listener: UsbListener? = null

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        status = TextView(this)
        val layout = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        layout.addView(Button(this).apply { text = "Start USB listener"; setOnClickListener { start() } })
        layout.addView(Button(this).apply { text = "Stop"; setOnClickListener { stop() } })
        layout.addView(status)
        setContentView(layout)
        status.text = "USB interface: " + observed { usbEndpoint().let { "${it.name}  ${it.ip.hostAddress}" } }
    }

    private fun start() {
        stop()
        try {
            val next = UsbListener()
            listener = next
            status.text = "Checking USB interface…"
            Thread({
                next.run { message -> runOnUiThread { if (listener === next) status.text = message } }
            }, "usb-tcp-test").start()
        } catch (e: Exception) { status.text = "Start failed: $e" }
    }

    private fun stop() {
        val old = listener
        listener = null
        old?.stop()
        status.text = "Stopped"
    }

    override fun onStop() { stop(); super.onStop() }
}
