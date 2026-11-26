package com.webrtc.console

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class SignalingMessagesTest {
    @Test
    fun registerMessageHasTypeAndName() {
        val j = JSONObject(SignalingMessages.register("android_min"))
        assertEquals("register", j.getString("type"))
        assertEquals("android_min", j.getString("name"))
    }

    @Test
    fun callMessageCarriesSdp() {
        val j = JSONObject(SignalingMessages.call(3, "v=0\r\n"))
        assertEquals("call", j.getString("type"))
        assertEquals(3, j.getInt("to"))
        assertEquals("v=0\r\n", j.getString("sdp"))
    }

    @Test
    fun candidateMessageHasMidAndIndex() {
        val j = JSONObject(
            SignalingMessages.candidate(3, "cand", "0", 0))
        assertEquals("candidate", j.getString("type"))
        assertEquals("0", j.getString("sdpMid"))
        assertEquals(0, j.getInt("sdpMLineIndex"))
    }

    @Test
    fun parseWelcome() {
        val ev = SignalingMessages.parse("{\"type\":\"welcome\",\"id\":12}")
        assertEquals(SignalEvent.Welcome(12), ev)
    }

    @Test
    fun parseRoster() {
        val ev = SignalingMessages.parse(
            "{\"type\":\"roster\",\"peers\":[" +
                "{\"id\":3,\"name\":\"board\",\"state\":\"idle\"}," +
                "{\"id\":4,\"name\":\"pc\",\"state\":\"busy\"}]}"
        ) as SignalEvent.Roster
        assertEquals(2, ev.peers.size)
        assertEquals(RosterPeer(3, "board", "idle"), ev.peers[0])
        assertEquals("busy", ev.peers[1].state)
    }

    @Test
    fun parseCallAndReoffer() {
        val call = SignalingMessages.parse(
            "{\"type\":\"call\",\"from\":3,\"sdp\":\"offer\"}")
        assertEquals(SignalEvent.Call(3, "offer"), call)
        val reoffer = SignalingMessages.parse(
            "{\"type\":\"reoffer\",\"from\":3,\"sdp\":\"offer2\"}")
        assertEquals(SignalEvent.Reoffer(3, "offer2"), reoffer)
    }

    @Test
    fun parseCandidateAndError() {
        val c = SignalingMessages.parse(
            "{\"type\":\"candidate\",\"from\":3,\"candidate\":\"c1\"," +
                "\"sdpMid\":\"0\",\"sdpMLineIndex\":1}"
        ) as SignalEvent.Candidate
        assertEquals("c1", c.candidate)
        assertEquals(1, c.sdpMLineIndex)
        val e = SignalingMessages.parse(
            "{\"type\":\"error\",\"code\":\"bad\",\"msg\":\"boom\"}")
        assertEquals(SignalEvent.Error("bad", "boom"), e)
    }

    @Test
    fun reofferMessage() {
        val j = JSONObject(SignalingMessages.reoffer(3, "v=0"))
        assertEquals("reoffer", j.getString("type"))
        assertEquals(3, j.getInt("to"))
        assertEquals("v=0", j.getString("sdp"))
    }

    @Test
    fun parseUnknownAndGarbage() {
        assertTrue(SignalingMessages.parse("{\"type\":\"weird\"}")
            is SignalEvent.Unknown)
        assertNull(SignalingMessages.parse("not json"))
    }
}
