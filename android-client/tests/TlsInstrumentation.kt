package dev.display.probe

import android.app.Activity
import android.app.Instrumentation
import android.os.Bundle

class TlsInstrumentation : Instrumentation() {
    private lateinit var arguments: Bundle

    override fun onCreate(arguments: Bundle) {
        this.arguments = arguments
        start()
    }

    override fun onStart() {
        try {
            TlsLoopback.serve(
                requireNotNull(arguments.getString("port")).toInt(),
                requireNotNull(arguments.getString("server")),
                requireNotNull(arguments.getString("key")),
                requireNotNull(arguments.getString("client"))
            ) { event -> sendStatus(1, Bundle().apply { putString("event", event) }) }
            finish(Activity.RESULT_OK, Bundle())
        } catch (e: Exception) {
            finish(Activity.RESULT_CANCELED, Bundle().apply { putString("error", e.toString()) })
        }
    }
}
