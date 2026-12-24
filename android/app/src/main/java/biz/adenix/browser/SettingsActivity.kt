package biz.adenix.browser

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.view.View
import android.webkit.CookieManager
import android.webkit.WebStorage
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.Spinner
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.appcompat.widget.SwitchCompat
import androidx.documentfile.provider.DocumentFile

class SettingsActivity : AppCompatActivity() {

    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleHelper.applyLocale(newBase))
    }

    private lateinit var tvCurrentDownloadFolder: TextView

    private val selectFolderLauncher = registerForActivityResult(
        ActivityResultContracts.StartActivityForResult()
    ) { result ->
        if (result.resultCode == Activity.RESULT_OK) {
            val uri = result.data?.data
            if (uri != null) {
                try {
                    // Take persistable permission so it survives app restarts
                    val takeFlags = (Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION)
                    contentResolver.takePersistableUriPermission(uri, takeFlags)

                    val docFile = DocumentFile.fromTreeUri(this, uri)
                    val displayName = docFile?.name ?: uri.lastPathSegment ?: "Folder Khusus"

                    val prefs = ProfileManager.getProfilePrefs(this)
                    prefs.edit()
                        .putString("pref_custom_download_tree_uri", uri.toString())
                        .putString("pref_custom_download_folder_name", displayName)
                        .apply()

                    updateDownloadFolderUi()
                    Toast.makeText(this, "Folder unduhan diatur ke: $displayName", Toast.LENGTH_SHORT).show()
                } catch (e: Exception) {
                    Toast.makeText(this, "Gagal mengakses folder: ${e.message}", Toast.LENGTH_SHORT).show()
                }
            }
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_settings)

        val prefs = ProfileManager.getProfilePrefs(this)

        // 0. Language Selector
        val spinnerLanguage = findViewById<Spinner>(R.id.spinnerLanguage)
        val langOptions = listOf(
            getString(R.string.lang_en),
            getString(R.string.lang_id)
        )
        val langCodes = listOf(LocaleHelper.LANG_EN, LocaleHelper.LANG_ID)
        val langAdapter = ArrayAdapter(
            this,
            android.R.layout.simple_spinner_dropdown_item,
            langOptions
        )
        spinnerLanguage.adapter = langAdapter
        val currentLang = LocaleHelper.getLanguage(this)
        val currentIdx = if (currentLang == LocaleHelper.LANG_ID) 1 else 0
        spinnerLanguage.setSelection(currentIdx, false)

        spinnerLanguage.onItemSelectedListener = object : android.widget.AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: android.widget.AdapterView<*>?, view: android.view.View?, position: Int, id: Long) {
                val chosenCode = langCodes[position]
                if (chosenCode != LocaleHelper.getLanguage(this@SettingsActivity)) {
                    LocaleHelper.setLanguage(this@SettingsActivity, chosenCode)
                    recreate()
                }
            }
            override fun onNothingSelected(parent: android.widget.AdapterView<*>?) {}
        }

        val switchBgPlayback = findViewById<SwitchCompat>(R.id.switchBgPlayback)
        val switchOpenNewTab = findViewById<SwitchCompat>(R.id.switchOpenNewTab)
        val spinnerExternalBrowser = findViewById<Spinner>(R.id.spinnerExternalBrowser)
        val switchExternalBrowserIncognito = findViewById<SwitchCompat>(R.id.switchExternalBrowserIncognito)
        val spinnerExternalPlayer = findViewById<Spinner>(R.id.spinnerExternalPlayer)
        val switchFloatingPlayBtn = findViewById<SwitchCompat>(R.id.switchFloatingPlayBtn)
        val switchFloatingDlBtn = findViewById<SwitchCompat>(R.id.switchFloatingDlBtn)
        tvCurrentDownloadFolder = findViewById(R.id.tvCurrentDownloadFolder)
        val btnChooseDownloadFolder = findViewById<Button>(R.id.btnChooseDownloadFolder)
        val btnResetDownloadFolder = findViewById<Button>(R.id.btnResetDownloadFolder)
        val switchAntiBlock = findViewById<SwitchCompat>(R.id.switchAntiBlock)
        val spinnerDoh = findViewById<Spinner>(R.id.spinnerDoh)
        val tvCurrentDnsInfo = findViewById<TextView>(R.id.tvCurrentDnsInfo)
        val layoutCustomDns = findViewById<LinearLayout>(R.id.layoutCustomDns)
        val etCustomDnsPrimary = findViewById<EditText>(R.id.etCustomDnsPrimary)
        val etCustomDnsSecondary = findViewById<EditText>(R.id.etCustomDnsSecondary)
        val etCustomDnsDohUrl = findViewById<EditText>(R.id.etCustomDnsDohUrl)
        val btnSaveCustomDns = findViewById<Button>(R.id.btnSaveCustomDns)
        val switchShields = findViewById<SwitchCompat>(R.id.switchShields)
        val btnCheckUpdate = findViewById<Button>(R.id.btnCheckUpdate)
        val btnClearData = findViewById<Button>(R.id.btnClearData)
        val layoutWebsiteLink = findViewById<View>(R.id.layoutWebsiteLink)
        val tvVersion = findViewById<TextView>(R.id.tvVersion)

        // 1. Background Playback Toggle
        val isBgPlayback = prefs.getBoolean("pref_background_playback", true)
        switchBgPlayback.isChecked = isBgPlayback
        switchBgPlayback.setOnCheckedChangeListener { _, isChecked ->
            prefs.edit().putBoolean("pref_background_playback", isChecked).apply()
            Toast.makeText(
                this,
                if (isChecked) "Putar di Latar Belakang AKTIF" else "Putar di Latar Belakang NONAKTIF",
                Toast.LENGTH_SHORT
            ).show()
        }

        // Open in New Tab Toggle
        val isOpenNewTab = prefs.getBoolean("pref_allow_open_new_tab", true)
        switchOpenNewTab.isChecked = isOpenNewTab
        switchOpenNewTab.setOnCheckedChangeListener { _, isChecked ->
            prefs.edit().putBoolean("pref_allow_open_new_tab", isChecked).apply()
            Toast.makeText(
                this,
                if (isChecked) "Buka Tautan di Tab Baru AKTIF" else "Buka Tautan di Tab Baru NONAKTIF",
                Toast.LENGTH_SHORT
            ).show()
        }

        // Default External Browser & External Media Player Spinners
        setupExternalAppSpinner(
            spinner = spinnerExternalBrowser,
            queryIntent = Intent(Intent.ACTION_VIEW, Uri.parse("https://example.com")).apply {
                addCategory(Intent.CATEGORY_BROWSABLE)
            },
            prefPkgKey = "pref_default_external_browser_pkg",
            prefNameKey = "pref_default_external_browser_name",
            toastLabel = "Browser eksternal default"
        )
        switchExternalBrowserIncognito.isChecked = prefs.getBoolean("pref_external_browser_incognito", false)
        switchExternalBrowserIncognito.setOnCheckedChangeListener { _, isChecked ->
            prefs.edit().putBoolean("pref_external_browser_incognito", isChecked).apply()
            Toast.makeText(
                this,
                if (isChecked) "Mode Samaran Browser Eksternal AKTIF" else "Mode Samaran Browser Eksternal NONAKTIF",
                Toast.LENGTH_SHORT
            ).show()
        }
        setupExternalAppSpinner(
            spinner = spinnerExternalPlayer,
            queryIntent = Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(Uri.parse("https://example.com/video.mp4"), "video/*")
            },
            prefPkgKey = "pref_default_external_player_pkg",
            prefNameKey = "pref_default_external_player_name",
            toastLabel = "Pemutar media eksternal default"
        )

        // Floating Video Buttons (Separate Toggles for Clean Player & Downloader)
        val isFloatingPlayEnabled = prefs.getBoolean("pref_floating_play_btn", true)
        val isFloatingDlEnabled = prefs.getBoolean("pref_floating_dl_btn", true)

        switchFloatingPlayBtn.isChecked = isFloatingPlayEnabled
        switchFloatingPlayBtn.setOnCheckedChangeListener { _, isChecked ->
            prefs.edit().putBoolean("pref_floating_play_btn", isChecked).apply()
            Toast.makeText(
                this,
                if (isChecked) "Tombol Putar Video AKTIF" else "Tombol Putar Video NONAKTIF",
                Toast.LENGTH_SHORT
            ).show()
        }

        switchFloatingDlBtn.isChecked = isFloatingDlEnabled
        switchFloatingDlBtn.setOnCheckedChangeListener { _, isChecked ->
            prefs.edit().putBoolean("pref_floating_dl_btn", isChecked).apply()
            Toast.makeText(
                this,
                if (isChecked) "Tombol Unduh Video AKTIF" else "Tombol Unduh Video NONAKTIF",
                Toast.LENGTH_SHORT
            ).show()
        }

        // 2. Download Folder Picker
        updateDownloadFolderUi()
        btnChooseDownloadFolder.setOnClickListener {
            val intent = Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).apply {
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION or Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION)
            }
            selectFolderLauncher.launch(intent)
        }

        btnResetDownloadFolder.setOnClickListener {
            prefs.edit()
                .remove("pref_custom_download_tree_uri")
                .remove("pref_custom_download_folder_name")
                .apply()
            updateDownloadFolderUi()
            Toast.makeText(this, "Folder unduhan dikembalikan ke Standar (Unduhan)", Toast.LENGTH_SHORT).show()
        }

        // 3. Anti-Blokir & DNS Manager
        switchAntiBlock.isChecked = AntiBlockEngine.isEnabled
        switchAntiBlock.setOnCheckedChangeListener { _, isChecked ->
            AntiBlockEngine.setEnabled(isChecked)
            Toast.makeText(this, if (isChecked) "Buka Blokir diaktifkan" else "Buka Blokir dinonaktifkan", Toast.LENGTH_SHORT).show()
        }

        fun updateDnsInfoUi() {
            val provider = AntiBlockEngine.currentProvider
            if (provider == AntiBlockEngine.DohProvider.CUSTOM) {
                layoutCustomDns.visibility = View.VISIBLE
                tvCurrentDnsInfo.text = "DNS Aktif: DNS Kustom (${AntiBlockEngine.customDnsPrimary}, ${AntiBlockEngine.customDnsSecondary})"
                etCustomDnsPrimary.setText(AntiBlockEngine.customDnsPrimary)
                etCustomDnsSecondary.setText(AntiBlockEngine.customDnsSecondary)
                etCustomDnsDohUrl.setText(AntiBlockEngine.customDnsDohUrl)
            } else {
                layoutCustomDns.visibility = View.GONE
                tvCurrentDnsInfo.text = "DNS Aktif: ${provider.displayName}"
            }
        }

        val providers = AntiBlockEngine.DohProvider.values()
        val adapter = ArrayAdapter(
            this,
            android.R.layout.simple_spinner_dropdown_item,
            providers.map { it.displayName }
        )
        spinnerDoh.adapter = adapter
        spinnerDoh.setSelection(providers.indexOf(AntiBlockEngine.currentProvider))
        updateDnsInfoUi()

        spinnerDoh.onItemSelectedListener = object : android.widget.AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: android.widget.AdapterView<*>?, view: android.view.View?, position: Int, id: Long) {
                val selected = providers[position]
                if (selected != AntiBlockEngine.currentProvider) {
                    AntiBlockEngine.setProvider(selected)
                    updateDnsInfoUi()
                    Toast.makeText(this@SettingsActivity, "Penyedia DNS: ${selected.displayName}", Toast.LENGTH_SHORT).show()
                }
            }
            override fun onNothingSelected(parent: android.widget.AdapterView<*>?) {}
        }

        btnSaveCustomDns.setOnClickListener {
            val pri = etCustomDnsPrimary.text.toString().trim()
            val sec = etCustomDnsSecondary.text.toString().trim()
            val doh = etCustomDnsDohUrl.text.toString().trim()
            if (pri.isEmpty()) {
                Toast.makeText(this, "Masukkan alamat IP DNS Primer (misal: 8.8.8.8)", Toast.LENGTH_SHORT).show()
                return@setOnClickListener
            }
            AntiBlockEngine.setCustomDns(pri, sec, doh)
            updateDnsInfoUi()
            Toast.makeText(this, "✅ DNS Kustom berhasil disimpan & diterapkan!", Toast.LENGTH_SHORT).show()
        }

        // 4. Shields
        switchShields.isChecked = ShieldsEngine.isEnabled
        switchShields.setOnCheckedChangeListener { _, isChecked ->
            ShieldsEngine.setEnabled(isChecked)
            Toast.makeText(this, if (isChecked) "Shields diaktifkan" else "Shields dinonaktifkan", Toast.LENGTH_SHORT).show()
        }

        // 5. Check Update Button
        btnCheckUpdate.setOnClickListener {
            Toast.makeText(this, "Memeriksa pembaruan di server adenix.biz.id...", Toast.LENGTH_SHORT).show()
            AppUpdateManager.checkUpdate(this, isManual = true)
        }

        // 6. Clear Data
        btnClearData.setOnClickListener {
            CookieManager.getInstance().removeAllCookies(null)
            WebStorage.getInstance().deleteAllData()
            Toast.makeText(this, "Cache dan Kuki berhasil dibersihkan!", Toast.LENGTH_SHORT).show()
        }

        // 7. Developer Website link
        layoutWebsiteLink.setOnClickListener {
            val intent = Intent(Intent.ACTION_VIEW, Uri.parse("https://adenix.biz.id"))
            startActivity(intent)
        }

        // Version display
        tvVersion.text = "Adenix Browser Mobile v${BuildConfig.VERSION_NAME} (Official Release)"
    }

    private fun setupExternalAppSpinner(
        spinner: Spinner,
        queryIntent: Intent,
        prefPkgKey: String,
        prefNameKey: String,
        toastLabel: String
    ) {
        val prefs = ProfileManager.getProfilePrefs(this)
        val flags = if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.M) {
            android.content.pm.PackageManager.MATCH_ALL
        } else 0
        val installed = try {
            packageManager.queryIntentActivities(queryIntent, flags)
                .filter { it.activityInfo.packageName != packageName }
                .distinctBy { it.activityInfo.packageName }
                .map { ri ->
                    val label = try { ri.loadLabel(packageManager).toString().trim() } catch (_: Exception) { ri.activityInfo.packageName }
                    ri.activityInfo.packageName to label.ifBlank { ri.activityInfo.packageName }
                }
                .sortedBy { it.second.lowercase() }
        } catch (_: Exception) {
            emptyList()
        }

        val pkgs = mutableListOf("")
        val labels = mutableListOf("Selalu Tanya (Tampilkan Pilihan)")
        installed.forEach { (pkg, label) ->
            pkgs.add(pkg)
            labels.add(label)
        }

        val savedPkg = prefs.getString(prefPkgKey, "") ?: ""
        var selectedIdx = pkgs.indexOf(savedPkg)
        if (selectedIdx < 0) selectedIdx = 0

        val adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, labels)
        spinner.adapter = adapter
        spinner.setSelection(selectedIdx, false)

        spinner.onItemSelectedListener = object : android.widget.AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: android.widget.AdapterView<*>?, view: View?, position: Int, id: Long) {
                val chosenPkg = pkgs[position]
                val chosenName = if (chosenPkg.isEmpty()) "" else labels[position]
                val prev = prefs.getString(prefPkgKey, "") ?: ""
                if (chosenPkg != prev) {
                    prefs.edit()
                        .putString(prefPkgKey, chosenPkg)
                        .putString(prefNameKey, chosenName)
                        .apply()
                    val msg = if (chosenPkg.isEmpty()) {
                        "$toastLabel: Selalu Tanya"
                    } else {
                        "$toastLabel: $chosenName"
                    }
                    Toast.makeText(this@SettingsActivity, msg, Toast.LENGTH_SHORT).show()
                }
            }
            override fun onNothingSelected(parent: android.widget.AdapterView<*>?) {}
        }
    }

    private fun updateDownloadFolderUi() {
        val prefs = ProfileManager.getProfilePrefs(this)
        val folderName = prefs.getString("pref_custom_download_folder_name", null)
        val treeUriStr = prefs.getString("pref_custom_download_tree_uri", null)

        if (!treeUriStr.isNullOrEmpty() && !folderName.isNullOrEmpty()) {
            tvCurrentDownloadFolder.text = getString(R.string.folder_custom_desc, folderName)
            tvCurrentDownloadFolder.setTextColor(0xFF38BDF8.toInt())
        } else {
            tvCurrentDownloadFolder.text = getString(R.string.folder_default_desc)
            tvCurrentDownloadFolder.setTextColor(0xFF94A3B8.toInt())
        }
    }
}
