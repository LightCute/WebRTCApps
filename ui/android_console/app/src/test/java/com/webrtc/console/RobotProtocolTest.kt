package com.webrtc.console

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class RobotProtocolTest {
    @Test
    fun moveClampsAndEncodes() {
        val robot = RobotProtocol.parseEnvelope(RobotProtocol.move(7, 1200, -1200))
        assertNotNull(robot)
        assertEquals(7, robot!!.getInt("seq"))
        assertEquals("move", robot.getString("type"))
        assertEquals(1000, robot.getInt("x"))
        assertEquals(-1000, robot.getInt("z"))
    }

    @Test
    fun stopMessage() {
        val robot = RobotProtocol.parseEnvelope(RobotProtocol.stop(9))!!
        assertEquals("stop", robot.getString("type"))
        assertEquals(9, robot.getInt("seq"))
    }

    @Test
    fun parseAckAndEvent() {
        val ack = RobotProtocol.parseEnvelope(
            "{\"robot\":{\"v\":1,\"ack\":5,\"ok\":true,\"serial\":true}}")!!
        val parsed = RobotProtocol.parseAck(ack)
        assertEquals(5, parsed!!.seq)
        assertTrue(parsed.ok)
        assertTrue(parsed.serial)

        val ev = RobotProtocol.parseEnvelope(
            "{\"robot\":{\"v\":1,\"ev\":\"serial\",\"open\":false," +
                "\"path\":\"/dev/ttyS9\",\"error\":\"open failed\"}}")!!
        val serial = RobotProtocol.parseEvent(ev)
        assertNull(serial!!.path.ifEmpty { null }?.takeIf { false })
        assertEquals("/dev/ttyS9", serial.path)
        assertEquals("open failed", serial.error)
        assertTrue(!serial.open)
    }

    @Test
    fun ignoresNonRobot() {
        assertNull(RobotProtocol.parseEnvelope("{\"rc\":{}}"))
        assertNull(RobotProtocol.parseEnvelope("nope"))
    }
}
