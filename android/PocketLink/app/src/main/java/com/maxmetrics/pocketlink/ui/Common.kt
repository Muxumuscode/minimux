@file:OptIn(ExperimentalMaterial3Api::class)

package com.maxmetrics.pocketlink.ui

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.CenterAlignedTopAppBar
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.maxmetrics.pocketlink.LinkService
import com.maxmetrics.pocketlink.MainActivity

/** The bar at the top of every page; a back arrow when `onBack` is given. */
@Composable
fun TopBar(title: String, onBack: (() -> Unit)? = null, actions: @Composable () -> Unit = {}) {
    CenterAlignedTopAppBar(
        title = { Text(title, fontWeight = FontWeight.SemiBold) },
        navigationIcon = {
            if (onBack != null) IconButton(onClick = onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back") }
        },
        actions = { actions() },
        colors = TopAppBarDefaults.centerAlignedTopAppBarColors(containerColor = Color.Black),
    )
}

@Composable
fun SectionCard(modifier: Modifier = Modifier, content: @Composable ColumnScope.() -> Unit) {
    Card(
        modifier = modifier.fillMaxWidth(),
        shape = RoundedCornerShape(20.dp),
        colors = CardDefaults.cardColors(containerColor = Mx.Card),
    ) { Column(Modifier.padding(18.dp), content = content) }
}

@Composable
fun Label(text: String) = Text(
    text.uppercase(), color = Mx.Dim, fontSize = 12.sp, fontWeight = FontWeight.SemiBold, letterSpacing = 1.2.sp,
    modifier = Modifier.padding(bottom = 8.dp)
)

/** A small rounded status chip. */
@Composable
fun Pill(text: String, color: Color = Mx.Ice) {
    Surface(shape = RoundedCornerShape(50), color = color.copy(alpha = 0.14f)) {
        Text(text, color = color, fontSize = 13.sp, fontWeight = FontWeight.Medium,
            modifier = Modifier.padding(horizontal = 12.dp, vertical = 6.dp))
    }
}

@Composable
fun PillRow(content: @Composable () -> Unit) = Row(
    horizontalArrangement = androidx.compose.foundation.layout.Arrangement.spacedBy(8.dp, androidx.compose.ui.Alignment.CenterHorizontally),
    modifier = Modifier.fillMaxWidth(),
) { content() }

/** Asks for Bluetooth and notifications when needed, then starts the link. */
@Composable
fun rememberLinkStarter(act: MainActivity, then: () -> Unit = {}): () -> Unit {
    val launcher = rememberLauncherForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
        if (LinkService.hasPermissions(act)) LinkService.start(act)
        then()
    }
    return {
        if (LinkService.hasPermissions(act)) {
            LinkService.start(act)
            then()
        } else launcher.launch(MainActivity.PERMISSIONS)
    }
}

fun modeName(m: String) = when (m) {
    "phone" -> "Phone only"
    "wifi" -> "Wi-Fi only"
    "both" -> "Phone + Wi-Fi"
    else -> "Mode unknown"
}

fun ago(ms: Long, now: Long): String {
    val s = (now - ms) / 1000
    return when {
        s < 60 -> "just now"
        s < 3600 -> "${s / 60} min ago"
        s < 86400 -> "${s / 3600} h ago"
        else -> "${s / 86400} d ago"
    }
}

@Composable
fun Hint(text: String, color: Color = Mx.Dim) =
    Text(text, color = color, style = MaterialTheme.typography.bodyMedium, modifier = Modifier.padding(top = 6.dp))