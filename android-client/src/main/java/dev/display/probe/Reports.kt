package dev.display.probe

import android.media.MediaCodecInfo.CodecCapabilities
import android.media.MediaCodecList
import android.os.Build
import java.net.NetworkInterface
import java.util.Collections

fun observed(read: () -> Any?): String = try {
    read()?.toString() ?: "unreported"
} catch (e: Exception) {
    "unavailable (${e.javaClass.simpleName})"
}

fun codecs() = observed {
    val mime = "video/avc"
    MediaCodecList(MediaCodecList.ALL_CODECS).codecInfos.filter {
        !it.isEncoder && it.supportedTypes.any { type -> type.equals(mime, true) }
    }.joinToString("\n\n") { info ->
        val hardware = if (Build.VERSION.SDK_INT >= 29) observed { info.isHardwareAccelerated } else "API < 29"
        val details = observed {
            val caps = info.getCapabilitiesForType(mime)
            val video = requireNotNull(caps.videoCapabilities)
            buildString {
                appendLine("Profile/level (Android integer constants): " + observed {
                    caps.profileLevels.joinToString { "${it.profile}/${it.level}" }.ifEmpty { "unreported" }
                })
                appendLine("Width × height alignment: " + observed { "${video.widthAlignment} × ${video.heightAlignment}" })
                appendLine("Advertises 2000×1200 @ 60: " + observed { video.areSizeAndRateSupported(2000, 1200, 60.0) })
                appendLine("Estimated FPS at target size: " + observed { video.getAchievableFrameRatesFor(2000, 1200) })
                appendLine("Performance points: " + if (Build.VERSION.SDK_INT >= 29) observed { video.supportedPerformancePoints } else "API < 29")
                append("Low latency: " + if (Build.VERSION.SDK_INT >= 30) observed { caps.isFeatureSupported(CodecCapabilities.FEATURE_LowLatency) } else "API < 30")
            }
        }
        "${info.name} | hardware=$hardware\n$details"
    }.ifEmpty { "No AVC decoder reported" }
}

fun interfaces() = observed {
    Collections.list(NetworkInterface.getNetworkInterfaces()).joinToString("\n") { iface ->
        "${iface.name}: " + observed {
            iface.interfaceAddresses.joinToString { "${it.address.hostAddress}/${it.networkPrefixLength}" }.ifEmpty { "no visible addresses" }
        }
    }.ifEmpty { "No visible interfaces" }
}
