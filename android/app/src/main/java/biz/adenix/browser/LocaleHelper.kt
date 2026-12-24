package biz.adenix.browser

import android.content.Context
import android.content.res.Configuration
import android.os.Build
import android.os.LocaleList
import androidx.appcompat.app.AppCompatDelegate
import androidx.core.os.LocaleListCompat
import java.util.Locale

object LocaleHelper {
    const val PREF_LANGUAGE = "pref_language"
    const val LANG_EN = "en"
    const val LANG_ID = "id"

    fun getLanguage(context: Context): String {
        val prefs = ProfileManager.getProfilePrefs(context)
        return prefs.getString(PREF_LANGUAGE, LANG_EN) ?: LANG_EN
    }

    fun setLanguage(context: Context, langCode: String): Context {
        val prefs = ProfileManager.getProfilePrefs(context)
        prefs.edit().putString(PREF_LANGUAGE, langCode).apply()

        val tag = if (langCode == LANG_ID) "in" else "en"
        val appLocale = LocaleListCompat.forLanguageTags(tag)
        AppCompatDelegate.setApplicationLocales(appLocale)

        return applyLocale(context, langCode)
    }

    fun applyLocale(context: Context, langCode: String = getLanguage(context)): Context {
        val locale = if (langCode == LANG_ID) Locale("in", "ID") else Locale.ENGLISH
        Locale.setDefault(locale)

        val res = context.resources
        val config = Configuration(res.configuration)

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
            config.setLocale(locale)
            val localeList = LocaleList(locale)
            LocaleList.setDefault(localeList)
            config.setLocales(localeList)
            return context.createConfigurationContext(config)
        } else {
            @Suppress("DEPRECATION")
            config.locale = locale
            @Suppress("DEPRECATION")
            res.updateConfiguration(config, res.displayMetrics)
            return context
        }
    }
}

