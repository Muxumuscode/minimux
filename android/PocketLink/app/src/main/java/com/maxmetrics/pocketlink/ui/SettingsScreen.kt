@file:OptIn(ExperimentalMaterial3Api::class)

package com.maxmetrics.pocketlink.ui

import android.content.Intent
import android.net.Uri
import android.os.PowerManager
import android.provider.Settings
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.Notifications
import androidx.compose.material.icons.filled.Phone
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Star
import androidx.compose.material.icons.filled.Warning
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.maxmetrics.pocketlink.LinkService
import com.maxmetrics.pocketlink.MainActivity
import com.maxmetrics.pocketlink.Reminders

/** Settings: how the pod connects, the phone's permissions, pairing; forgetting in a red zone at the bottom. */
@Composable
fun SettingsScreen(act: MainActivity, s: Snap, snack: SnackbarHostState, openGuide: () -> Unit, onBack: () -> Unit) {
    val connect = rememberLinkStarter(act)
    var forget by remember { mutableStateOf(false) }
    Column(Modifier.fillMaxSize()) {
        TopBar("Settings", onBack = onBack)
        Column(
            Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 14.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp),
        ) {
            SectionCard {
                Label("How the pod connects")
                val modes = listOf("phone" to "Phone", "both" to "Both", "wifi" to "Wi-Fi")
                SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth()) {
                    modes.forEachIndexed { i, (key, name) ->
                        SegmentedButton(
                            selected = s.podMode == key,
                            onClick = { LinkService.start(act, LinkService.ACTION_MODE, key) },
                            shape = SegmentedButtonDefaults.itemShape(i, modes.size),
                            enabled = s.ready,
                            colors = SegmentedButtonDefaults.colors(
                                activeContainerColor = Mx.CardHi, activeContentColor = Mx.Cyan,
                                inactiveContainerColor = Mx.Card, inactiveContentColor = Mx.Dim,
                            ),
                        ) { Text(name) }
                    }
                }
                Hint(when (s.podMode) {
                    "phone" -> "Wi-Fi stays off on the pod: the best battery when you walk around."
                    "wifi" -> "The pod uses only its saved Wi-Fi, and Bluetooth is off. Switch back on the pod."
                    "both" -> "The phone first; the pod's saved Wi-Fi when the phone is away."
                    else -> "Connect to the pod to see and change this."
                })
            }

            SectionCard {
                Label("Your pod")
                Row_(Icons.Filled.Phone, if (s.ready) "Connected" else "Not connected",
                    if (s.ready) "Pod battery ${if (s.podBattery >= 0) "${s.podBattery}%" else "not reported"}" +
                        (if (s.podUsb) ", charging" else "") else s.status,
                    if (s.ready) Mx.Good else Mx.Amber)
                if (!s.ready) {
                    HorizontalDivider(color = Mx.CardHi)
                    Row_(Icons.Filled.Refresh, "Connect to my pod", "Looks for the pod and connects", onClick = connect)
                }
                HorizontalDivider(color = Mx.CardHi)
                Row_(Icons.Filled.Star, "Pairing help", "The steps to pair the pod with this phone", onClick = openGuide)
            }

            SectionCard {
                Label("This phone")
                val exact = Reminders.exactAllowed(act)
                Row_(Icons.Filled.Notifications, "Reminders on time",
                    if (exact) "Allowed: reminders ring at the exact minute" else "Tap to allow: otherwise Android may ring them late",
                    if (exact) Mx.Good else Mx.Amber,
                    onClick = if (exact) null else {
                        { act.startActivity(Intent(Settings.ACTION_REQUEST_SCHEDULE_EXACT_ALARM, Uri.parse("package:${act.packageName}"))) }
                    })
                HorizontalDivider(color = Mx.CardHi)
                val pm = act.getSystemService(PowerManager::class.java)
                val free = pm.isIgnoringBatteryOptimizations(act.packageName)
                Row_(Icons.Filled.CheckCircle, "Run in the background",
                    if (free) "Allowed: the link keeps running with the screen off" else "Tap to allow, so the link is not stopped",
                    if (free) Mx.Good else Mx.Amber,
                    onClick = { act.startActivity(Intent(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS)) })
            }

            SectionCard {
                Label("About")
                val v = runCatching { act.packageManager.getPackageInfo(act.packageName, 0).versionName }.getOrNull() ?: ""
                Row_(Icons.Filled.Info, "MiniMux Link $v", "Your MiniMux's link to the internet, its memory and your reminders")
            }

            // the red zone
            SectionCard {
                Text("DANGER ZONE", color = Mx.Bad, fontSize = 12.sp, fontWeight = FontWeight.SemiBold,
                    letterSpacing = 1.2.sp, modifier = Modifier.padding(bottom = 8.dp))
                Row_(Icons.Filled.Delete, "Forget this pod", "Unpairs the phone and the pod; you'd pair again with a new code",
                    Mx.Bad, titleColor = Mx.Bad, onClick = { forget = true })
            }
            Spacer(Modifier.height(10.dp))
        }
    }
    if (forget) {
        AlertDialog(
            onDismissRequest = { forget = false },
            icon = { Icon(Icons.Filled.Warning, null, tint = Mx.Bad) },
            title = { Text("Forget this pod?") },
            text = { Text("The phone and the pod both forget each other. To use it again you pair it with a new code.") },
            confirmButton = {
                TextButton(onClick = { forget = false; LinkService.start(act, LinkService.ACTION_FORGET) }) {
                    Text("Forget", color = Mx.Bad)
                }
            },
            dismissButton = { TextButton(onClick = { forget = false }) { Text("Cancel") } },
            containerColor = Mx.CardHi,
        )
    }
}

/** One settings row: an icon, a title, a line under it; tappable when onClick is set. */
@Composable
private fun Row_(
    icon: ImageVector, title: String, sub: String, subColor: Color = Mx.Dim, titleColor: Color = Color.Unspecified,
    onClick: (() -> Unit)? = null,
) {
    Row(
        Modifier.fillMaxWidth().let { if (onClick != null) it.clickable(onClick = onClick) else it }.padding(vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Icon(icon, null, tint = if (titleColor == Color.Unspecified) Mx.Cyan else titleColor, modifier = Modifier.size(22.dp))
        Column(Modifier.padding(start = 14.dp)) {
            Text(title, style = MaterialTheme.typography.titleMedium, color = titleColor)
            Text(sub, color = subColor, fontSize = 13.sp)
        }
    }
}