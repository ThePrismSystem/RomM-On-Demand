// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File

class TraceFilesTest {
    @get:Rule val folder = TemporaryFolder()

    private val second = 1_000L

    @Test fun `creates the folder and names files by time`() {
        val dir = File(folder.root, "RomM/traces")
        val first = TraceFiles.next(dir, 0)
        val later = TraceFiles.next(dir, 90 * second)
        assertTrue(dir.isDirectory)
        assertEquals(dir, first.parentFile)
        assertTrue(first.name < later.name)
        assertTrue(first.name.matches(Regex("""\d{8}-\d{6}\.rmtr""")))
    }

    @Test fun `keeps the last ten recordings and nothing else of ours`() {
        val dir = folder.newFolder("traces")
        val other = File(dir, "notes.txt").apply { writeText("mine") }
        val made = (0 until 12).map { i -> TraceFiles.next(dir, i * 60 * second).apply { writeText("x") } }
        assertEquals(made.takeLast(10).toSet(), dir.listFiles()!!.filter { it != other }.toSet())
        assertFalse(made.first().exists())
        assertTrue(other.exists())
    }
}
