package biz.adenix.browser

import android.content.ContentValues
import android.content.Context
import android.database.sqlite.SQLiteDatabase
import android.database.sqlite.SQLiteOpenHelper
import java.text.SimpleDateFormat
import java.util.Calendar
import java.util.Date
import java.util.Locale

data class HistoryItem(
    val id: Long,
    val title: String,
    val url: String,
    val timestamp: Long
)

class HistoryDbHelper(
    context: Context,
    dbName: String = DATABASE_NAME
) : SQLiteOpenHelper(context, dbName, null, DATABASE_VERSION) {

    companion object {
        const val DATABASE_NAME = "adenix_history.db"
        const val DATABASE_VERSION = 1
        const val TABLE_HISTORY = "history"
        const val COL_ID = "id"
        const val COL_TITLE = "title"
        const val COL_URL = "url"
        const val COL_TIMESTAMP = "timestamp"
    }

    override fun onCreate(db: SQLiteDatabase) {
        db.execSQL(
            """
            CREATE TABLE $TABLE_HISTORY (
                $COL_ID INTEGER PRIMARY KEY AUTOINCREMENT,
                $COL_TITLE TEXT NOT NULL,
                $COL_URL TEXT NOT NULL,
                $COL_TIMESTAMP INTEGER NOT NULL
            )
            """.trimIndent()
        )
        db.execSQL("CREATE INDEX idx_history_time ON $TABLE_HISTORY ($COL_TIMESTAMP DESC)")
        db.execSQL("CREATE INDEX idx_history_url ON $TABLE_HISTORY ($COL_URL)")
    }

    override fun onUpgrade(db: SQLiteDatabase, oldVersion: Int, newVersion: Int) {
        db.execSQL("DROP TABLE IF EXISTS $TABLE_HISTORY")
        onCreate(db)
    }
}

object HistoryManager {

    private var dbHelper: HistoryDbHelper? = null
    private var currentDbName: String? = null

    @Synchronized
    private fun getHelper(context: Context): HistoryDbHelper {
        val targetDb = ProfileManager.getHistoryDbName(context)
        if (dbHelper == null || currentDbName != targetDb) {
            try { dbHelper?.close() } catch (_: Exception) {}
            currentDbName = targetDb
            dbHelper = HistoryDbHelper(context.applicationContext, targetDb)
        }
        return dbHelper!!
    }

    /**
     * Records a visited URL into history.
     * Strictly skips private mode, internal assets, and about:blank.
     */
    fun addHistory(context: Context, title: String?, url: String, isPrivate: Boolean = false) {
        if (isPrivate) return // NEVER record history in incognito/private mode
        val trimmedUrl = url.trim()
        if (trimmedUrl.isEmpty() ||
            trimmedUrl.startsWith("file:///android_asset/") ||
            trimmedUrl.startsWith("adenix://") ||
            trimmedUrl.startsWith("about:") ||
            trimmedUrl.startsWith("intent://") ||
            trimmedUrl.startsWith("market://")) {
            return
        }

        val effectiveTitle = if (!title.isNullOrBlank()) {
            title.trim()
        } else {
            try {
                android.net.Uri.parse(trimmedUrl).host ?: trimmedUrl
            } catch (_: Exception) {
                trimmedUrl
            }
        }

        Thread {
            try {
                val db = getHelper(context).writableDatabase

                // Deduplicate: remove existing entry with same URL so it bumps to the top
                db.delete(HistoryDbHelper.TABLE_HISTORY, "${HistoryDbHelper.COL_URL} = ?", arrayOf(trimmedUrl))

                val values = ContentValues().apply {
                    put(HistoryDbHelper.COL_TITLE, effectiveTitle)
                    put(HistoryDbHelper.COL_URL, trimmedUrl)
                    put(HistoryDbHelper.COL_TIMESTAMP, System.currentTimeMillis())
                }
                db.insert(HistoryDbHelper.TABLE_HISTORY, null, values)

                // Keep database size bounded to maximum 1,000 items
                db.execSQL(
                    """
                    DELETE FROM ${HistoryDbHelper.TABLE_HISTORY} 
                    WHERE ${HistoryDbHelper.COL_ID} NOT IN (
                        SELECT ${HistoryDbHelper.COL_ID} 
                        FROM ${HistoryDbHelper.TABLE_HISTORY} 
                        ORDER BY ${HistoryDbHelper.COL_TIMESTAMP} DESC 
                        LIMIT 1000
                    )
                    """.trimIndent()
                )
            } catch (e: Exception) {
                e.printStackTrace()
            }
        }.start()
    }

    /**
     * Retrieve history items sorted by newest first, optionally filtered by search query.
     * Groups by URL to prevent duplicates from appearing in suggestions.
     */
    fun getHistory(context: Context, query: String? = null): List<HistoryItem> {
        val list = mutableListOf<HistoryItem>()
        try {
            val db = getHelper(context).readableDatabase
            val sql = if (!query.isNullOrBlank()) {
                """
                SELECT ${HistoryDbHelper.COL_ID}, ${HistoryDbHelper.COL_TITLE}, ${HistoryDbHelper.COL_URL}, MAX(${HistoryDbHelper.COL_TIMESTAMP}) as ${HistoryDbHelper.COL_TIMESTAMP}
                FROM ${HistoryDbHelper.TABLE_HISTORY}
                WHERE ${HistoryDbHelper.COL_TITLE} LIKE ? OR ${HistoryDbHelper.COL_URL} LIKE ?
                GROUP BY ${HistoryDbHelper.COL_URL}
                ORDER BY ${HistoryDbHelper.COL_TIMESTAMP} DESC
                LIMIT 300
                """.trimIndent()
            } else {
                """
                SELECT ${HistoryDbHelper.COL_ID}, ${HistoryDbHelper.COL_TITLE}, ${HistoryDbHelper.COL_URL}, MAX(${HistoryDbHelper.COL_TIMESTAMP}) as ${HistoryDbHelper.COL_TIMESTAMP}
                FROM ${HistoryDbHelper.TABLE_HISTORY}
                GROUP BY ${HistoryDbHelper.COL_URL}
                ORDER BY ${HistoryDbHelper.COL_TIMESTAMP} DESC
                LIMIT 300
                """.trimIndent()
            }

            val cursor = if (!query.isNullOrBlank()) {
                val filter = "%${query.trim()}%"
                db.rawQuery(sql, arrayOf(filter, filter))
            } else {
                db.rawQuery(sql, null)
            }

            cursor.use { c ->
                val idIdx = c.getColumnIndexOrThrow(HistoryDbHelper.COL_ID)
                val titleIdx = c.getColumnIndexOrThrow(HistoryDbHelper.COL_TITLE)
                val urlIdx = c.getColumnIndexOrThrow(HistoryDbHelper.COL_URL)
                val timeIdx = c.getColumnIndexOrThrow(HistoryDbHelper.COL_TIMESTAMP)

                while (c.moveToNext()) {
                    list.add(
                        HistoryItem(
                            id = c.getLong(idIdx),
                            title = c.getString(titleIdx),
                            url = c.getString(urlIdx),
                            timestamp = c.getLong(timeIdx)
                        )
                    )
                }
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }
        return list
    }

    fun deleteItem(context: Context, id: Long, onDone: (() -> Unit)? = null) {
        Thread {
            try {
                val db = getHelper(context).writableDatabase
                db.delete(HistoryDbHelper.TABLE_HISTORY, "${HistoryDbHelper.COL_ID} = ?", arrayOf(id.toString()))
            } catch (e: Exception) {
                e.printStackTrace()
            }
            onDone?.invoke()
        }.start()
    }

    fun deleteByUrl(context: Context, url: String, onDone: (() -> Unit)? = null) {
        val trimmed = url.trim()
        val withoutSlash = trimmed.trimEnd('/')
        val withSlash = "$withoutSlash/"
        Thread {
            try {
                val db = getHelper(context).writableDatabase
                db.delete(
                    HistoryDbHelper.TABLE_HISTORY,
                    "${HistoryDbHelper.COL_URL} = ? OR ${HistoryDbHelper.COL_URL} = ? OR ${HistoryDbHelper.COL_URL} = ?",
                    arrayOf(trimmed, withoutSlash, withSlash)
                )
            } catch (e: Exception) {
                e.printStackTrace()
            }
            onDone?.invoke()
        }.start()
    }

    fun clearAll(context: Context, onDone: (() -> Unit)? = null) {
        Thread {
            try {
                val db = getHelper(context).writableDatabase
                db.delete(HistoryDbHelper.TABLE_HISTORY, null, null)
            } catch (e: Exception) {
                e.printStackTrace()
            }
            onDone?.invoke()
        }.start()
    }

    fun formatTime(timestamp: Long): String {
        val nowCal = Calendar.getInstance()
        val itemCal = Calendar.getInstance().apply { timeInMillis = timestamp }

        val timeFormat = SimpleDateFormat("HH:mm", Locale.getDefault())
        val timeStr = timeFormat.format(Date(timestamp))

        val isSameDay = nowCal.get(Calendar.YEAR) == itemCal.get(Calendar.YEAR) &&
                nowCal.get(Calendar.DAY_OF_YEAR) == itemCal.get(Calendar.DAY_OF_YEAR)

        if (isSameDay) {
            return "Hari ini, $timeStr"
        }

        nowCal.add(Calendar.DAY_OF_YEAR, -1)
        val isYesterday = nowCal.get(Calendar.YEAR) == itemCal.get(Calendar.YEAR) &&
                nowCal.get(Calendar.DAY_OF_YEAR) == itemCal.get(Calendar.DAY_OF_YEAR)

        if (isYesterday) {
            return "Kemarin, $timeStr"
        }

        val dateFormat = SimpleDateFormat("d MMM, HH:mm", Locale.getDefault())
        return dateFormat.format(Date(timestamp))
    }
}

