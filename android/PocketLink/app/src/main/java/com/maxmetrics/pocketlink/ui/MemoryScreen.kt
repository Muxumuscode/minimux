@file:OptIn(ExperimentalMaterial3Api::class)

package com.maxmetrics.pocketlink.ui

import android.content.Intent
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Share
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.Checkbox
import androidx.compose.material3.CheckboxDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.SwipeToDismissBox
import androidx.compose.material3.SwipeToDismissBoxValue
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.rememberSwipeToDismissBoxState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.maxmetrics.pocketlink.Brain
import com.maxmetrics.pocketlink.LinkService
import com.maxmetrics.pocketlink.MainActivity
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

private val SUB_TABS = listOf("todos" to "To-dos", "facts" to "Facts", "profile" to "Profile", "approve" to "Approve")

/** One item to confirm before it is deleted or forgotten. */
private data class Ask(val title: String, val text: String, val yes: () -> Unit)

/**
 * What MiniMux remembers (Phase 2b): to-dos, facts, the profile and changes
 * waiting for approval; export as Markdown from the top bar.
 */
@Composable
fun MemoryScreen(
    act: MainActivity, sub: String, onSub: (String) -> Unit, snack: SnackbarHostState,
    onApprovals: (Int) -> Unit, onBack: () -> Unit,
) {
    val scope = rememberCoroutineScope()
    var data by remember { mutableStateOf<JSONObject?>(null) }
    var loading by remember { mutableStateOf(false) }
    var error by remember { mutableStateOf("") }
    var query by remember { mutableStateOf("") }
    var ask by remember { mutableStateOf<Ask?>(null) }

    fun err(r: Brain.Reply) =
        runCatching { JSONObject(r.body).optString("error") }.getOrNull()?.takeIf { it.isNotEmpty() } ?: "HTTP ${r.status}"

    fun load() {
        if (!Brain.hasToken(act)) {
            error = "Connect the pod once (it gives this phone its key), then come back here."
            return
        }
        loading = true
        scope.launch {
            val r = withContext(Dispatchers.IO) { Brain.call(act, "GET", "/memory") }
            loading = false
            if (r.ok) {
                data = runCatching { JSONObject(r.body) }.getOrNull()
                error = ""
                onApprovals(data?.optJSONArray("pending")?.length() ?: 0)
            } else error = "Could not load: ${err(r)}"
        }
    }

    /** A change: run it, say how it went, reload, and let the service reset the alarms. */
    fun change(method: String, path: String, body: String, ok: String, type: String = "application/json") {
        scope.launch {
            val r = withContext(Dispatchers.IO) { Brain.call(act, method, path, body, type) }
            if (r.ok) {
                snack.showSnackbar(ok)
                LinkService.start(act, LinkService.ACTION_SYNC)
                load()
            } else snack.showSnackbar(err(r))
        }
    }

    LaunchedEffect(Unit) { load() }

    Column(Modifier.fillMaxSize()) {
        TopBar("Memory", onBack = onBack) {
            IconButton(onClick = { load() }) { Icon(Icons.Filled.Refresh, "Refresh") }
            IconButton(onClick = { export(act, scope, snack) }) { Icon(Icons.Filled.Share, "Export as Markdown") }
        }
        Row(
            Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 14.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            val pending = data?.optJSONArray("pending")?.length() ?: 0
            for ((key, name) in SUB_TABS) {
                FilterChip(
                    selected = sub == key, onClick = { onSub(key) },
                    label = { Text(if (key == "approve" && pending > 0) "$name ($pending)" else name) },
                    colors = FilterChipDefaults.filterChipColors(
                        selectedContainerColor = Mx.CardHi, selectedLabelColor = Mx.Cyan, labelColor = Mx.Dim,
                    ),
                )
            }
        }
        if (sub == "todos" || sub == "facts") {
            OutlinedTextField(
                value = query, onValueChange = { query = it }, singleLine = true,
                leadingIcon = { Icon(Icons.Filled.Search, null) },
                placeholder = { Text(if (sub == "todos") "Search to-dos" else "Search facts") },
                shape = RoundedCornerShape(16.dp),
                modifier = Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 6.dp),
            )
        }
        if (error.isNotEmpty()) Hint(error, Mx.Amber).also { Spacer(Modifier.height(4.dp)) }
        if (loading && data == null) {
            Box(Modifier.fillMaxWidth().padding(40.dp), contentAlignment = Alignment.Center) { CircularProgressIndicator() }
        }
        val d = data ?: return@Column
        val q = query.trim().lowercase()
        when (sub) {
            "todos" -> Todos(d.optJSONArray("todos").list().filter { q.isEmpty() || it.optString("text").lowercase().contains(q) },
                done = { id -> change("POST", "/todos/$id/done", "{}", "Marked done") },
                delete = { x ->
                    ask = Ask("Delete this to-do?", x.optString("text")) {
                        change("POST", "/memory/forget", JSONObject().put("todo", x.getInt("id")).toString(), "Deleted")
                    }
                })
            "facts" -> Facts(d.optJSONArray("facts").list().filter { q.isEmpty() || it.optString("text").lowercase().contains(q) },
                d.optInt("history")) { x ->
                ask = Ask("Forget this?", x.optString("text") + "\n\nIt is hidden at once and erased after 30 days.") {
                    change("POST", "/memory/forget", JSONObject().put("id", x.getInt("id")).toString(), "Forgotten")
                }
            }
            "profile" -> Profile(d.optString("profile")) { t ->
                change("PUT", "/memory/profile", t, "Profile saved", "text/markdown; charset=utf-8")
            }
            "approve" -> Pending(d.optJSONArray("pending").list()) { id, ok ->
                change("POST", "/memory/pending/$id", JSONObject().put("ok", ok).toString(),
                    if (ok) "Approved" else "Rejected: nothing changed")
            }
        }
    }

    ask?.let { a ->
        AlertDialog(
            onDismissRequest = { ask = null },
            title = { Text(a.title) },
            text = { Text(a.text) },
            confirmButton = { TextButton(onClick = { ask = null; a.yes() }) { Text("Yes", color = Mx.Bad) } },
            dismissButton = { TextButton(onClick = { ask = null }) { Text("Cancel") } },
            containerColor = Mx.CardHi,
        )
    }
}

private fun JSONArray?.list(): List<JSONObject> =
    if (this == null) emptyList() else (0 until length()).map { getJSONObject(it) }

private fun whenText(ms: Long) = SimpleDateFormat("EEE d MMM, h:mm a", Locale.getDefault()).format(Date(ms))

@Composable
private fun Todos(list: List<JSONObject>, done: (Int) -> Unit, delete: (JSONObject) -> Unit) {
    if (list.isEmpty()) {
        Empty("No open to-dos", "Say “remind me to…” to the pod.")
        return
    }
    LazyColumn(
        Modifier.fillMaxSize(), contentPadding = androidx.compose.foundation.layout.PaddingValues(14.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        items(list, key = { it.getInt("id") }) { x ->
            // swipe left to delete (asks first)
            val state = rememberSwipeToDismissBoxState(confirmValueChange = {
                if (it == SwipeToDismissBoxValue.EndToStart) delete(x)
                false
            })
            SwipeToDismissBox(
                state = state, enableDismissFromStartToEnd = false,
                backgroundContent = {
                    Box(
                        Modifier.fillMaxSize().background(Mx.Bad.copy(alpha = 0.25f), RoundedCornerShape(20.dp)).padding(end = 22.dp),
                        contentAlignment = Alignment.CenterEnd,
                    ) { Icon(Icons.Filled.Delete, "Delete", tint = Mx.Bad) }
                },
            ) {
                SectionCard {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Checkbox(
                            checked = false, onCheckedChange = { done(x.getInt("id")) },
                            colors = CheckboxDefaults.colors(uncheckedColor = Mx.Cyan),
                        )
                        Column(Modifier.padding(start = 6.dp)) {
                            Text(x.optString("text"), style = MaterialTheme.typography.titleMedium)
                            val whenLine = when {
                                !x.isNull("remind_at") -> "Reminder " + whenText(x.getLong("remind_at"))
                                !x.isNull("due") -> "Due " + x.optString("due")
                                else -> ""
                            }
                            val line = listOf(whenLine, if (x.optString("origin") == "claude") "from Claude" else "")
                                .filter { it.isNotEmpty() }.joinToString("  ·  ")
                            if (line.isNotEmpty()) Text(line, color = Mx.Dim, fontSize = 13.sp)
                        }
                    }
                }
            }
        }
        item { Hint("Tick to mark done. Swipe left to delete.") }
    }
}

@Composable
private fun Facts(list: List<JSONObject>, history: Int, forget: (JSONObject) -> Unit) {
    LazyColumn(
        Modifier.fillMaxSize(), contentPadding = androidx.compose.foundation.layout.PaddingValues(14.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        item {
            Hint("${list.size} things MiniMux knows" + (if (history > 0) "  ·  $history older versions kept" else "") +
                ". Tap one to forget it.")
        }
        items(list, key = { it.getInt("id") }) { x ->
            SectionCard(Modifier.clickable { forget(x) }) {
                Text(x.optString("text"), style = MaterialTheme.typography.bodyLarge)
                val important = x.optInt("important") == 1
                val tags = listOfNotNull(
                    x.optString("topic").takeIf { it.isNotEmpty() },
                    if (important) "important" else null,
                    if (x.optString("origin") == "claude") "from Claude" else null,
                )
                if (tags.isNotEmpty()) Text(tags.joinToString("  ·  "), color = if (important) Mx.Amber else Mx.Dim,
                    fontSize = 12.sp, modifier = Modifier.padding(top = 4.dp))
            }
        }
    }
}

@Composable
private fun Profile(profile: String, save: (String) -> Unit) {
    var text by remember(profile) { mutableStateOf(profile) }
    Column(Modifier.fillMaxSize().padding(14.dp)) {
        Hint("MiniMux reads this page with every question. Keep it short.")
        OutlinedTextField(
            value = text, onValueChange = { text = it }, shape = RoundedCornerShape(16.dp),
            modifier = Modifier.fillMaxWidth().heightIn(min = 220.dp).padding(top = 10.dp),
        )
        Button(onClick = { if (text.isNotBlank()) save(text.trim()) }, enabled = text != profile && text.isNotBlank(),
            modifier = Modifier.padding(top = 12.dp)) { Text("Save profile") }
    }
}

@Composable
private fun Pending(list: List<JSONObject>, decide: (Int, Boolean) -> Unit) {
    if (list.isEmpty()) {
        Empty("Nothing waiting", "Changes to important things (health, money, family) wait here for your OK.")
        return
    }
    LazyColumn(
        Modifier.fillMaxSize(), contentPadding = androidx.compose.foundation.layout.PaddingValues(14.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        items(list, key = { it.getInt("id") }) { x ->
            val p = x.optJSONObject("payload") ?: JSONObject()
            SectionCard {
                if (x.optString("origin") == "claude") Text("Asked by Claude", color = Mx.Dim, fontSize = 12.sp)
                if (x.optString("action") == "replace") {
                    Text("CHANGE", color = Mx.Amber, fontWeight = FontWeight.Bold, fontSize = 13.sp)
                    Text("From: " + x.optString("reason").removePrefix("was: "), color = Mx.Dim)
                    Text("To: " + p.optString("text"), style = MaterialTheme.typography.bodyLarge)
                } else {
                    Text("FORGET", color = Mx.Amber, fontWeight = FontWeight.Bold, fontSize = 13.sp)
                    Text(x.optString("reason").removePrefix("forget: "), style = MaterialTheme.typography.bodyLarge)
                }
                Row(Modifier.padding(top = 10.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    Button(onClick = { decide(x.getInt("id"), true) }) { Text("Approve") }
                    OutlinedButton(onClick = { decide(x.getInt("id"), false) }) { Text("Reject") }
                }
            }
        }
    }
}

@Composable
private fun Empty(title: String, body: String) {
    Column(Modifier.fillMaxWidth().padding(32.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        Text(title, style = MaterialTheme.typography.titleMedium)
        Text(body, color = Mx.Dim, modifier = Modifier.padding(top = 6.dp))
    }
}

private fun export(act: MainActivity, scope: CoroutineScope, snack: SnackbarHostState) {
    scope.launch {
        snack.showSnackbar("Exporting…")
        val r = withContext(Dispatchers.IO) { Brain.call(act, "GET", "/memory/export") }
        if (!r.ok) {
            snack.showSnackbar("Could not export (HTTP ${r.status})")
            return@launch
        }
        act.startActivity(Intent.createChooser(
            Intent(Intent.ACTION_SEND).setType("text/plain")  // text/markdown: most apps hide it
                .putExtra(Intent.EXTRA_SUBJECT, "MiniMux memory")
                .putExtra(Intent.EXTRA_TEXT, r.body),
            "Save or send the memory"
        ))
    }
}

@Suppress("unused")
private val keepColor = Color.Unspecified