package dev.display.probe

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import java.security.KeyPairGenerator
import java.security.KeyStore
import java.security.cert.X509Certificate
import java.security.spec.ECGenParameterSpec
import java.util.Date
import java.util.concurrent.TimeUnit
import javax.security.auth.x500.X500Principal

internal class PairingStore(context: Context) {
    private val settings = context.getSharedPreferences("usb-pairing", Context.MODE_PRIVATE)

    fun paired(): Boolean = settings.contains("linux-certificate")

    fun clientCertificate(): X509Certificate {
        val encoded = requireNotNull(settings.getString("linux-certificate", null))
        return pairingCertificate(Base64.decode(encoded, Base64.NO_WRAP))
    }

    fun save(der: ByteArray) {
        check(!paired()) { "Forget the existing Linux pairing first" }
        check(settings.edit().putString("linux-certificate", Base64.encodeToString(der, Base64.NO_WRAP)).commit()) {
            "Could not save the Linux pairing"
        }
    }

    fun forget() {
        check(settings.edit().remove("linux-certificate").commit()) { "Could not forget the Linux pairing" }
    }

    @Synchronized fun identity(): PairingIdentity {
        // The original alias authorized SHA-256 only and cannot sign a digest supplied by Conscrypt.
        val alias = "second-display-tablet-tls-v2"
        val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        if (!store.containsAlias(alias)) {
            val now = System.currentTimeMillis()
            val spec = KeyGenParameterSpec.Builder(alias, KeyProperties.PURPOSE_SIGN)
                .setAlgorithmParameterSpec(ECGenParameterSpec("secp256r1"))
                // Conscrypt hashes the TLS transcript itself before requesting an ECDSA signature.
                .setDigests(KeyProperties.DIGEST_SHA256, KeyProperties.DIGEST_NONE)
                .setCertificateSubject(X500Principal("CN=Second Display Android"))
                .setCertificateNotBefore(Date(now - TimeUnit.DAYS.toMillis(1)))
                .setCertificateNotAfter(Date(now + TimeUnit.DAYS.toMillis(3650)))
                .build()
            KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC, "AndroidKeyStore").apply {
                initialize(spec)
                generateKeyPair()
            }
        }
        val entry = store.getEntry(alias, null) as KeyStore.PrivateKeyEntry
        return PairingIdentity(entry.certificate as X509Certificate, entry.privateKey)
    }
}
