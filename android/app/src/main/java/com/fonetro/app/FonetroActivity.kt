package com.fonetro.app

import android.app.Activity
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.net.Uri
import android.os.Bundle
import android.provider.OpenableColumns
import android.util.Log
import android.view.WindowInsets
import org.libsdl.app.SDLActivity
import java.io.File
import java.io.FileOutputStream

/**
 * Thin Android shell (T2.1/T2.2): SDL3's Java glue starts the native thread and
 * calls the exported SDL_main() from libfonetro.so. The C++ host owns the game
 * loop, ImGui UI and libretro core loading. Kotlin only bridges SAF selection
 * and copying into app-private files/imported/<hash>/<name>.
 */
class FonetroActivity : SDLActivity() {
    companion object {
        private const val REQUEST_IMPORT = 1001
        private const val TAG = "FonetroImport"

        @JvmStatic
        external fun nativeOnGamesImported(count: Int)

        @JvmStatic
        external fun nativeOnImeInsetsChanged(bottomPx: Int)
    }

    override fun getLibraries(): Array<String> = arrayOf("SDL3", "fonetro")

    override fun getMainSharedObject(): String =
        "${applicationInfo.nativeLibraryDir}/libfonetro.so"

    // nativeLibraryDir is read-only (W^X compliant) and contains all bundled
    // lib*_libretro.so cores; filesDir holds library.json, config, covers, saves.
    // Debug builds also emit a once-per-second [perf] fps summary (T2.4 device
    // tuning); release builds stay quiet.
    override fun getArguments(): Array<String> {
        val args = mutableListOf(
            "--cores-dir", applicationInfo.nativeLibraryDir,
            "--data", filesDir.absolutePath,
        )
        if ((applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE) != 0) {
            args.add("--perf-log")
            // Debug-only device-test hook: launch a session directly, e.g.
            // `adb shell am start -n com.fonetro.app/.FonetroActivity \
            //   --es fonetro_core lifecycle --es fonetro_content <abs path>`
            intent?.getStringExtra("fonetro_core")?.takeIf { it.isNotBlank() }?.let {
                args.add("--core")
                args.add(it)
            }
            intent?.getStringExtra("fonetro_content")?.takeIf { it.isNotBlank() }?.let {
                args.add("--content")
                args.add(it)
            }
        }
        return args.toTypedArray()
    }

    @Suppress("DEPRECATION")
    override fun onCreate(savedInstanceState: Bundle?) {
        // Core metadata cannot live in the read-only nativeLibraryDir next to
        // the bundled .so, so copy bundled *.info from APK assets into
        // files/core-info/ before the native thread discovers cores.
        try {
            copyAssetTree("cores", File(filesDir, "core-info"))
        } catch (e: Exception) {
            Log.w(TAG, "bundled core metadata copy failed", e)
        }
        super.onCreate(savedInstanceState)
        installImeInsetsListener()
        // "Share to Fonetro" (ACTION_SEND): the host's startup directory scan
        // picks up files written here, so no JNI callback is needed pre-init.
        when (intent?.action) {
            Intent.ACTION_SEND ->
                intent.getParcelableExtra<Uri>(Intent.EXTRA_STREAM)?.let {
                    Log.i(TAG, "shared ${importUris(listOf(it))} game(s)")
                }
            Intent.ACTION_SEND_MULTIPLE ->
                intent.getParcelableArrayListExtra<Uri>(Intent.EXTRA_STREAM)?.let {
                    Log.i(TAG, "shared ${importUris(it)} game(s)")
                }
        }
    }

    /**
     * SDL's SDLSurface only forwards system-bar/cutout insets to native code and
     * omits the IME (soft keyboard) inset. Chain its listener so the host also
     * receives the keyboard height and can lift the bottom search bar above the
     * keyboard, like a regular Android input field.
     */
    private fun installImeInsetsListener() {
        val decor = window?.decorView ?: return
        decor.setOnApplyWindowInsetsListener { v, insets ->
            val imeBottom = insets.getInsets(WindowInsets.Type.ime()).bottom
            nativeOnImeInsetsChanged(imeBottom)
            // Forward to the normal ViewGroup dispatch so SDLSurface's own
            // listener still receives system-bar/cutout/keyboard state.
            v.onApplyWindowInsets(insets)
        }
        decor.requestApplyInsets()
    }

    /** Recursively copies an APK asset directory (e.g. bundled core *.info). */
    private fun copyAssetTree(assetPath: String, target: File) {
        val children = assets.list(assetPath) ?: return
        if (children.isEmpty()) {
            target.parentFile?.mkdirs()
            assets.open(assetPath).use { input ->
                FileOutputStream(target).use { output -> input.copyTo(output) }
            }
            return
        }
        target.mkdirs()
        for (child in children) {
            copyAssetTree("$assetPath/$child", File(target, child))
        }
    }

    /** Called from libfonetro.so (SDL main thread) on ADD GAME / RESCAN. */
    fun requestGameImport() {
        val picker = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
            putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
        }
        @Suppress("DEPRECATION")
        startActivityForResult(picker, REQUEST_IMPORT)
    }

    @Suppress("DEPRECATION")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode != REQUEST_IMPORT || resultCode != Activity.RESULT_OK || data == null) {
            return
        }
        val uris = mutableListOf<Uri>()
        data.clipData?.let { clip ->
            for (i in 0 until clip.itemCount) uris.add(clip.getItemAt(i).uri)
        }
        if (uris.isEmpty()) data.data?.let { uris.add(it) }
        nativeOnGamesImported(importUris(uris))
    }

    private fun importUris(uris: List<Uri>): Int {
        val importedDir = File(filesDir, "imported")
        var count = 0
        for (uri in uris) {
            try {
                contentResolver.openInputStream(uri)?.use { input ->
                    if (FonetroImport.importStream(input, importedDir, displayName(uri)) != null) {
                        count++
                    }
                }
            } catch (e: Exception) {
                Log.w(TAG, "import failed: $uri", e)
            }
        }
        return count
    }

    private fun displayName(uri: Uri): String? {
        contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
            ?.use { cursor ->
                val idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                if (idx >= 0 && cursor.moveToFirst()) return cursor.getString(idx)
            }
        return uri.lastPathSegment
    }
}
