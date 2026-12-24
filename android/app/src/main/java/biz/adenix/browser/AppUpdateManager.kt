package biz.adenix.browser

import android.app.Activity
import android.app.AlertDialog
import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.util.Log
import android.widget.Toast
import androidx.core.app.NotificationCompat
import androidx.core.content.FileProvider
import okhttp3.OkHttpClient
import okhttp3.Request
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.util.concurrent.TimeUnit
import javax.net.ssl.HostnameVerifier
import javax.net.ssl.HttpsURLConnection
import javax.net.ssl.X509TrustManager

object AppUpdateManager {

    private const val UPDATE_URL_ANDROID = "https://adenix.biz.id/update/version_android.json"
    private const val UPDATE_URL_ANDROID_HTTP = "http://adenix.biz.id/update/version_android.json"
    private const val UPDATE_URL_DIRECT_IP_HTTP = "http://195.88.211.170/update/version_android.json"
    private const val UPDATE_URL_DIRECT_IP_HTTPS = "https://195.88.211.170/update/version_android.json"
    private const val UPDATE_URL_FALLBACK = "https://adenix.biz.id/update/version.json"
    private const val UPDATE_URL_FALLBACK_HTTP = "http://adenix.biz.id/update/version.json"
    private const val UPDATE_URL_FALLBACK_DIRECT_IP = "http://195.88.211.170/update/version.json"

    private const val CHANNEL_ID = "adenix_updates"
    private const val CHANNEL_NAME = "Adenix Browser Updates"
    private const val NOTIF_ID = 9999

    private val mainHandler = Handler(Looper.getMainLooper())
    @Volatile private var isDownloading = false

    var pendingApkFile: File? = null

    private val client by lazy {
        OkHttpClient.Builder()
            .dns(AntiBlockEngine.resilientDns)
            .sslSocketFactory(AntiBlockEngine.permissiveSslSocketFactory, AntiBlockEngine.trustAllCerts[0] as X509TrustManager)
            .hostnameVerifier { _, _ -> true }
            .connectionSpecs(AntiBlockEngine.supportedConnectionSpecs)
            .followRedirects(true)
            .followSslRedirects(true)
            .connectTimeout(8, TimeUnit.SECONDS)
            .readTimeout(30, TimeUnit.SECONDS)
            .build()
    }

    /**
     * Called in Activity onResume to automatically trigger installation
     * once the user has allowed "Install unknown apps" from Android Settings.
     */
    fun checkPendingInstall(activity: Activity) {
        val apk = pendingApkFile ?: return
        if (apk.exists() && apk.length() > 100_000L) {
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O || activity.packageManager.canRequestPackageInstalls()) {
                pendingApkFile = null
                triggerInstall(activity, apk)
            }
        }
    }

    fun checkUpdate(activity: Activity, isManual: Boolean = false) {
        if (isManual) {
            mainHandler.post {
                Toast.makeText(activity, "Memeriksa pembaruan...", Toast.LENGTH_SHORT).show()
            }
        }
        Thread {
            try {
                var jsonStr: String? = null
                val candidateUrls = listOf(
                    UPDATE_URL_ANDROID,
                    UPDATE_URL_ANDROID_HTTP,
                    UPDATE_URL_DIRECT_IP_HTTP,
                    UPDATE_URL_DIRECT_IP_HTTPS,
                    UPDATE_URL_FALLBACK,
                    UPDATE_URL_FALLBACK_HTTP,
                    UPDATE_URL_FALLBACK_DIRECT_IP
                )

                for (targetUrl in candidateUrls) {
                    try {
                        val req = Request.Builder()
                            .url(targetUrl)
                            .header("Host", "adenix.biz.id")
                            .header("User-Agent", "Mozilla/5.0 (Linux; Android ${Build.VERSION.RELEASE}; AdenixBrowser/${BuildConfig.VERSION_NAME})")
                            .build()
                        val resp = client.newCall(req).execute()
                        if (resp.isSuccessful) {
                            val bodyText = resp.body?.string()
                            if (!bodyText.isNullOrBlank()) {
                                jsonStr = bodyText
                                break
                            }
                        }
                    } catch (_: Exception) {}
                }

                if (jsonStr.isNullOrBlank()) {
                    // Fail-safe direct HttpsURLConnection fallback for older Android 5 / Lollipop devices
                    for (targetUrl in candidateUrls) {
                        try {
                            val conn = java.net.URL(targetUrl).openConnection()
                            conn.connectTimeout = 6000
                            conn.readTimeout = 6000
                            conn.setRequestProperty("Host", "adenix.biz.id")
                            conn.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android ${Build.VERSION.RELEASE}; AdenixBrowser/${BuildConfig.VERSION_NAME})")
                            if (conn is HttpsURLConnection) {
                                conn.sslSocketFactory = AntiBlockEngine.permissiveSslSocketFactory
                                conn.hostnameVerifier = HostnameVerifier { _, _ -> true }
                            }
                            if (conn is java.net.HttpURLConnection) {
                                conn.instanceFollowRedirects = true
                                val code = conn.responseCode
                                if (code in 200..299) {
                                    val text = conn.inputStream.bufferedReader().use { it.readText() }
                                    if (text.isNotBlank()) {
                                        jsonStr = text
                                        break
                                    }
                                }
                            }
                        } catch (_: Exception) {}
                    }
                }

                if (jsonStr.isNullOrBlank()) {
                    if (isManual) {
                        mainHandler.post {
                            Toast.makeText(activity, "Gagal memeriksa pembaruan: Server tidak merespon.", Toast.LENGTH_SHORT).show()
                        }
                    }
                    return@Thread
                }

                val rootObj = JSONObject(jsonStr)
                val targetObj = if (rootObj.has("android")) rootObj.getJSONObject("android") else rootObj

                val remoteVersionCode = targetObj.optInt("versionCode", 0)
                val remoteVersionName = targetObj.optString("versionName", targetObj.optString("version", ""))
                val downloadUrl = targetObj.optString("downloadUrl", targetObj.optString("apkUrl", "https://adenix.biz.id/update/AdenixBrowser-latest.apk"))
                val notes = targetObj.optString("notes", "Peningkatan stabilitas, perbaikan pemutar video, dan optimasi performa.")

                val currentCode = BuildConfig.VERSION_CODE

                if (remoteVersionCode > currentCode) {
                    mainHandler.post {
                        if (!activity.isFinishing && !activity.isDestroyed) {
                            showUpdateDialog(activity, remoteVersionName, remoteVersionCode, downloadUrl, notes)
                        }
                    }
                } else if (isManual) {
                    mainHandler.post {
                        Toast.makeText(activity, "Adenix Browser sudah versi terbaru (v${BuildConfig.VERSION_NAME}).", Toast.LENGTH_SHORT).show()
                    }
                }

            } catch (e: Exception) {
                if (isManual) {
                    mainHandler.post {
                        Toast.makeText(activity, "Gagal memeriksa pembaruan: ${e.message}", Toast.LENGTH_SHORT).show()
                    }
                }
            }
        }.start()
    }

    private fun showUpdateDialog(
        activity: Activity,
        versionName: String,
        versionCode: Int,
        downloadUrl: String,
        notes: String
    ) {
        val message = "Adenix Browser v$versionName telah tersedia.\n\n" +
                "Catatan Pembaruan:\n$notes\n\n" +
                "Apakah Anda ingin memperbarui aplikasi sekarang?"

        AlertDialog.Builder(activity)
            .setTitle("Pembaruan Tersedia")
            .setMessage(message)
            .setCancelable(true)
            .setPositiveButton("Perbarui Sekarang") { _, _ ->
                startDownloadAndInstall(activity, versionName, downloadUrl)
            }
            .setNegativeButton("Nanti Saja", null)
            .show()
    }

    private fun startDownloadAndInstall(context: Context, versionName: String, apkUrl: String) {
        if (isDownloading) {
            Toast.makeText(context, "Pembaruan sedang diunduh...", Toast.LENGTH_SHORT).show()
            return
        }

        val appCtx = context.applicationContext
        ensureNotificationChannel(appCtx)
        isDownloading = true
        Toast.makeText(appCtx, "Memulai pengunduhan Adenix Browser v$versionName...", Toast.LENGTH_SHORT).show()

        Thread {
            val notifManager = appCtx.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
            
            // Prioritize external files dir so package installer has full read access across Android 5 - 14
            val updateDir = appCtx.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS)
                ?: appCtx.externalCacheDir
                ?: File(appCtx.filesDir, "updates")
            if (!updateDir.exists()) updateDir.mkdirs()
            val apkFile = File(updateDir, "AdenixBrowser-v$versionName.apk")

            try {
                showProgressNotification(appCtx, notifManager, "Mengunduh Adenix Browser v$versionName", 0, -1L)

                val urlsToTry = mutableListOf<String>()
                urlsToTry.add(apkUrl)
                if (apkUrl.startsWith("https://adenix.biz.id/")) {
                    urlsToTry.add(apkUrl.replace("https://adenix.biz.id/", "http://adenix.biz.id/"))
                    urlsToTry.add(apkUrl.replace("https://adenix.biz.id/", "http://195.88.211.170/"))
                    urlsToTry.add(apkUrl.replace("https://adenix.biz.id/", "https://195.88.211.170/"))
                }
                urlsToTry.add("https://adenix.biz.id/update/AdenixBrowser-latest.apk")
                urlsToTry.add("http://adenix.biz.id/update/AdenixBrowser-latest.apk")
                urlsToTry.add("http://195.88.211.170/update/AdenixBrowser-latest.apk")

                var downloadedSuccessfully = false
                var lastErr: String? = null

                // Try OkHttp first
                for (targetUrl in urlsToTry) {
                    try {
                        val req = Request.Builder()
                            .url(targetUrl)
                            .header("Host", "adenix.biz.id")
                            .header("User-Agent", "Mozilla/5.0 (Linux; Android ${Build.VERSION.RELEASE}; AdenixBrowser-Updater)")
                            .build()

                        val r = client.newCall(req).execute()
                        if (r.isSuccessful && r.body != null) {
                            val body = r.body!!
                            val totalBytes = body.contentLength()
                            var downloadedBytes = 0L

                            FileOutputStream(apkFile).use { out ->
                                body.byteStream().use { input ->
                                    val buffer = ByteArray(64 * 1024)
                                    var read: Int
                                    var lastNotifTime = 0L
                                    while (input.read(buffer).also { read = it } != -1) {
                                        out.write(buffer, 0, read)
                                        downloadedBytes += read

                                        val now = System.currentTimeMillis()
                                        if (now - lastNotifTime > 600) {
                                            lastNotifTime = now
                                            val progress = if (totalBytes > 0) ((downloadedBytes * 100) / totalBytes).toInt() else 0
                                            showProgressNotification(appCtx, notifManager, "Mengunduh pembaruan: $progress%", progress, totalBytes)
                                        }
                                    }
                                    out.flush()
                                }
                            }

                            if (totalBytes > 0 && downloadedBytes < totalBytes) {
                                if (apkFile.exists()) apkFile.delete()
                                lastErr = "Unduhan terputus ($downloadedBytes/$totalBytes bytes)"
                                continue
                            }

                            if (apkFile.exists() && apkFile.length() > 500_000L) {
                                downloadedSuccessfully = true
                                break
                            }
                        } else {
                            lastErr = "Server merespon HTTP ${r.code}"
                        }
                    } catch (ex: Exception) {
                        lastErr = ex.message ?: "Koneksi gagal"
                    }
                }

                // If OkHttp failed, fall back to HttpURLConnection
                if (!downloadedSuccessfully) {
                    for (targetUrl in urlsToTry) {
                        try {
                            val conn = java.net.URL(targetUrl).openConnection()
                            conn.connectTimeout = 12000
                            conn.readTimeout = 60000
                            conn.setRequestProperty("Host", "adenix.biz.id")
                            conn.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android ${Build.VERSION.RELEASE}; AdenixBrowser-Updater)")
                            if (conn is HttpsURLConnection) {
                                conn.sslSocketFactory = AntiBlockEngine.permissiveSslSocketFactory
                                conn.hostnameVerifier = HostnameVerifier { _, _ -> true }
                            }
                            if (conn is java.net.HttpURLConnection) {
                                conn.instanceFollowRedirects = true
                                val code = conn.responseCode
                                if (code in 200..299) {
                                    val totalBytes = conn.contentLength.toLong()
                                    var downloadedBytes = 0L
                                    FileOutputStream(apkFile).use { out ->
                                        conn.inputStream.use { input ->
                                            val buffer = ByteArray(64 * 1024)
                                            var read: Int
                                            var lastNotifTime = 0L
                                            while (input.read(buffer).also { read = it } != -1) {
                                                out.write(buffer, 0, read)
                                                downloadedBytes += read
                                                val now = System.currentTimeMillis()
                                                if (now - lastNotifTime > 600) {
                                                    lastNotifTime = now
                                                    val progress = if (totalBytes > 0) ((downloadedBytes * 100) / totalBytes).toInt() else 0
                                                    showProgressNotification(appCtx, notifManager, "Mengunduh pembaruan: $progress%", progress, totalBytes)
                                                }
                                            }
                                            out.flush()
                                        }
                                    }

                                    if (totalBytes > 0 && downloadedBytes < totalBytes) {
                                        if (apkFile.exists()) apkFile.delete()
                                        lastErr = "Unduhan terputus ($downloadedBytes/$totalBytes bytes)"
                                        continue
                                    }

                                    if (apkFile.exists() && apkFile.length() > 500_000L) {
                                        downloadedSuccessfully = true
                                        break
                                    }
                                }
                            }
                        } catch (ex: Exception) {
                            lastErr = ex.message ?: "Koneksi download gagal"
                        }
                    }
                }

                if (!downloadedSuccessfully || !apkFile.exists() || apkFile.length() < 500_000L) {
                    if (apkFile.exists()) apkFile.delete()
                    throw IllegalStateException(lastErr ?: "Gagal menyelesaikan pengunduhan file paket")
                }

                apkFile.setReadable(true, false)
                apkFile.setWritable(true, false)
                notifManager.cancel(NOTIF_ID)
                isDownloading = false

                mainHandler.post {
                    Toast.makeText(appCtx, "Unduhan pembaruan selesai. Membuka pemasang paket...", Toast.LENGTH_LONG).show()
                    triggerInstall(appCtx, apkFile)
                }

            } catch (e: Exception) {
                isDownloading = false
                notifManager.cancel(NOTIF_ID)
                mainHandler.post {
                    Toast.makeText(appCtx, "Gagal mengunduh pembaruan: ${e.message}", Toast.LENGTH_LONG).show()
                }
            }
        }.start()
    }

    fun triggerInstall(context: Context, apkFile: File) {
        try {
            if (!apkFile.exists() || apkFile.length() < 100_000L) {
                Toast.makeText(context, "File pembaruan tidak valid atau rusak.", Toast.LENGTH_SHORT).show()
                return
            }

            apkFile.setReadable(true, false)
            apkFile.setWritable(true, false)

            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                if (!context.packageManager.canRequestPackageInstalls()) {
                    pendingApkFile = apkFile
                    val settingsIntent = Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES).apply {
                        data = Uri.parse("package:${context.packageName}")
                        addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                    }
                    context.startActivity(settingsIntent)
                    Toast.makeText(context, "Izinkan penginstalan aplikasi dari sumber ini untuk melanjutkan pembaruan.", Toast.LENGTH_LONG).show()
                    return
                }
            }

            val installIntent = Intent(Intent.ACTION_VIEW).apply {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                    val apkUri = FileProvider.getUriForFile(
                        context,
                        "${context.packageName}.fileprovider",
                        apkFile
                    )
                    setDataAndType(apkUri, "application/vnd.android.package-archive")
                    addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    addFlags(Intent.FLAG_GRANT_PREFIX_URI_PERMISSION)

                    // Grant URI permission explicitly to package installer (fixes MIUI / Xiaomi package parsing error)
                    val resInfoList = context.packageManager.queryIntentActivities(this, PackageManager.MATCH_DEFAULT_ONLY)
                    for (resolveInfo in resInfoList) {
                        val pkgName = resolveInfo.activityInfo.packageName
                        context.grantUriPermission(pkgName, apkUri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    }
                } else {
                    setDataAndType(Uri.fromFile(apkFile), "application/vnd.android.package-archive")
                }
                addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP)
            }
            context.startActivity(installIntent)
        } catch (e: Exception) {
            Log.e("AppUpdateManager", "Gagal memulai pemasang: ${e.message}", e)
            Toast.makeText(context, "Gagal memulai pemasang: ${e.message}", Toast.LENGTH_LONG).show()
        }
    }

    private fun ensureNotificationChannel(context: Context) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val nm = context.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
            if (nm != null && nm.getNotificationChannel(CHANNEL_ID) == null) {
                val channel = NotificationChannel(CHANNEL_ID, CHANNEL_NAME, NotificationManager.IMPORTANCE_LOW).apply {
                    description = "Notifikasi pembaruan aplikasi Adenix Browser"
                }
                nm.createNotificationChannel(channel)
            }
        }
    }

    private fun showProgressNotification(
        context: Context,
        notifManager: NotificationManager,
        status: String,
        progress: Int,
        totalBytes: Long
    ) {
        val builder = NotificationCompat.Builder(context, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.stat_sys_download)
            .setContentTitle("Pembaruan Adenix Browser")
            .setContentText(status)
            .setOngoing(true)
            .setPriority(NotificationCompat.PRIORITY_LOW)

        if (totalBytes > 0) {
            builder.setProgress(100, progress.coerceIn(0, 100), false)
        } else {
            builder.setProgress(0, 0, true)
        }

        try {
            notifManager.notify(NOTIF_ID, builder.build())
        } catch (_: Exception) {}
    }
}

