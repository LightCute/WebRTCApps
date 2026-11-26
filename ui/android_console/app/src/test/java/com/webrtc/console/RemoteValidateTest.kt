package com.webrtc.console

import org.json.JSONObject
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

class RemoteValidateTest {
    @Test
    fun validOpsPass() {
        assertNull(RemoteProtocol.validate("video.on", null))
        assertNull(RemoteProtocol.validate("video.device",
            JSONObject().put("id", "v4l2:usb")))
        assertNull(RemoteProtocol.validate("video.profile",
            JSONObject().put("width", 1280).put("height", 720).put("fps", 30)))
        assertNull(RemoteProtocol.validate("video.bitrate",
            JSONObject().put("kbps", 2000)))
        assertNull(RemoteProtocol.validate("video.framerate",
            JSONObject().put("fps", 60)))
        assertNull(RemoteProtocol.validate("video.degradation",
            JSONObject().put("mode", "maintain_resolution")))
        assertNull(RemoteProtocol.validate("audio.volume",
            JSONObject().put("percent", 80)))
        assertNull(RemoteProtocol.validate("audio.speaker_mute",
            JSONObject().put("on", true)))
        assertNull(RemoteProtocol.validate("audio.processing",
            JSONObject().put("flag", "ns").put("on", true)))
    }

    @Test
    fun invalidOpsRejected() {
        assertNotNull(RemoteProtocol.validate("video.device", null))
        assertNotNull(RemoteProtocol.validate("video.profile",
            JSONObject().put("width", 0).put("height", 720).put("fps", 30)))
        assertNotNull(RemoteProtocol.validate("video.framerate",
            JSONObject().put("fps", 121)))
        assertNotNull(RemoteProtocol.validate("video.degradation",
            JSONObject().put("mode", "fast")))
        assertNotNull(RemoteProtocol.validate("audio.volume",
            JSONObject().put("percent", 101)))
        assertNotNull(RemoteProtocol.validate("audio.mic_mute",
            JSONObject().put("on", "yes")))
        assertNotNull(RemoteProtocol.validate("audio.processing",
            JSONObject().put("flag", "x").put("on", true)))
        assertNotNull(RemoteProtocol.validate("bogus.op", null))
    }
}
