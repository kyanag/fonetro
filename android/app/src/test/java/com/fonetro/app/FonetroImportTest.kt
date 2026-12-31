package com.fonetro.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.ByteArrayInputStream
import java.io.File

class FonetroImportTest {
    @get:Rule
    val temp = TemporaryFolder()

    @Test
    fun sanitizeNameRemovesTraversalAndKeepsUnicode() {
        assertEquals("tetris.mrp", FonetroImport.sanitizeName("tetris.mrp"))
        assertEquals("tetris.mrp", FonetroImport.sanitizeName("../../sdcard/games/tetris.mrp"))
        assertEquals("tetris.mrp", FonetroImport.sanitizeName("C:\\games\\tetris.mrp"))
        assertEquals("俄罗斯方块.jar", FonetroImport.sanitizeName("俄罗斯方块.jar"))
        assertEquals("game", FonetroImport.sanitizeName(null))
        assertEquals("game", FonetroImport.sanitizeName("   "))
        assertEquals("game", FonetroImport.sanitizeName(".."))
        assertEquals(128, FonetroImport.sanitizeName("a".repeat(300)).length)
    }

    @Test
    fun copyAndHashMatchesHostFnv1a64() {
        // Values match GameLibrary::hash_content (FNV-1a 64-bit, lowercase hex).
        val cases = mapOf(
            "" to "cbf29ce484222325",
            "abc" to "e71fa2190541574b",
            "hello" to "a430d84680aabd0b",
        )
        for ((text, expected) in cases) {
            val out = File(temp.root, "hash-${text.length}.bin")
            val hash = FonetroImport.copyAndHash(ByteArrayInputStream(text.toByteArray()), out)
            assertEquals(expected, hash)
            assertEquals(text.toByteArray().size.toLong(), out.length())
        }
    }

    @Test
    fun importStreamLandsInHashDirectory() {
        val importedDir = temp.newFolder("imported")
        val dest = FonetroImport.importStream(
            ByteArrayInputStream("abc".toByteArray()), importedDir, "../tetris.mrp"
        )
        assertEquals("tetris.mrp", dest?.name)
        assertEquals("e71fa2190541574b", dest?.parentFile?.name)
        assertEquals("abc", dest?.readText())
        assertEquals(1, importedDir.listFiles()?.size)

        // Re-importing the same content is idempotent (same destination).
        val again = FonetroImport.importStream(
            ByteArrayInputStream("abc".toByteArray()), importedDir, "tetris.mrp"
        )
        assertEquals(dest?.absolutePath, again?.absolutePath)

        // Partial temp files are not left behind on failure.
        assertNull(FonetroImport.importStream(
            object : ByteArrayInputStream(ByteArray(0)) {
                override fun read(b: ByteArray, off: Int, len: Int): Int =
                    throw java.io.IOException("broken stream")
            }, importedDir, "bad.mrp"
        ))
        assertTrue(importedDir.listFiles()?.none { it.isFile } == true)
    }
}
