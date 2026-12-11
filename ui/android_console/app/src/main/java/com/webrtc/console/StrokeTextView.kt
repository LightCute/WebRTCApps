package com.webrtc.console

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.util.AttributeSet
import android.widget.TextView

/**
 * 白字黑边文本（视频字幕）：同一段文字先用黑色描边画一遍，再用纯白填充画一遍。
 * 用软件层渲染，保证各机型都能画出清晰黑边。
 */
class StrokeTextView : TextView {

    constructor(context: Context) : super(context) { initStroke() }
    constructor(context: Context, attrs: AttributeSet?) : super(context, attrs) {
        initStroke()
    }
    constructor(context: Context, attrs: AttributeSet?, defStyle: Int) :
        super(context, attrs, defStyle) { initStroke() }

    private val strokeWidthPx: Float =
        3.5f * resources.displayMetrics.density

    private fun initStroke() {
        setLayerType(LAYER_TYPE_SOFTWARE, null)
    }

    override fun onDraw(canvas: Canvas) {
        val tp = paint
        val oldStyle = tp.style
        val oldColor = tp.color
        val oldStroke = tp.strokeWidth
        val oldJoin = tp.strokeJoin
        // 第一遍：黑色描边（向外扩，填充在下一遍盖住内部）。
        tp.style = Paint.Style.STROKE
        tp.strokeWidth = strokeWidthPx
        tp.strokeJoin = Paint.Join.ROUND
        tp.color = Color.BLACK
        super.onDraw(canvas)
        // 第二遍：纯白填充。
        tp.style = Paint.Style.FILL
        tp.color = Color.WHITE
        super.onDraw(canvas)
        tp.style = oldStyle
        tp.color = oldColor
        tp.strokeWidth = oldStroke
        tp.strokeJoin = oldJoin
    }
}
