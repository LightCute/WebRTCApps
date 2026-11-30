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
        // 圆角方框与方门一致，摇杆可推到四角。
        val left = centerX - radius
        val top = centerY - radius
        val right = centerX + radius
        val bottom = centerY + radius
        val round = radius * 0.25f
        canvas.drawRoundRect(left, top, right, bottom, round, round, basePaint)
        canvas.drawCircle(knobX, knobY, radius * 0.3f, knobPaint)
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_MOVE -> {
                active = true
                // 方门（square gate）：x/y 各自限制在半径内，摇杆可以推到方角。
                // 圆门斜向只有 0.707 满量程，而 PC 的 W+A 是 1/1，导致安卓
                // 斜向比 PC 慢约 30%；改成方门后两轴满偏与 PC 对齐。
                var dx = (event.x - centerX).coerceIn(-radius, radius)
                var dy = (event.y - centerY).coerceIn(-radius, radius)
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
