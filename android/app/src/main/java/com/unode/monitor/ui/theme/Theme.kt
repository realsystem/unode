package com.unode.monitor.ui.theme

import android.os.Build
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.material3.dynamicLightColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext

/** Status colors are fixed (not from the wallpaper palette) so green/amber/red always mean the same thing. */
val StatusGreen = Color(0xFF2E9E4F)
val StatusAmber = Color(0xFFF59E0B)
val StatusRed = Color(0xFFD64545)

private val LightColors = lightColorScheme(
    primary = Color(0xFF0B6E8A),
    secondary = Color(0xFF4A6572),
)

private val DarkColors = darkColorScheme(
    primary = Color(0xFF5CC3E0),
    secondary = Color(0xFFB0C4CE),
)

@Composable
fun UnodeTheme(
    darkTheme: Boolean = isSystemInDarkTheme(),
    content: @Composable () -> Unit,
) {
    val context = LocalContext.current
    val colors = when {
        Build.VERSION.SDK_INT >= 31 && darkTheme -> dynamicDarkColorScheme(context)
        Build.VERSION.SDK_INT >= 31 -> dynamicLightColorScheme(context)
        darkTheme -> DarkColors
        else -> LightColors
    }
    MaterialTheme(colorScheme = colors, content = content)
}
