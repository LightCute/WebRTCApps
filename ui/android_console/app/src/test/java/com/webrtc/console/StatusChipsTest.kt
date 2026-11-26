package com.webrtc.console

import org.junit.Assert.assertEquals
import org.junit.Test

class StatusChipsTest {
    @Test
    fun signalingStates() {
        assertEquals(StatusChips.Chip("信令 –", StatusChips.Tone.GREY),
            StatusChips.signaling(false, false, -1))
        assertEquals(StatusChips.Chip("信令 未登录", StatusChips.Tone.YELLOW),
            StatusChips.signaling(true, false, -1))
        assertEquals(StatusChips.Chip("信令 #12", StatusChips.Tone.GREEN),
            StatusChips.signaling(true, true, 12))
    }

    @Test
    fun dcAndMediaStates() {
        assertEquals("DC open", StatusChips.dc(true).text)
        assertEquals("DC –", StatusChips.dc(false).text)
        assertEquals("视频 on", StatusChips.video(true).text)
        assertEquals("视频 off", StatusChips.video(false).text)
        assertEquals("音频 on", StatusChips.audio(true).text)
        assertEquals("音频 off", StatusChips.audio(false).text)
    }

    @Test
    fun speakerStates() {
        assertEquals(StatusChips.Chip("扬声 静音", StatusChips.Tone.YELLOW),
            StatusChips.speaker(true))
        assertEquals(StatusChips.Chip("扬声 on", StatusChips.Tone.GREEN),
            StatusChips.speaker(false))
    }

    @Test
    fun toneColorsMatchPc() {
        assertEquals("#3FB950", StatusChips.color(StatusChips.Tone.GREEN))
        assertEquals("#D29922", StatusChips.color(StatusChips.Tone.YELLOW))
        assertEquals("#8B98A5", StatusChips.color(StatusChips.Tone.GREY))
    }
}
