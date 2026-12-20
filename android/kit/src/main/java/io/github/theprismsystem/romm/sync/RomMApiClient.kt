// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import kotlinx.serialization.builtins.ListSerializer
import kotlinx.serialization.json.Json
import io.github.theprismsystem.romm.RemotePlatform
import io.github.theprismsystem.romm.RomMCoverPaths
import io.github.theprismsystem.romm.RomMCredentials
import java.io.FilterInputStream
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder
import java.util.Base64
import java.util.UUID

/** The parts of RomM's REST API that the kit uses itself, authenticated with HTTP Basic. */
class RomMApiClient(private val credentials: RomMCredentials) {
    private val base = credentials.server.trimEnd('/')
    private val json = Json { ignoreUnknownKeys = true }
    private val assetList = ListSerializer(RemoteAsset.serializer())
    private val authorization = "Basic " + Base64.getEncoder().encodeToString(
        "${credentials.username}:${credentials.password}".toByteArray(Charsets.UTF_8)
    )

    fun listPlatforms(): List<RemotePlatform> =
        json.decodeFromString(ListSerializer(RemotePlatform.serializer()), String(request("GET", "/api/platforms")))

    /** The cover path of every ROM on [platformIds] that has a cover, by ROM id. */
    fun listCovers(platformIds: List<Long>): Map<Long, String> {
        if (platformIds.isEmpty()) return emptyMap()
        val platforms = platformIds.joinToString("") { "&platform_ids=$it" }
        val covers = HashMap<Long, String>()
        var offset = 0
        while (true) {
            val page = RomMCoverPaths.coversOnPage(String(request(
                "GET",
                "/api/roms?limit=$COVER_PAGE_SIZE&offset=$offset&with_files=false&with_char_index=false" +
                    "&with_filter_values=false&with_rom_id_index=false&with_total=true$platforms"
            )))
            covers.putAll(page.covers)
            offset += page.items
            if (page.items == 0 || offset >= page.total) return covers
        }
    }

    /** Where one ROM's cover is on the server; null if it has none. */
    fun coverPath(romId: Long): String? =
        RomMCoverPaths.coverOfRom(String(request("GET", "/api/roms/$romId/simple")))

    fun downloadCover(coverPath: String): ByteArray = request("GET", RomMCoverPaths.encode(coverPath))

    fun listSaves(romId: Long): List<RemoteAsset> =
        json.decodeFromString(assetList, String(request("GET", "/api/saves?rom_id=$romId&slot=$SLOT")))

    fun listStates(romId: Long): List<RemoteAsset> =
        json.decodeFromString(assetList, String(request("GET", "/api/states?rom_id=$romId")))

    fun downloadSave(id: Long): ByteArray = request("GET", "/api/saves/$id/content")

    fun downloadState(id: Long): ByteArray = request("GET", "/api/states/$id/content")

    fun uploadSave(romId: Long, fileName: String, content: ByteArray): RemoteAsset =
        upload("/api/saves?rom_id=$romId&emulator=${RemoteSelection.emulator}&slot=$SLOT", "saveFile", fileName, content)

    fun uploadState(romId: Long, fileName: String, content: ByteArray): RemoteAsset =
        upload("/api/states?rom_id=$romId&emulator=${RemoteSelection.emulator}", "stateFile", fileName, content)

    /** A file's content from [offset] on. Closing it ends the download. */
    fun openFile(fileId: Long, fileName: String, offset: Long): InputStream {
        val path = "/api/roms/$fileId/files/content/" + URLEncoder.encode(fileName, "UTF-8").replace("+", "%20")
        val connection = connect("GET", path)
        try {
            connection.setRequestProperty("Accept-Encoding", "identity")
            connection.setRequestProperty("Range", "bytes=$offset-")
            check(connection, "GET", path)
            if (connection.responseCode != HttpURLConnection.HTTP_PARTIAL && offset > 0) {
                throw IOException("The server can't continue a download")
            }
            return object : FilterInputStream(connection.inputStream) {
                override fun close() = connection.disconnect()
            }
        } catch (e: IOException) {
            connection.disconnect()
            throw e
        }
    }

    private fun upload(path: String, field: String, fileName: String, content: ByteArray): RemoteAsset {
        val boundary = "romm-" + UUID.randomUUID()
        val safeName = fileName.replace("\"", "'").replace("\r", "").replace("\n", "")
        val head = "--$boundary\r\n" +
            "Content-Disposition: form-data; name=\"$field\"; filename=\"$safeName\"\r\n" +
            "Content-Type: application/octet-stream\r\n\r\n"
        val tail = "\r\n--$boundary--\r\n"
        val body = head.toByteArray(Charsets.UTF_8) + content + tail.toByteArray(Charsets.UTF_8)
        val response = request("POST", path, body, "multipart/form-data; boundary=$boundary")
        return json.decodeFromString(RemoteAsset.serializer(), String(response))
    }

    private fun request(method: String, path: String, body: ByteArray? = null, contentType: String? = null): ByteArray {
        val connection = connect(method, path)
        try {
            if (body != null) {
                connection.doOutput = true
                connection.setRequestProperty("Content-Type", contentType)
                connection.setFixedLengthStreamingMode(body.size)
                connection.outputStream.use { it.write(body) }
            }
            check(connection, method, path)
            return connection.inputStream.use { it.readBytes() }
        } finally {
            connection.disconnect()
        }
    }

    private fun connect(method: String, path: String): HttpURLConnection =
        (URL(base + path).openConnection() as HttpURLConnection).apply {
            requestMethod = method
            connectTimeout = CONNECT_TIMEOUT_MS
            readTimeout = READ_TIMEOUT_MS
            instanceFollowRedirects = false
            setRequestProperty("Authorization", authorization)
            setRequestProperty("Accept", "application/json, */*")
        }

    private fun check(connection: HttpURLConnection, method: String, path: String) {
        val code = connection.responseCode
        if (code in 200..299) return
        val detail = connection.errorStream?.use { String(it.readBytes()) }?.take(MAX_ERROR_CHARS) ?: ""
        throw RomMHttpException(code, "$method ${path.substringBefore('?')}: HTTP $code $detail")
    }

    companion object {
        const val SLOT = "autosave"
        private const val COVER_PAGE_SIZE = 100
        private const val CONNECT_TIMEOUT_MS = 8_000
        private const val READ_TIMEOUT_MS = 60_000
        private const val MAX_ERROR_CHARS = 200
    }
}

class RomMHttpException(val code: Int, message: String) : IOException(message)
