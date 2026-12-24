package biz.adenix.browser

/**
 * Isolated Clean Incognito browser window running in dedicated OS process `:incognito`
 * with a separate WebView data directory (`clean_incognito`).
 *
 * Unlike `Tab Samaran Baru` (which shares existing login cookies in the main process),
 * all cookies, cache, DOM storage, form data, and sessions here start completely empty,
 * remain isolated from normal tabs, and are wiped automatically on close.
 */
class CleanIncognitoActivity : MainActivity() {
    override val isCleanIncognitoMode: Boolean = true
}
