package com.webrtc.console

/** 档位标准化：常用 480p/720p/1080p 优先，其余按面积降序。 */
object ProfileUtil {
    fun labelOf(width: Int, height: Int): String = when {
        width == 1280 && height == 720 -> "720p"
        (width == 720 && height == 480) || (width == 640 && height == 480) -> "480p"
        width == 1920 && height == 1080 -> "1080p"
        width == 640 && height == 360 -> "360p"
        width >= 3840 || height >= 2160 -> "4K"
        else -> ""
    }

    private fun rank(width: Int, height: Int): Int = when (labelOf(width, height)) {
        "480p" -> 0
        "720p" -> 1
        "1080p" -> 2
        "360p" -> 3
        "4K" -> 4
        else -> 5
    }

    fun decorate(p: RemoteProfile): RemoteProfile =
        p.copy(label = labelOf(p.width, p.height))

    fun standardize(list: List<RemoteProfile>): List<RemoteProfile> {
        val seen = LinkedHashSet<String>()
        val out = ArrayList<RemoteProfile>()
        for (p in list) {
            val key = "${p.width}x${p.height}@${p.fps}"
            if (!seen.add(key)) continue
            out.add(decorate(p))
        }
        return out.sortedWith(compareBy<RemoteProfile>(
            { rank(it.width, it.height) },
            { -(it.width.toLong() * it.height) },
            { -it.fps }))
    }
}
