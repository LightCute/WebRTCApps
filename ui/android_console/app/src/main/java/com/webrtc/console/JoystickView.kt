package com.webrtc.console

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.view.MotionEvent
import android.view.View

/**
 * 触摸摇杆。输出与 PC 的 WASD 语义一致：
 *   上（W）→ x=+1000，下（S）→ x=-1000
 *   左（A）→ z=+1000，右（D）→ z=-1000
 * 松手归零（半径 1000 内的归一化值，带 80 的死区）。
 */
class JoystickView(context: Context) : View(context) {
    var onAxis: ((Int, Int) -> Unit)? = null
    var onRelease: (() -> Unit)? = null

    private val basePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.DKGRAY
        style = Paint.Style.STROKE
        strokeWidth = 4f
    }
    private val knobPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.LTGRAY
    }

    private var centerX = 0f
    private var centerY = 0f
    private var radius = 0f
    private var knobX = 0f
    private var knobY = 0f
    private var active = false

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        super.onMeasure(widthMeasureSpec, heightMeasureSpec)
        centerX = measuredWidth / 2f
        centerY = measuredHeight / 2f
        radius = minOf(centerX, centerY) * 0.9f
        if (!active) {
            knobX = centerX
            knobY = centerY
        }
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        canvas.drawCircle(centerX, centerY, radius, basePaint)
        canvas.drawCircle(knobX, knobY, radius * 0.3f, knobPaint)
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_MOVE -> {
                active = true
                var dx = event.x - centerX
                var dy = event.y - centerY
                val len = kotlin.math.hypot(dx.toDouble(), dy.toDouble())
                if (len > radius) {
                    dx = (dx / len * radius).toFloat()
                    dy = (dy / len * radius).toFloat()
                }
                knobX = centerX + dx
                knobY = centerY + dy
                val nx = -dy / radius   // 上为正
                val nz = -dx / radius   // 左为正
                var x = (nx * 1000).toInt()
                var z = (nz * 1000).toInt()
                if (kotlin.math.abs(x) < 80) x = 0
                if (kotlin.math.abs(z) < 80) z = 0
                onAxis?.invoke(x, z)
                invalidate()
                // 只有移动时才需要持续刷新（父布局不拦截）。
                parent?.requestDisallowInterceptTouchEvent(true)
                return true
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                active = false
                knobX = centerX
                knobY = centerY
                onAxis?.invoke(0, 0)
                onRelease?.invoke()
                invalidate()
                return true
            }
        }
        return super.onTouchEvent(event)
    }
}
