package com.maxmetrics.pocketlink.ui

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import kotlinx.coroutines.delay
import kotlin.random.Random

/** What the face shows: asleep (no pod), awake (linked), busy (carrying a question). */
enum class FaceMood { Sleeping, Awake, Busy }

/**
 * The same robot as on the pod: two glowing eyes with brows. It breathes,
 * blinks and looks around; sleeps (dim, eyes shut, z z z) without the pod;
 * looks up in violet while it carries a question.
 */
@Composable
fun RobotFace(mood: FaceMood, modifier: Modifier = Modifier) {
    val loop = rememberInfiniteTransition(label = "face")
    val breath by loop.animateFloat(
        0f, 1f, infiniteRepeatable(tween(2600, easing = LinearEasing), RepeatMode.Reverse), label = "breath"
    )
    val zz by loop.animateFloat(0f, 1f, infiniteRepeatable(tween(3000, easing = LinearEasing)), label = "zz")
    val blink = remember { Animatable(1f) }
    val gazeX = remember { Animatable(0f) }
    val gazeY = remember { Animatable(0f) }
    LaunchedEffect(mood) {
        while (true) {
            delay(Random.nextLong(2200, 5200))
            if (mood == FaceMood.Sleeping) continue
            blink.animateTo(0.08f, tween(80))
            blink.animateTo(1f, tween(110))
        }
    }
    LaunchedEffect(mood) {
        while (true) {
            when (mood) {
                FaceMood.Busy -> { gazeX.animateTo(0.12f, tween(300)); gazeY.animateTo(-0.12f, tween(300)) }
                FaceMood.Sleeping -> { gazeX.animateTo(0f, tween(600)); gazeY.animateTo(0.06f, tween(600)) }
                FaceMood.Awake -> {
                    gazeX.animateTo(Random.nextFloat() * 0.24f - 0.12f, tween(260))
                    gazeY.animateTo(Random.nextFloat() * 0.10f - 0.05f, tween(260))
                }
            }
            delay(Random.nextLong(1400, 4000))
        }
    }
    val open by animateFloatAsState(if (mood == FaceMood.Sleeping) 0.12f else 1f, tween(500), label = "open")
    val color by animateColorAsState(
        when (mood) {
            FaceMood.Sleeping -> Mx.Cyan.copy(alpha = 0.45f)
            FaceMood.Busy -> Mx.Violet
            FaceMood.Awake -> Mx.Cyan
        }, tween(500), label = "color"
    )

    Canvas(modifier) {
        val s = size.minDimension
        val cx = size.width / 2 + gazeX.value * s * 0.5f
        val cy = size.height / 2 + gazeY.value * s * 0.5f - s * 0.04f
        val w = s * 0.22f
        val h = s * (0.28f + 0.012f * breath) * open * blink.value
        val gap = s * 0.19f
        for (side in listOf(-1f, 1f)) {
            val ex = cx + side * gap
            eye(ex, cy, w, maxOf(s * 0.03f, h), color)
            // the brows follow the eye tops
            val by = cy - s * 0.14f * open - s * 0.06f - (if (mood == FaceMood.Busy) s * 0.03f else 0f)
            val tilt = if (mood == FaceMood.Busy && side > 0) -s * 0.02f else 0f
            drawLine(
                color.copy(alpha = color.alpha * (0.4f + 0.6f * open)),
                Offset(ex - w * 0.45f, by + tilt), Offset(ex + w * 0.45f, by - tilt),
                strokeWidth = s * 0.022f, cap = StrokeCap.Round
            )
        }
        val my = cy + s * 0.22f
        when (mood) {
            FaceMood.Awake -> drawArc(
                color, 30f, 120f, false, Offset(cx - s * 0.07f, my - s * 0.1f), Size(s * 0.14f, s * 0.12f),
                style = Stroke(s * 0.016f, cap = StrokeCap.Round)
            )
            FaceMood.Busy -> drawLine(
                color, Offset(cx + s * 0.01f, my), Offset(cx + s * 0.10f, my - s * 0.02f), s * 0.016f, StrokeCap.Round
            )
            FaceMood.Sleeping -> {
                drawLine(color, Offset(cx - s * 0.04f, my), Offset(cx + s * 0.04f, my), s * 0.012f, StrokeCap.Round)
                for (i in 0 until 3) {  // z z z drifting up
                    val p = (zz + i / 3f) % 1f
                    zee(cx + s * (0.28f + 0.12f * p), cy - s * (0.05f + 0.25f * p), s * (0.03f + 0.02f * i),
                        Mx.Dim.copy(alpha = 1f - p))
                }
            }
        }
    }
}

private fun DrawScope.eye(cx: Float, cy: Float, w: Float, h: Float, c: Color) {
    val glowR = maxOf(w, h) * 1.25f
    drawOval(
        Brush.radialGradient(listOf(c.copy(alpha = 0.35f * c.alpha), Color.Transparent), Offset(cx, cy), glowR),
        Offset(cx - glowR, cy - glowR), Size(glowR * 2, glowR * 2)
    )
    val r = minOf(w, h) * 0.38f
    drawRoundRect(c, Offset(cx - w / 2, cy - h / 2), Size(w, h), CornerRadius(r, r))
    if (h > w * 0.6f) {
        drawRoundRect(
            Color.White.copy(alpha = 0.28f), Offset(cx - w * 0.3f, cy - h * 0.32f), Size(w * 0.2f, h * 0.14f),
            CornerRadius(w * 0.05f, w * 0.05f)
        )
    }
}

private fun DrawScope.zee(x: Float, y: Float, k: Float, c: Color) {
    val st = k * 0.22f
    drawLine(c, Offset(x - k / 2, y - k / 2), Offset(x + k / 2, y - k / 2), st, StrokeCap.Round)
    drawLine(c, Offset(x + k / 2, y - k / 2), Offset(x - k / 2, y + k / 2), st, StrokeCap.Round)
    drawLine(c, Offset(x - k / 2, y + k / 2), Offset(x + k / 2, y + k / 2), st, StrokeCap.Round)
}