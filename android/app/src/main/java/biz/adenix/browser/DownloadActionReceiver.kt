package biz.adenix.browser

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

class DownloadActionReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val downloadId = intent.getIntExtra("EXTRA_DOWNLOAD_ID", -1)
        if (downloadId == -1) return

        when (intent.action) {
            DownloadManagerHelper.ACTION_DOWNLOAD_PAUSE -> {
                DownloadManagerHelper.pauseDownload(context, downloadId)
            }
            DownloadManagerHelper.ACTION_DOWNLOAD_RESUME -> {
                DownloadManagerHelper.resumeDownload(context, downloadId)
            }
            DownloadManagerHelper.ACTION_DOWNLOAD_CANCEL -> {
                DownloadManagerHelper.cancelDownload(context, downloadId)
            }
        }
    }
}

