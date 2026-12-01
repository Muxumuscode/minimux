package com.maxmetrics.pocketlink.ui

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

/** MiniMux colours: true black (the phone's OLED, like the pod) and the pod's cyan. */
object Mx {
    val Cyan = Color(0xFF00D6FF)
    val Ice = Color(0xFFAAF5FF)
    val Violet = Color(0xFF968CFF)
    val Amber = Color(0xFFFFB020)
    val Good = Color(0xFF46DC82)
    val Bad = Color(0xFFFF5660)
    val Card = Color(0xFF12171C)
    val CardHi = Color(0xFF1A2128)
    val Dim = Color(0xFF8A929A)
}

private val scheme = darkColorScheme(
    primary = Mx.Cyan,
    onPrimary = Color(0xFF00222B),
    primaryContainer = Color(0xFF0E3A48),
    onPrimaryContainer = Mx.Ice,
    secondary = Mx.Ice,
    secondaryContainer = Color(0xFF173039),
    onSecondaryContainer = Mx.Ice,
    tertiary = Mx.Amber,
    background = Color.Black,
    onBackground = Color(0xFFECECF2),
    surface = Color.Black,
    onSurface = Color(0xFFECECF2),
    surfaceVariant = Mx.Card,
    onSurfaceVariant = Mx.Dim,
    surfaceContainer = Color(0xFF0B0E11),
    surfaceContainerLow = Mx.Card,
    surfaceContainerHigh = Mx.CardHi,
    surfaceContainerHighest = Color(0xFF222A32),
    outline = Color(0xFF3A444E),
    outlineVariant = Color(0xFF242C34),
    error = Mx.Bad,
)

@Composable
fun MiniMuxTheme(content: @Composable () -> Unit) = MaterialTheme(colorScheme = scheme, content = content)