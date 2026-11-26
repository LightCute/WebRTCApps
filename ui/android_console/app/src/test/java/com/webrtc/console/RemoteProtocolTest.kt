package com.webrtc.console

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class RemoteProtocolTest {
    @Test
    fun requestEnvelopeMatchesPcProtocol() {
        val rc = RemoteProtocol.parseEnvelope(
            RemoteProtocol.request(1, "video.on"))
        assertNotNull(rc)
        assertEquals(1, rc!!.getInt("v"))
        assertEquals(1, rc.getInt("id"))
        assertEquals("video.on", rc.getString("op"))
        assertFalse(rc.has("params"))
    }

    @Test
    fun requestWithParamsKeepsParams() {
        val rc = RemoteProtocol.parseEnvelope(
            RemoteProtocol.request(2, "video.profile",
                JSONObject().put("w", 1280).put("h", 720).put("fps", 30)))
        assertEquals(1280, rc!!.getJSONObject("params").getInt("w"))
    }

    @Test
    fun parseResponseAndEvent() {
        val resp = RemoteProtocol.parseEnvelope(
            "{\"rc\":{\"v\":1,\"id\":3,\"ok\":true}}")
        assertNotNull(resp)
        assertTrue(RemoteProtocol.isResponse(resp!!))
        assertTrue(resp.getBoolean("ok"))

        val ev = RemoteProtocol.parseEnvelope(
            "{\"rc\":{\"v\":1,\"ev\":\"state\",\"status\":{\"video\":true}}}")
        assertNotNull(ev)
        assertTrue(RemoteProtocol.isEvent(ev!!))
    }

    @Test
    fun ignoresNonRcText() {
        assertNull(RemoteProtocol.parseEnvelope("hello"))
        assertNull(RemoteProtocol.parseEnvelope("{\"foo\":1}"))
        assertNull(RemoteProtocol.parseEnvelope("not json"))
    }
}
