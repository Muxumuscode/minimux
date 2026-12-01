package com.maxmetrics.pocketlink

import android.app.AlarmManager
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.util.Log
import org.json.JSONObject

/**
 * Phase 2b reminders on the phone. sync() reads the open reminders from the
 * brain and sets one Android alarm per reminder (exact when the phone allows
 * it, otherwise Android's nearest slot). A reminder already due and not yet
 * shown fires at once. When an alarm goes off, ReminderReceiver hands it to
 * LinkService, which shows the notification and tells the pod.
 */
object Reminders {
    private const val PREFS = "reminders"
    private const val KEY_SET = "set"     // "id:at" of the alarms we set
    private const val KEY_FIRED = "fired2" // "id:at" of the reminders this phone already showed

    // kept as one ordered string ("id:at,id:at,..."), newest last, so the
    // oldest are the ones dropped
    private fun firedList(ctx: Context): List<String> =
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(KEY_FIRED, "")!!.split(',').filter { it.isNotEmpty() }

    fun fired(ctx: Context, id: Int, at: Long): Boolean = "$id:$at" in firedList(ctx)

    fun markFired(ctx: Context, id: Int, at: Long) {
        val list = (firedList(ctx) + "$id:$at").takeLast(60)
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(KEY_FIRED, list.joinToString(",")).apply()
    }

    fun exactAllowed(ctx: Context): Boolean =
        ctx.getSystemService(AlarmManager::class.java).canScheduleExactAlarms()

    private fun pending(ctx: Context, id: Int, text: String? = null, at: Long = 0): PendingIntent {
        val i = Intent(ctx, ReminderReceiver::class.java).setAction("remind:$id").putExtra("id", id).putExtra("at", at)
        if (text != null) i.putExtra("text", text)
        return PendingIntent.getBroadcast(ctx, id, i, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
    }

    /** Call from a background thread. Returns how many alarms are set, or -1. */
    fun sync(ctx: Context): Int {
        val r = Brain.call(ctx, "GET", "/todos/upcoming")
        if (!r.ok) return -1
        val j = runCatching { JSONObject(r.body) }.getOrNull() ?: return -1
        val now = j.optLong("now", System.currentTimeMillis())
        val list = j.optJSONArray("reminders") ?: return -1
        val am = ctx.getSystemService(AlarmManager::class.java)
        val prefs = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        val old = prefs.getStringSet(KEY_SET, emptySet())!!.toMutableSet()
        val keep = mutableSetOf<String>()
        val open = mutableSetOf<Int>()
        for (k in 0 until list.length()) {
            val x = list.getJSONObject(k)
            val id = x.getInt("id")
            open += id
            val at = x.getLong("remind_at")
            val taken = x.optLong("reminded", 0)
            val text = x.optString("text")
            if (at <= now) {
                // due already (the phone was off or away): show it now, once
                if (taken < at && !fired(ctx, id, at)) ReminderReceiver.fire(ctx, id, text, at)
                continue
            }
            val tag = "$id:$at"
            keep += tag
            if (tag in old) continue
            val pi = pending(ctx, id, text, at)
            if (exactAllowed(ctx)) am.setExactAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, at, pi)
            else am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, at, pi)
        }
        // alarms for reminders that were done, deleted or moved
        for (tag in old - keep) {
            val id = tag.substringBefore(':').toIntOrNull() ?: continue
            if (keep.none { it.startsWith("$id:") }) am.cancel(pending(ctx, id))
        }
        prefs.edit().putStringSet(KEY_SET, keep).apply()
        // a reminder already showing whose to-do was done or snoozed elsewhere
        // (the Memory screen, the pod, Claude, by voice): take it away
        val nm = ctx.getSystemService(NotificationManager::class.java)
        for (sb in nm.activeNotifications) {
            val id = sb.id - LinkService.REMIND_BASE
            if (sb.id > LinkService.REMIND_BASE && id !in open) nm.cancel(sb.id)
        }
        Log.i(LinkService.TAG, "reminders: ${keep.size} set")
        return keep.size
    }

    /**
     * Android drops every alarm when the phone restarts or the app is updated, but our own
     * list still says they are set, so sync() would skip them and no reminder would ring on
     * time. Forget the list: the next sync() sets every alarm again.
     */
    fun forgetArmed(ctx: Context) {
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().remove(KEY_SET).apply()
    }

    fun clear(ctx: Context) {
        val am = ctx.getSystemService(AlarmManager::class.java)
        val prefs = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        for (tag in prefs.getStringSet(KEY_SET, emptySet())!!) {
            tag.substringBefore(':').toIntOrNull()?.let { am.cancel(pending(ctx, it)) }
        }
        prefs.edit().clear().apply()
    }
}

/** An alarm went off: LinkService shows it and tells the pod. */
class ReminderReceiver : BroadcastReceiver() {
    companion object {
        fun fire(ctx: Context, id: Int, text: String, at: Long) {
            val i = Intent(ctx, LinkService::class.java).setAction(LinkService.ACTION_REMIND)
                .putExtra("id", id).putExtra("text", text).putExtra("at", at)
            ctx.startForegroundService(i)
        }
    }

    override fun onReceive(ctx: Context, i: Intent) {
        fire(ctx, i.getIntExtra("id", 0), i.getStringExtra("text") ?: "Reminder", i.getLongExtra("at", 0))
    }
}