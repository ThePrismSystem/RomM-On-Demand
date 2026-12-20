// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import android.content.Context
import android.net.Uri

/** What an address of [RomMFilesProvider] stands for. */
sealed interface RomMFileAddress {
    data class Game(val fileId: Long) : RomMFileAddress

    /** The folder with all games. */
    data object Folder : RomMFileAddress

    /** What is in [Folder]. */
    data object Children : RomMFileAddress

    companion object {
        /** The document ID of [Folder]. */
        const val FOLDER_ID = "games"

        private const val TREE = "tree"
        private const val DOCUMENT = "document"
        private const val CHILDREN = "children"
        private const val AUTHORITY_SUFFIX = ".romm"

        internal fun authority(context: Context) = context.packageName + AUTHORITY_SUFFIX

        fun uriOf(context: Context, file: RomMFile): Uri = Uri.Builder().scheme("content").authority(authority(context))
            .appendPath(file.fileId.toString()).appendPath(file.filename).build()

        /** The address of the game at a `romm://` path, whatever the name in it. */
        fun uriOf(context: Context, path: String): Uri? = RomMPaths.fileId(path)?.let { fileId ->
            Uri.Builder().scheme("content").authority(authority(context))
                .appendPath(fileId.toString()).appendPath(path.substringAfterLast('/')).build()
        }

        /** The folder with all games, for an emulator that searches folders of Android's document system. */
        fun folderUri(context: Context): Uri =
            Uri.Builder().scheme("content").authority(authority(context)).appendPath(TREE).appendPath(FOLDER_ID).build()

        fun documentId(file: RomMFile) = "${file.fileId}/${file.filename}"

        /**
         * Whether an address that ends in [name] is [file]'s. The name may be an old one, but some emulators
         * also look for files beside a game, which have its name and another ending.
         */
        fun fits(file: RomMFile, name: String) =
            name == file.fileId.toString() || extensionOf(name).equals(extensionOf(file.filename), ignoreCase = true)

        private fun extensionOf(name: String) = name.substringAfterLast('.', "")

        /** Reads a `romm://` path, or an address of the provider. */
        fun of(uri: Uri): RomMFileAddress? = when {
            uri.scheme == "romm" -> RomMPaths.fileId(uri.toString())?.let(::Game)
            uri.authority?.endsWith(AUTHORITY_SUFFIX) == true -> of(uri.pathSegments)
            else -> null
        }

        fun of(segments: List<String>): RomMFileAddress? = when {
            segments.firstOrNull() == TREE && segments.size == 2 -> Folder
            segments.firstOrNull() == TREE && segments.getOrNull(2) == DOCUMENT -> ofDocument(segments.drop(3))
            segments.firstOrNull() == DOCUMENT -> ofDocument(segments.drop(1))
            else -> game(segments.firstOrNull())
        }

        private fun ofDocument(segments: List<String>): RomMFileAddress? = when {
            segments == listOf(FOLDER_ID) -> Folder
            segments == listOf(FOLDER_ID, CHILDREN) -> Children
            else -> game(segments.singleOrNull()?.substringBefore('/'))
        }

        private fun game(fileId: String?) = fileId?.toLongOrNull()?.let(::Game)
    }
}
