package com.espressif.ui.widgets

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RadialGradient
import android.graphics.Shader
import android.util.AttributeSet
import android.view.View
import kotlin.math.min

/**
 * Radial ambient halo view that simulates the real-time Wukong night light color
 * based on Hue, Saturation, Brightness, and Power state.
 */
class WukongLampGlowView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
    defStyleAttr: Int = 0
) : View(context, attrs, defStyleAttr) {

    private var hue: Float = 36f
    private var saturation: Float = 80f
    private var brightness: Int = 100
    private var isPowerOn: Boolean = false

    private val haloPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val ringPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
    }

    private var activeColor: Int = Color.parseColor("#F5B041")
    private val density = resources.displayMetrics.density

    init {
        recomputeColors()
    }

    fun updateLampState(hue: Float, saturation: Float, brightness: Int, isPowerOn: Boolean) {
        val clampedHue = hue.coerceIn(0f, 360f)
        val clampedSat = saturation.coerceIn(0f, 100f)
        val clampedBri = brightness.coerceIn(1, 100)

        if (this.hue == clampedHue &&
            this.saturation == clampedSat &&
            this.brightness == clampedBri &&
            this.isPowerOn == isPowerOn
        ) {
            return
        }

        this.hue = clampedHue
        this.saturation = clampedSat
        this.brightness = clampedBri
        this.isPowerOn = isPowerOn

        recomputeColors()
        rebuildShader(width, height)
        invalidate()
    }

    fun getActiveColor(): Int = activeColor

    private fun recomputeColors() {
        activeColor = Color.HSVToColor(floatArrayOf(hue, saturation / 100f, 1f))
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        rebuildShader(w, h)
    }

    private fun rebuildShader(w: Int, h: Int) {
        if (w <= 0 || h <= 0) return

        val cx = w / 2f
        val cy = h / 2f
        val maxR = min(cx, cy)
        if (maxR <= 0f) return

        if (isPowerOn) {
            val b = brightness / 100f
            val haloRadius = (maxR * (0.68f + 0.32f * b)).coerceAtLeast(1f)
            val c0 = withAlpha(activeColor, (195f * (0.45f + 0.55f * b)).toInt())
            val c1 = withAlpha(activeColor, (125f * (0.35f + 0.65f * b)).toInt())
            val c2 = withAlpha(activeColor, (42f * b).toInt())

            haloPaint.shader = RadialGradient(
                cx,
                cy,
                haloRadius,
                intArrayOf(c0, c1, c2, Color.TRANSPARENT),
                floatArrayOf(0f, 0.48f, 0.78f, 1f),
                Shader.TileMode.CLAMP
            )
            ringPaint.color = withAlpha(activeColor, (130f + 110f * b).toInt())
            ringPaint.strokeWidth = 2f * density
        } else {
            val haloRadius = (maxR * 0.72f).coerceAtLeast(1f)
            haloPaint.shader = RadialGradient(
                cx,
                cy,
                haloRadius,
                intArrayOf(
                    Color.parseColor("#247D6BFF"),
                    Color.parseColor("#0C7D6BFF"),
                    Color.TRANSPARENT
                ),
                floatArrayOf(0f, 0.55f, 1f),
                Shader.TileMode.CLAMP
            )
            ringPaint.color = Color.parseColor("#2A3045")
            ringPaint.strokeWidth = 1.5f * density
        }
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val cx = width / 2f
        val cy = height / 2f
        val maxR = min(cx, cy)
        if (maxR <= 0f) return

        val haloRadius = if (isPowerOn) {
            maxR * (0.68f + 0.32f * (brightness / 100f))
        } else {
            maxR * 0.72f
        }
        canvas.drawCircle(cx, cy, haloRadius, haloPaint)
        canvas.drawCircle(cx, cy, maxR * 0.49f, ringPaint)
    }

    private fun withAlpha(color: Int, alpha: Int): Int {
        val a = alpha.coerceIn(0, 255)
        return Color.argb(a, Color.red(color), Color.green(color), Color.blue(color))
    }
}
