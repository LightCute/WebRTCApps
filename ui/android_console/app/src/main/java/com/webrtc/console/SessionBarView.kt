package com.webrtc.console

import android.content.Context
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.util.TypedValue
import android.view.Gravity
import android.view.ViewGroup
import android.widget.Button
import android.widget.LinearLayout
import android.widget.TextView

/**
 * 顶部会话栏（对齐 PC session_bar）：
 *   ● 信令 #id / DC open / 视频 on / 音频 off / 扬声 on    [日志] [配置]
 * 点击 chip 回调对应 Tab；「日志」「配置」分别收起/展开底部日志栏与右侧 Tab。
 */
class SessionBarView(context: Context) : LinearLayout(context) {

    constructor(context: Context, attrs: android.util.AttributeSet?) : this(context)
    constructor(context: Context, attrs: android.util.AttributeSet?,
                defStyleAttr: Int) : this(context)

    var onChipClick: (Int) -> Unit = {}
    var onLogToggle: (Boolean) -> Unit = {}
    var onTabsToggle: (Boolean) -> Unit = {}

    private val dot = TextView(context).apply {
        text = "●"
        setTextColor(Color.parseColor(StatusChips.GREEN))
        textSize = 14f
        setPadding(0, 0, dp(6), 0)
    }
    private val chips = ArrayList<TextView>()
    private val logToggle = toggleButton("日志", true) { onLogToggle(it) }
    private val tabsToggle = toggleButton("配置", true) { onTabsToggle(it) }

    init {
        orientation = HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        setPadding(dp(10), dp(4), dp(10), dp(4))
        setBackgroundColor(Color.parseColor("#0D1117"))
        addView(dot, LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT))
        // 与 PC 一致：信令/DC 跳连接页，视频→视频页，音频/扬声→音频页。
        val targets = listOf(0, 0, 1, 2, 2)
        for (i in targets.indices) {
            val chip = TextView(context).apply {
                textSize = 12f
                setPadding(dp(6), dp(1), dp(6), dp(1))
                background = capsule()
                setOnClickListener { onChipClick(targets[i]) }
            }
            val lp = LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT)
            lp.marginEnd = dp(6)
            addView(chip, lp)
            chips.add(chip)
        }
        val spacer = android.view.View(context)
        addView(spacer, LayoutParams(0, 1, 1f))
        for (b in listOf(logToggle, tabsToggle)) {
            val lp = LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT)
            lp.marginStart = dp(6)
            addView(b, lp)
        }
    }

    fun setCompact(compact: Boolean) {
        for (chip in chips) {
            chip.textSize = if (compact) 10f else 12f
            (chip.layoutParams as LayoutParams).marginEnd = dp(if (compact) 3 else 6)
        }
        setPadding(dp(if (compact) 6 else 10), dp(4),
            dp(if (compact) 6 else 10), dp(4))
        for (b in listOf(logToggle, tabsToggle)) {
            b.textSize = if (compact) 10f else 11f
            b.setPadding(dp(if (compact) 6 else 10), dp(2),
                dp(if (compact) 6 else 10), dp(2))
            val lp = b.layoutParams as LayoutParams
            if (compact) {
                lp.width = dp(52)
                lp.height = dp(30)
            } else {
                lp.width = LayoutParams.WRAP_CONTENT
                lp.height = LayoutParams.WRAP_CONTENT
            }
            b.layoutParams = lp
        }
        requestLayout()
    }

    fun update(state: AppState) {
        val list = StatusChips.all(state)
        for (i in chips.indices) {
            val chip = list.getOrNull(i) ?: continue
            chips[i].text = chip.text
            chips[i].setTextColor(Color.parseColor(StatusChips.color(chip.tone)))
        }
    }

    fun setLogVisible(visible: Boolean) {
        logToggle.isSelected = visible
        styleToggle(logToggle, visible)
    }

    fun setTabsToggleText(text: String) {
        if (tabsToggle.text.toString() == text) return
        tabsToggle.text = text
        tabsToggle.post {
            tabsToggle.requestLayout()
            requestLayout()
        }
    }

    fun setTabsToggleVisible(visible: Boolean) {
        tabsToggle.visibility = if (visible) VISIBLE else GONE
    }

    fun setTabsVisible(visible: Boolean) {
        tabsToggle.isSelected = visible
        styleToggle(tabsToggle, visible)
    }

    private fun toggleButton(text: String, checked: Boolean,
                             onChanged: (Boolean) -> Unit): Button =
        Button(context).apply {
            this.text = text
            textSize = 11f
            minWidth = 0
            minimumWidth = 0
            setPadding(dp(10), dp(2), dp(10), dp(2))
            isSelected = checked
            styleToggle(this, checked)
            val button: Button = this
            setOnClickListener {
                val on = !button.isSelected
                button.isSelected = on
                styleToggle(button, on)
                onChanged(on)
            }
        }

    private fun styleToggle(button: Button, on: Boolean) {
        button.alpha = if (on) 1f else 0.45f
        button.setTextColor(Color.parseColor(
            if (on) StatusChips.GREEN else StatusChips.GREY))
    }

    private fun capsule(): GradientDrawable = GradientDrawable().apply {
        cornerRadius = dp(8).toFloat()
        setColor(Color.parseColor("#161B22"))
        setStroke(dp(1), Color.parseColor("#2B3542"))
    }

    private fun dp(value: Int): Int = TypedValue.applyDimension(
        TypedValue.COMPLEX_UNIT_DIP, value.toFloat(),
        resources.displayMetrics).toInt()
}
