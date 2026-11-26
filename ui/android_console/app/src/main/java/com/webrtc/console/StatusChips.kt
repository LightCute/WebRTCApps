package com.webrtc.console

/**
 * 顶部会话栏的胶囊文案（与 PC 的 session_bar.cpp 完全一致）：
 *   信令 #id / 信令 未登录 / 信令 –
 *   DC open / DC –
 *   视频 on/off、音频 on/off、扬声 on/静音
 * 纯函数，便于 JVM 单测；颜色只给语义（Tone），由 View 映射具体色值。
 */
object StatusChips {
    enum class Tone { GREEN, YELLOW, GREY }

    data class Chip(val text: String, val tone: Tone)

    const val GREEN = "#3FB950"
    const val YELLOW = "#D29922"
    const val GREY = "#8B98A5"

    fun color(tone: Tone): String = when (tone) {
        Tone.GREEN -> GREEN
        Tone.YELLOW -> YELLOW
        Tone.GREY -> GREY
    }

    fun signaling(socketConnected: Boolean, signedIn: Boolean,
                  myId: Int): Chip = when {
        !socketConnected -> Chip("信令 –", Tone.GREY)
        signedIn -> Chip("信令 #$myId", Tone.GREEN)
        else -> Chip("信令 未登录", Tone.YELLOW)
    }

    fun dc(open: Boolean): Chip =
        if (open) Chip("DC open", Tone.GREEN) else Chip("DC –", Tone.GREY)

    fun video(on: Boolean): Chip =
        if (on) Chip("视频 on", Tone.GREEN) else Chip("视频 off", Tone.GREY)

    fun audio(on: Boolean): Chip =
        if (on) Chip("音频 on", Tone.GREEN) else Chip("音频 off", Tone.GREY)

    fun speaker(muted: Boolean): Chip =
        if (muted) Chip("扬声 静音", Tone.YELLOW)
        else Chip("扬声 on", Tone.GREEN)

    fun all(state: AppState): List<Chip> {
        val connected = state.signaling == "connecting" ||
            state.signaling == "signed_in"
        return listOf(
            signaling(connected, state.signaling == "signed_in", state.myId),
            dc(state.dcState == "open"),
            video(state.localVideoOn),
            audio(state.localAudioOn),
            speaker(state.speakerMuted)
        )
    }
}
