package biz.adenix.browser

import android.app.Application
import android.content.Context
import android.os.Build
import android.util.Log
import android.webkit.WebView
import androidx.appcompat.app.AppCompatDelegate
import java.io.File

class AdenixApp : Application() {
    override fun attachBaseContext(base: Context) {
        super.attachBaseContext(LocaleHelper.applyLocale(base))
    }

    override fun onCreate() {
        super.onCreate()
        instance = this
        LocaleHelper.applyLocale(this)

        val currentProcessName = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            try {
                getProcessName() ?: ""
            } catch (_: Throwable) {
                ""
            }
        } else {
            ""
        }
        isCleanIncognitoProcess = currentProcessName.endsWith(":incognito")
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            try {
                // Must execute before any WebView initialization so Chromium isolates
                // cookies, cache, IndexedDB & ServiceWorkers per Clean Incognito or Profile.
                val suffix = if (isCleanIncognitoProcess) {
                    "clean_incognito"
                } else {
                    ProfileManager.getWebViewDataSuffix(this)
                }
                if (!suffix.isNullOrBlank()) {
                    WebView.setDataDirectorySuffix(suffix)
                }
            } catch (e: Throwable) {
                Log.w("AdenixApp", "setDataDirectorySuffix failed: ${e.message}")
            }
        }

        // Install Conscrypt Security Provider (Google BoringSSL) like CloudStream
        // Gives Android 5.0+ full TLS 1.3/1.2, ALPN (HTTP/2), modern ciphers & root certs
        try {
            java.security.Security.insertProviderAt(org.conscrypt.Conscrypt.newProvider(), 1)
        } catch (e: Throwable) {
            Log.w("AdenixApp", "Conscrypt init warning: ${e.message}")
        }

        // Enforce dark mode across Material3 / AppCompat components
        AppCompatDelegate.setDefaultNightMode(AppCompatDelegate.MODE_NIGHT_YES)

        // Global crash safeguard & logger
        val defaultHandler = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { thread, throwable ->
            Log.e("AdenixFatal", "Uncaught exception in thread ${thread.name}: ${throwable.message}", throwable)
            try {
                val crashLog = File(getExternalFilesDir(null) ?: filesDir, "last_crash.txt")
                crashLog.writeText("Thread: ${thread.name}\nException: ${throwable.message}\nStackTrace:\n${throwable.stackTraceToString()}")
            } catch (_: Exception) {}
            defaultHandler?.uncaughtException(thread, throwable)
        }

        // Enable WebView remote debugging only in debug builds to reduce renderer overhead in production
        if (BuildConfig.DEBUG) {
            WebView.setWebContentsDebuggingEnabled(true)
        }

        // Initialize Adenix Shields & Anti-Block Engine
        ShieldsEngine.init(this)
        AntiBlockEngine.init(this)
    }

    companion object {
        lateinit var instance: AdenixApp
            private set
        @Volatile
        var isCleanIncognitoProcess: Boolean = false
            private set
    }
}
