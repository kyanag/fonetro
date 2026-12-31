package com.fonetro.app

import java.io.File
import java.io.InputStream

/**
 * Pure SAF-import helpers (T2.2). No Android framework dependency so the
 * hashing and filename sanitization can be unit-tested on the JVM.
 */
object FonetroImport {
    private const val OFFSET_BASIS = 14695981039346656037UL
    private const val PRIME = 1099511628211UL

    /** Strips path separators and traversal; keeps Unicode display names. */
    fun sanitizeName(raw: String?): String {
        if (raw.isNullOrBlank()) return "game"
        val leaf = raw.substringAfterLast('/').substringAfterLast('\\')
            .replace('\u0000', '_')
            .trim()
            .trimStart('.')
        val safe = leaf.filter { it != '/' && it != '\\' && it.code >= 0x20 }
            .take(128)
        return if (safe.isEmpty() || safe == "." || safe == "..") "game" else safe
    }

    /**
     * Streams [input] into [out] and returns FNV-1a 64-bit hex matching
     * GameLibrary::hash_content (lowercase, 16 digits).
     */
    fun copyAndHash(input: InputStream, out: File): String {
        var hash = OFFSET_BASIS
        val buffer = ByteArray(8192)
        out.outputStream().use { output ->
            while (true) {
                val n = input.read(buffer)
                if (n <= 0) break
                output.write(buffer, 0, n)
                for (i in 0 until n) {
                    hash = (hash xor (buffer[i].toInt() and 0xff).toULong()) * PRIME
                }
            }
        }
        return hash.toString(16).padStart(16, '0')
    }

    /**
     * Imports one stream to <importedDir>/<hash>/<safeName> via a temp file in
     * importedDir, then atomically renames it. Returns null on failure.
     */
    fun importStream(input: InputStream, importedDir: File, rawName: String?): File? {
        if (!importedDir.exists() && !importedDir.mkdirs()) return null
        val temp = File.createTempFile("fonetro-import-", ".tmp", importedDir)
        return try {
            val hash = copyAndHash(input, temp)
            val destDir = File(importedDir, hash)
            if (!destDir.exists() && !destDir.mkdirs()) null
            else {
                val dest = File(destDir, sanitizeName(rawName))
                if (dest.exists() || temp.renameTo(dest)) dest else null
            }
        } catch (_: Exception) {
            null
        } finally {
            temp.delete()
        }
    }
}
