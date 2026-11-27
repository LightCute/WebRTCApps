package com.webrtc.console

import android.content.Context
import android.text.InputType
import android.view.View
import android.view.ViewGroup
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Spinner
import android.widget.TextView

/** 轻量 UI 构造助手（不引入 Material 依赖）。 */
object UiKit {
    private fun compact(ctx: Context): Boolean =
        ctx.resources.configuration.smallestScreenWidthDp < 600

    private fun dp(ctx: Context, v: Int): Int =
        (v * ctx.resources.displayMetrics.density).toInt()

    fun column(ctx: Context): LinearLayout = LinearLayout(ctx).apply {
        orientation = LinearLayout.VERTICAL
        layoutParams = ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT)
    }

    fun row(ctx: Context): LinearLayout = LinearLayout(ctx).apply {
        orientation = LinearLayout.HORIZONTAL
        layoutParams = ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT)
    }

    fun section(ctx: Context, text: String): TextView = TextView(ctx).apply {
        this.text = text
        if (compact(ctx)) {
            textSize = 13f
            setPadding(0, dp(ctx, 8), 0, dp(ctx, 2))
        } else {
            textSize = 15f
            setPadding(0, 16, 0, 4)
        }
    }

    fun label(ctx: Context, text: String = ""): TextView = TextView(ctx).apply {
        this.text = text
        textSize = if (compact(ctx)) 12f else 13f
    }

    fun button(ctx: Context, text: String, onClick: () -> Unit): Button =
        Button(ctx).apply {
            this.text = text
            if (compact(ctx)) {
                textSize = 12f
                minHeight = dp(ctx, 34)
                minimumHeight = dp(ctx, 34)
                setPadding(dp(ctx, 6), 0, dp(ctx, 6), 0)
            }
            setOnClickListener { onClick() }
        }

    fun edit(ctx: Context, hint: String, value: String = "",
             numeric: Boolean = false): EditText = EditText(ctx).apply {
        this.hint = hint
        setText(value)
        inputType = if (numeric) InputType.TYPE_CLASS_NUMBER
        else InputType.TYPE_CLASS_TEXT
        if (compact(ctx)) {
            textSize = 13f
            setPadding(dp(ctx, 4), dp(ctx, 2), dp(ctx, 4), dp(ctx, 2))
            minWidth = 80
        } else {
            minWidth = 120
        }
    }

    fun spinner(ctx: Context): Spinner = Spinner(ctx).apply {
        adapter = ArrayAdapter(ctx, android.R.layout.simple_spinner_item,
            ArrayList<String>())
        if (compact(ctx)) minimumHeight = dp(ctx, 34)
    }

    fun setItems(spinner: Spinner, items: List<String>, keepSelection: Boolean = true) {
        val ctx = spinner.context
        val old = if (keepSelection) spinner.selectedItemPosition else -1
        spinner.adapter = ArrayAdapter(ctx, android.R.layout.simple_spinner_item,
            ArrayList(items))
        if (keepSelection && old in items.indices) spinner.setSelection(old)
    }

    fun check(ctx: Context, text: String, onChanged: (Boolean) -> Unit): CheckBox =
        CheckBox(ctx).apply {
            this.text = text
            if (compact(ctx)) {
                textSize = 12f
                minHeight = dp(ctx, 30)
            } else {
                textSize = 13f
            }
            setOnCheckedChangeListener { _, checked -> onChanged(checked) }
        }

    fun slider(ctx: Context, max: Int, value: Int,
               onChanged: (Int) -> Unit): SeekBar = SeekBar(ctx).apply {
        this.max = max
        progress = value
        if (compact(ctx)) {
            val h = dp(ctx, 28)
            minimumHeight = h
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, h)
        }
        setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar?, p: Int, fromUser: Boolean) {
                if (fromUser) onChanged(p)
            }

            override fun onStartTrackingTouch(bar: SeekBar?) = Unit
            override fun onStopTrackingTouch(bar: SeekBar?) = Unit
        })
    }

    fun addRow(parent: LinearLayout, ctx: Context, label: String,
               view: View): LinearLayout {
        val row = row(ctx)
        val text = TextView(ctx).apply {
            this.text = label
            if (compact(ctx)) {
                textSize = 12f
                minWidth = dp(ctx, 88)
            } else {
                textSize = 13f
                minWidth = 150
            }
        }
        row.addView(text)
        row.addView(view, LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        parent.addView(row)
        return row
    }

    fun scroll(ctx: Context, content: View): ScrollView = ScrollView(ctx).apply {
        layoutParams = ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT)
        addView(content)
    }
}
