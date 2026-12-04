package com.maxmetrics.pocketlink

import android.Manifest
import android.annotation.SuppressLint
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import android.os.BatteryManager
import android.os.Build
import android.util.Log
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.ParcelUuid
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.URL
import java.util.Calendar
import java.util.UUID
import java.util.concurrent.Executors
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit

/**
 * Keeps the Bluetooth link to the pod and relays its requests to the
 * internet. The pod decides everything; this only carries messages, and only
 * to our Workers (the allow list below). Protocol v3 adds a streamed answer
 * for the natural voice ("speak", see relaySpeak). Protocol v2: frames of
 * [type: 1 header, 2 body, 3 end, 4/5 receipts][message id][payload], plus
 * the pod's status (battery, mode), see the design notes,
 * Phase 7 and 7b.
 *
 * Phase 2b (the design notes): keeps the pod's token (TokenStore),
 * sets the reminders' alarms (Reminders), shows a reminder as a notification
 * with Done / Snooze and sends it to the pod ({"remind": {...}} on INFO), and
 * once a day at 8 pm says when memory changes wait for approval.
 */
@SuppressLint("MissingPermission")  // MainActivity asks for the permissions before starting this
class LinkService : Service() {

    companion object {
        const val TAG = "PocketLink"
        val SERVICE: UUID = UUID.fromString("7f3a0001-5b1e-4c2d-9a6f-3e8b2d1c4a50")
        val REQ: UUID = UUID.fromString("7f3a0002-5b1e-4c2d-9a6f-3e8b2d1c4a50")
        val RESP: UUID = UUID.fromString("7f3a0003-5b1e-4c2d-9a6f-3e8b2d1c4a50")
        val INFO: UUID = UUID.fromString("7f3a0004-5b1e-4c2d-9a6f-3e8b2d1c4a50")
        val STATUS: UUID = UUID.fromString("7f3a0006-5b1e-4c2d-9a6f-3e8b2d1c4a50")
        val CCCD: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

        // The only places the app will ever call.
        // The addresses come from minimux.properties (your brain and your feed).
        val ALLOWED: Map<String, String> = buildMap {
            if (BuildConfig.FEED_URL.isNotEmpty()) put("device", BuildConfig.FEED_URL)
            put("ask", BuildConfig.BRAIN_URL + "/ask")
            put("alerts", BuildConfig.BRAIN_URL + "/dashboard-alerts")
            put("speak", BuildConfig.BRAIN_URL + "/speak")
            // Phase 2b: the pod marks a reminder done or snoozed ("p": "12/done")
            put("todo", BuildConfig.BRAIN_URL + "/todos/")
        }
        private val TODO_PATH = Regex("^\\d{1,9}/(done|snooze|taken)$")
        /** Samples per voice frame: 4 header bytes + 500 data bytes, under Android's 512. */
        private const val VOICE_BLOCK = 1001

        const val PREFS = "link"
        const val KEY_POD = "pod"
        const val ACTION_FORGET = "forget"
        const val ACTION_MODE = "mode"  // extra "mode": "both", "phone" or "wifi"
        const val ACTION_REMIND = "remind"  // extras "id", "text" (from ReminderReceiver)
        const val ACTION_TODO = "todo"      // extras "id", "act": "done" | "snooze"
        const val ACTION_SYNC = "sync"      // read the reminders again (after a change in the app)
        private const val CHANNEL = "link"
        private const val CHANNEL_REMIND = "reminders"
        private const val CHANNEL_DIGEST = "memory_digest"
        private const val DIGEST_ID = 3
        const val REMIND_BASE = 1000  // notification id = 1000 + to-do id
        private const val SYNC_EVERY_MS = 5 * 60_000L  // the owner: reminders added through Claude arrive within 5 minutes
        private const val DIGEST_HOUR = 20
        private const val CHANNEL_ALERT = "pod_battery"
        private const val NOTE_ID = 1
        private const val ALERT_ID = 2
        private const val LOW_BATTERY = 15
        private const val INFO_EVERY_MS = 60_000L

        fun start(ctx: Context, action: String? = null, mode: String? = null) {
            val i = Intent(ctx, LinkService::class.java).setAction(action)
            if (mode != null) i.putExtra("mode", mode)
            ctx.startForegroundService(i)
        }

        fun hasPermissions(ctx: Context): Boolean =
            listOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT).all {
                ctx.checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED
            }
    }

    private val main = Handler(Looper.getMainLooper())
    private val net = Executors.newSingleThreadExecutor()
    // Phase 2b: the app's own memory calls, apart from the pod's requests, so a
    // slow sync never holds up a question
    private val memIo = Executors.newSingleThreadExecutor()
    private lateinit var bt: BluetoothManager
    private var gatt: BluetoothGatt? = null
    private var mtu = 23
    private var scanning = false
    private var autoGatt = false  // the link Android keeps reconnecting by itself

    // GATT operations run one at a time
    private val ops = ArrayDeque<Pair<Boolean, () -> Boolean>>()  // (waits for a callback, op)
    private var busy = false

    // the request being received from the pod
    private var rxId = -1
    private var rxHeader: JSONObject? = null
    private val rxBody = ByteArrayOutputStream()
    private var lowAlerted = false

    // ------------------------------------------------------------ lifecycle

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        bt = getSystemService(BluetoothManager::class.java)
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel(CHANNEL, "Pod link", NotificationManager.IMPORTANCE_LOW))
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL_ALERT, "Pod battery low", NotificationManager.IMPORTANCE_DEFAULT)
        )
        nm.createNotificationChannel(NotificationChannel(CHANNEL_REMIND, "Reminders", NotificationManager.IMPORTANCE_HIGH))
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL_DIGEST, "Memory changes to approve", NotificationManager.IMPORTANCE_LOW)
        )
        startForeground(NOTE_ID, note("Starting"), ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        registerReceiver(bondReceiver, IntentFilter(BluetoothDevice.ACTION_BOND_STATE_CHANGED))
        registerReceiver(btStateReceiver, IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED))
        main.postDelayed(infoTick, INFO_EVERY_MS)
        main.postDelayed(memoryTick, 5_000)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_FORGET -> {
                forget()
                return START_STICKY
            }
            ACTION_MODE -> setPodMode(intent.getStringExtra("mode") ?: "both")
            ACTION_REMIND -> showReminder(
                intent.getIntExtra("id", 0), intent.getStringExtra("text") ?: "Reminder", intent.getLongExtra("at", 0)
            )
            ACTION_TODO -> todoAct(intent.getIntExtra("id", 0), intent.getStringExtra("act") ?: "done")
            ACTION_SYNC -> syncSoon(500)
        }
        connectOrScan()
        return START_STICKY
    }

    override fun onDestroy() {
        main.removeCallbacksAndMessages(null)
        runCatching { unregisterReceiver(bondReceiver) }
        runCatching { unregisterReceiver(btStateReceiver) }
        gatt?.close()
        gatt = null
        net.shutdownNow()
        memIo.shutdownNow()
        super.onDestroy()
    }

    // ------------------------------------------------------------ status

    private fun note(text: String): Notification {
        val open = PendingIntent.getActivity(
            this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE
        )
        return Notification.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ic_note)
            .setContentTitle("MiniMux Link")
            .setContentText(text)
            .setContentIntent(open)
            .setOngoing(true)
            .build()
    }

    private fun setStatus(s: String, ready: Boolean = false, detail: String = "") {
        LinkState.status = s
        LinkState.ready = ready
        LinkState.detail = detail
        refreshNote()
    }

    /** The permanent notification: what is useful at a glance. */
    private fun refreshNote() {
        val b = LinkState.podBattery
        val text = if (LinkState.ready && b >= 0)
            "Pod connected · $b%" + if (LinkState.podUsb) " charging" else ""
        else LinkState.status
        // Same text, same notification: posting it again only wakes the phone (a wake lock and a
        // SystemUI redraw per post; 124 posts in 50 minutes were measured with batterystats).
        if (text == lastNoteText) return
        lastNoteText = text
        getSystemService(NotificationManager::class.java).notify(NOTE_ID, note(text))
    }

    private var lastNoteText: String? = null

    /** The pod's status (battery, USB, mode), sent on connect and on a change. */
    private fun onPodStatus(v: ByteArray) {
        val j = runCatching { JSONObject(String(v)) }.getOrNull() ?: return
        LinkState.podBattery = j.optInt("bat", -1)
        LinkState.podUsb = j.optBoolean("usb", false)
        LinkState.podMode = j.optString("mode", "")
        Log.i(TAG, "pod status $j")
        refreshNote()
        // one alert when the pod runs low (not while it charges)
        val bat = LinkState.podBattery
        val nm = getSystemService(NotificationManager::class.java)
        if (bat in 0 until LOW_BATTERY && !LinkState.podUsb && !lowAlerted) {
            lowAlerted = true
            val open = PendingIntent.getActivity(
                this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE
            )
            nm.notify(
                ALERT_ID, Notification.Builder(this, CHANNEL_ALERT)
                    .setSmallIcon(R.drawable.ic_note)
                    .setContentTitle("Pod battery low: $bat%")
                    .setContentText("Charge it soon, or it will turn off in your bag.")
                    .setContentIntent(open)
                    .setAutoCancel(true)
                    .build()
            )
        } else if (bat >= LOW_BATTERY + 10 || LinkState.podUsb) {
            if (lowAlerted) nm.cancel(ALERT_ID)
            lowAlerted = false
        }
    }

    /** Asks the pod to switch how it connects (the pod saves it and confirms). */
    private fun setPodMode(mode: String) {
        if (!LinkState.ready) {
            LinkState.detail = "The pod is not connected: change it on the pod (Menu > Connections)."
            return
        }
        write(INFO, JSONObject().put("mode", mode).toString().toByteArray(), noResponse = false)
        LinkState.podMode = mode  // shown at once; the pod's status confirms it
        if (mode == "wifi") setStatus("Pod switched to Wi-Fi only. Switch back on the pod.")
    }

    // ------------------------------------------------------------ reminders and approvals (Phase 2b)

    private fun syncSoon(delayMs: Long) {
        main.removeCallbacks(syncNow)
        main.postDelayed(syncNow, delayMs)
    }

    private val syncNow = Runnable { memIo.execute { runCatching { Reminders.sync(this) } } }

    /** Every 5 minutes: the reminders' alarms, and the 8 pm approval note. */
    private val memoryTick = object : Runnable {
        override fun run() {
            memIo.execute {
                runCatching { Reminders.sync(this@LinkService) }
                runCatching { digestCheck() }
            }
            main.postDelayed(this, SYNC_EVERY_MS)
        }
    }

    private fun digestCheck() {
        val c = Calendar.getInstance()
        val day = c.get(Calendar.YEAR) * 1000 + c.get(Calendar.DAY_OF_YEAR)
        if (c.get(Calendar.HOUR_OF_DAY) < DIGEST_HOUR || prefs().getInt("digestDay", 0) == day) return
        val r = Brain.call(this, "GET", "/memory/pending")
        if (!r.ok) return
        val n = runCatching { JSONObject(r.body).getJSONArray("pending").length() }.getOrDefault(0)
        prefs().edit().putInt("digestDay", day).apply()
        if (n == 0) return
        val open = PendingIntent.getActivity(
            this, 3, Intent(this, MainActivity::class.java).putExtra("tab", "approve"),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )
        getSystemService(NotificationManager::class.java).notify(
            DIGEST_ID, Notification.Builder(this, CHANNEL_DIGEST)
                .setSmallIcon(R.drawable.ic_note)
                .setContentTitle(if (n == 1) "1 memory change to approve" else "$n memory changes to approve")
                .setContentText("MiniMux waits for your OK before changing important things.")
                .setContentIntent(open)
                .setAutoCancel(true)
                .build()
        )
    }

    /** A reminder is due: a notification with Done / Snooze, and the pod buzzes. */
    private fun showReminder(id: Int, text: String, at: Long) {
        if (id <= 0) return
        if (at > 0 && Reminders.fired(this, id, at)) return  // already shown (alarm and sync both fired)
        if (at > 0) Reminders.markFired(this, id, at)
        fun act(a: String, code: Int) = PendingIntent.getForegroundService(
            this, id * 4 + code,
            Intent(this, LinkService::class.java).setAction(ACTION_TODO).putExtra("id", id).putExtra("act", a),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )
        val open = PendingIntent.getActivity(
            this, id * 4 + 3, Intent(this, MainActivity::class.java).putExtra("tab", "todos"), PendingIntent.FLAG_IMMUTABLE
        )
        getSystemService(NotificationManager::class.java).notify(
            REMIND_BASE + id, Notification.Builder(this, CHANNEL_REMIND)
                .setSmallIcon(R.drawable.ic_note)
                .setContentTitle(text)
                .setContentText("Reminder from MiniMux")
                .setContentIntent(open)
                .setCategory(Notification.CATEGORY_REMINDER)
                .addAction(Notification.Action.Builder(null, "Done", act("done", 1)).build())
                .addAction(Notification.Action.Builder(null, "Snooze 1 h", act("snooze", 2)).build())
                .build()
        )
        // the pod gets it now; if it can't (Wi-Fi only, away), the pod picks it
        // up over Wi-Fi instead, so only mark it taken when the pod has it
        if (LinkState.ready) {
            val j = JSONObject().put("remind", JSONObject().put("id", id).put("text", text.take(120)))
            write(INFO, j.toString().toByteArray(), noResponse = false) { ok ->
                if (ok) memIo.execute { Brain.call(this, "POST", "/todos/$id/taken", "{}") }
            }
        }
    }

    /** Done or Snooze from the notification (or the pod, through relay). */
    private fun todoAct(id: Int, act: String, fromPod: Boolean = false) {
        if (id <= 0) return
        getSystemService(NotificationManager::class.java).cancel(REMIND_BASE + id)
        if (!fromPod && LinkState.ready) {
            write(INFO, JSONObject().put("remind_off", id).toString().toByteArray(), noResponse = false)
        }
        if (!fromPod) memIo.execute {
            Brain.call(this, "POST", "/todos/$id/$act", if (act == "snooze") """{"minutes":60}""" else "{}")
            runCatching { Reminders.sync(this) }
        }
    }

    // ------------------------------------------------------------ finding the pod

    private fun prefs() = getSharedPreferences(PREFS, MODE_PRIVATE)

    private fun connectOrScan() {
        if (gatt != null || scanning) return
        if (!hasPermissions(this)) {
            setStatus("Open MiniMux Link to allow Bluetooth")
            return
        }
        val adapter = bt.adapter
        if (adapter == null || !adapter.isEnabled) {
            setStatus("Bluetooth is off", detail = "Turn Bluetooth on and the app reconnects to your pod by itself.")
            main.postDelayed({ connectOrScan() }, 15_000)
            return
        }
        val addr = prefs().getString(KEY_POD, null)
        if (addr != null) {
            // the paired pod: Android reconnects by itself whenever it is near
            setStatus("Waiting for your pod")
            autoGatt = true
            gatt = adapter.getRemoteDevice(addr).connectGatt(this, true, gattCb, BluetoothDevice.TRANSPORT_LE)
        } else {
            scan()
        }
    }

    private fun scan() {
        val scanner = bt.adapter?.bluetoothLeScanner
        if (scanner == null) {
            // Bluetooth is still starting up: try again in a moment instead of staying silent
            setStatus("Getting Bluetooth ready")
            main.postDelayed({ connectOrScan() }, 2_000)
            return
        }
        scanning = true
        setStatus("Looking for a pod nearby")
        val filter = ScanFilter.Builder().setServiceUuid(ParcelUuid(SERVICE)).build()
        val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
        scanner.startScan(listOf(filter), settings, scanCb)
        main.postDelayed({
            if (scanning) {
                runCatching { scanner.stopScan(scanCb) }  // throws if Bluetooth was switched off meanwhile
                scanning = false
                setStatus("No pod found. Is it on and nearby?")
            }
        }, 30_000)
    }

    private val scanCb = object : ScanCallback() {
        override fun onScanResult(callbackType: Int, result: ScanResult) {
            if (!scanning) return
            scanning = false
            runCatching { bt.adapter?.bluetoothLeScanner?.stopScan(this) }
            prefs().edit().putString(KEY_POD, result.device.address).apply()
            setStatus("Found your pod, connecting")
            autoGatt = false
            gatt = result.device.connectGatt(this@LinkService, false, gattCb, BluetoothDevice.TRANSPORT_LE)
        }
    }

    private fun forget() {
        val g = gatt
        val device = g?.device
        // tell the pod first, so it forgets this phone too (Phase 7b)
        if (g != null && LinkState.ready) {
            write(INFO, JSONObject().put("forget", true).toString().toByteArray(), noResponse = false)
        }
        // Phase 2b: the token and the reminders' alarms go with the pod
        TokenStore.clear(this)
        Reminders.clear(this)
        main.postDelayed({
            prefs().edit().remove(KEY_POD).apply()
            g?.disconnect()
            g?.close()
            if (gatt == g) gatt = null
            ops.clear()
            busy = false
            waiting = false
            // and Android's own pairing, so a new pairing starts clean
            val removed = device?.let { d ->
                runCatching { d.javaClass.getMethod("removeBond").invoke(d) as Boolean }.getOrDefault(false)
            } ?: false
            LinkState.podBattery = -1
            LinkState.podMode = ""
            setStatus(
                if (removed || device == null) "Forgot the pod. To pair again: pod Menu > Connections > Pair."
                else "Forgot the pod. Also remove MiniMux (or PocketMM) in Android's Bluetooth settings."
            )
        }, 600)
    }

    // ------------------------------------------------------------ pairing

    private val bondReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) {
            val state = i.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, -1)
            val prev = i.getIntExtra(BluetoothDevice.EXTRA_PREVIOUS_BOND_STATE, -1)
            when {
                state == BluetoothDevice.BOND_BONDING -> setStatus("Pairing: type the code shown on the pod")
                state == BluetoothDevice.BOND_BONDED -> main.post { setup() }
                state == BluetoothDevice.BOND_NONE && prev == BluetoothDevice.BOND_BONDING ->
                    setStatus("Pairing failed. Tap Connect to try again.")
            }
        }
    }

    // ------------------------------------------------------------ Bluetooth switched off or on

    // Android does not reliably tell the GATT callback when the phone's Bluetooth is turned
    // off, so the screen kept saying "Connected" (2026-12-01), and after Bluetooth came back
    // the old connection object never reconnected. Watch the adapter itself.
    private val btStateReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) {
            when (i.getIntExtra(BluetoothAdapter.EXTRA_STATE, -1)) {
                BluetoothAdapter.STATE_TURNING_OFF, BluetoothAdapter.STATE_OFF -> main.post { bluetoothWentOff() }
                BluetoothAdapter.STATE_ON -> main.postDelayed({ connectOrScan() }, 1_000)
            }
        }
    }

    private fun bluetoothWentOff() {
        if (scanning) {
            runCatching { bt.adapter?.bluetoothLeScanner?.stopScan(scanCb) }
            scanning = false
        }
        runCatching { gatt?.close() }
        gatt = null
        autoGatt = false
        ops.clear()
        busy = false
        waiting = false
        writeDone?.invoke(false)
        writeDone = null
        rxId = -1
        setStatus("Bluetooth is off", detail = "Turn Bluetooth on and the app reconnects to your pod by itself.")
    }

    // ------------------------------------------------------------ GATT

    private val gattCb = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            main.post {
                if (newState == BluetoothProfile.STATE_CONNECTED) {
                    setStatus("Connected, setting up")
                    g.requestMtu(517)
                } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                    // A late callback from a link we already dropped (Bluetooth switched off,
                    // Forget): close it and leave the current state and status alone.
                    if (g != gatt) {
                        runCatching { g.close() }
                        return@post
                    }
                    ops.clear()
                    busy = false
                    waiting = false
                    writeDone?.invoke(false)
                    writeDone = null
                    setStatus(
                        if (LinkState.podMode == "wifi") "The pod is on Wi-Fi only. Switch it on the pod to use the phone."
                        else "Pod out of range, waiting for it"
                    )
                    // An auto-connect link reconnects by itself. The first one
                    // (made right after the scan) does not: replace it.
                    if (!autoGatt) {
                        g.close()
                        gatt = null
                        main.postDelayed({ connectOrScan() }, 2_000)
                    }
                }
            }
        }

        override fun onMtuChanged(g: BluetoothGatt, m: Int, status: Int) {
            main.post {
                mtu = m
                // Android caches a paired device's services: after a pod update it
                // would not see new characteristics (the 7b status). Drop the cache.
                runCatching { g.javaClass.getMethod("refresh").invoke(g) }
                main.postDelayed({ g.discoverServices() }, 300)
            }
        }

        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
            main.post {
                if (g.getService(SERVICE) == null) {
                    setStatus("That device is not a MiniMux")
                    return@post
                }
                if (g.device.bondState == BluetoothDevice.BOND_BONDED) setup()
                else {
                    setStatus("Pairing: type the code shown on the pod")
                    g.device.createBond()
                }
            }
        }

        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) {
            main.post {
                writeDone?.invoke(status == BluetoothGatt.GATT_SUCCESS)
                writeDone = null
                opDone()
            }
        }

        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, status: Int) {
            main.post {
                if (d.uuid == CCCD && d.characteristic.uuid == REQ && status == BluetoothGatt.GATT_SUCCESS) {
                    setStatus("Connected to your pod", ready = true)
                    syncSoon(20_000)  // after the pod's first request has brought the token
                }
                opDone()
            }
        }

        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) {
            if (c.uuid == REQ) main.post { onFrame(value) }
            else if (c.uuid == STATUS) main.post { onPodStatus(value) }
        }

        @Deprecated("Android 12 and older call this one")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            @Suppress("DEPRECATION") val v = c.value ?: return
            if (c.uuid == REQ) main.post { onFrame(v.copyOf()) }
            else if (c.uuid == STATUS) main.post { onPodStatus(v.copyOf()) }
        }

        override fun onCharacteristicRead(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray, status: Int) {
            main.post {
                if (c.uuid == STATUS && status == BluetoothGatt.GATT_SUCCESS) onPodStatus(value)
                opDone()
            }
        }

        @Deprecated("Android 12 and older call this one")
        override fun onCharacteristicRead(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) {
            @Suppress("DEPRECATION") val v = c.value
            main.post {
                if (c.uuid == STATUS && status == BluetoothGatt.GATT_SUCCESS && v != null) onPodStatus(v.copyOf())
                opDone()
            }
        }
    }

    /** After pairing: say we are here (and online), then listen to the pod. */
    private fun setup() {
        val g = gatt ?: return
        val svc = g.getService(SERVICE) ?: return
        sendInfo()
        val req = svc.getCharacteristic(REQ) ?: return
        subscribe(g, req)
        // Phase 7b: the pod's status (a v1 pod has none)
        svc.getCharacteristic(STATUS)?.let { st ->
            subscribe(g, st)
            enqueue { g.readCharacteristic(st) }
        }
    }

    private fun subscribe(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
        enqueue {
            g.setCharacteristicNotification(c, true)
            val d = c.getDescriptor(CCCD) ?: return@enqueue false
            if (Build.VERSION.SDK_INT >= 33) {
                g.writeDescriptor(d, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) == BluetoothStatusCodes.SUCCESS
            } else {
                @Suppress("DEPRECATION")
                d.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
                @Suppress("DEPRECATION")
                g.writeDescriptor(d)
            }
        }
    }

    /**
     * GATT operations run one at a time. Most wait for Android's callback
     * before the next starts; a write without response on Android 13+ does
     * not (waits = false): Android takes it into its own buffer and says
     * BUSY when that is full (write() then waits a moment). Waiting for each
     * callback held the voice to ~0.75x the speed it plays, so long answers
     * broke up (2026-11-27, Kokoro: 17.5 s of speech took 23.4 s to arrive).
     */
    private fun enqueue(waits: Boolean = true, op: () -> Boolean) {
        ops.addLast(Pair(waits, op))
        next()
    }

    private fun next() {
        while (!busy && ops.isNotEmpty()) {
            busy = true
            val (waits, op) = ops.removeFirst()
            // It did not start (or Android refused it): go on instead of crashing the app.
            val started = try { op() } catch (e: Exception) {
                Log.w("PocketLink", "write refused: $e"); false
            }
            if (!started) {
                busy = false
                writeDone?.invoke(false)  // a write that never went out
                writeDone = null
            } else if (!waits) {
                busy = false  // no callback to wait for: on to the next one
                writeDone?.invoke(true)
                writeDone = null
            } else {
                waiting = true
            }
        }
    }

    private fun opDone() {
        // a late callback for a write that did not wait must not end the op in flight
        if (!waiting) return
        waiting = false
        busy = false
        next()
    }
    private var waiting = false

    // Phase 2b: called with true once a write with response is confirmed
    private var writeDone: ((Boolean) -> Unit)? = null

    private fun write(uuid: UUID, bytes: ByteArray, noResponse: Boolean, done: ((Boolean) -> Unit)? = null) {
        enqueue(waits = !(noResponse && Build.VERSION.SDK_INT >= 33)) {
            writeDone = done
            val g = gatt ?: return@enqueue false
            val c = g.getService(SERVICE)?.getCharacteristic(uuid) ?: return@enqueue false
            val type = if (noResponse) BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
            else BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
            if (Build.VERSION.SDK_INT >= 33) {
                var rc = g.writeCharacteristic(c, bytes, type)
                var tries = 0
                // Android is still busy with the last write: wait a moment, do not drop this one
                while (rc == BluetoothStatusCodes.ERROR_GATT_WRITE_REQUEST_BUSY && tries++ < 1000) {
                    Thread.sleep(3)
                    rc = g.writeCharacteristic(c, bytes, type)
                }
                if (rc != BluetoothStatusCodes.SUCCESS) Log.w(TAG, "write type ${bytes[0]} failed: $rc")
                rc == BluetoothStatusCodes.SUCCESS
            } else {
                @Suppress("DEPRECATION")
                c.writeType = type
                @Suppress("DEPRECATION")
                c.value = bytes
                @Suppress("DEPRECATION")
                g.writeCharacteristic(c)
            }
        }
    }

    // ------------------------------------------------------------ phone status

    private fun online(): Boolean {
        val cm = getSystemService(ConnectivityManager::class.java)
        val caps = cm.getNetworkCapabilities(cm.activeNetwork) ?: return false
        return caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED)
    }

    private fun battery(): Int =
        getSystemService(BatteryManager::class.java).getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY)

    private fun sendInfo() {
        val j = JSONObject().put("net", online()).put("bat", battery())
        write(INFO, j.toString().toByteArray(), noResponse = false)
    }

    private val infoTick = object : Runnable {
        override fun run() {
            if (LinkState.ready) sendInfo()
            // only a pod it still knows: after Forget, pairing waits for "Connect"
            if (gatt == null && !scanning && prefs().getString(KEY_POD, null) != null) connectOrScan()
            main.postDelayed(this, INFO_EVERY_MS)
        }
    }

    // ------------------------------------------------------------ relaying

    private fun onFrame(v: ByteArray) {
        if (v.size < 2) return
        val type = v[0].toInt()
        val id = v[1].toInt() and 0xFF
        if (type != 2) Log.i(TAG, "frame $type id $id (${v.size} B), have ${rxBody.size()} for id $rxId")
        when (type) {
            1 -> {
                rxId = id
                rxHeader = runCatching { JSONObject(String(v, 2, v.size - 2)) }.getOrNull()
                rxBody.reset()
                // a recording is coming: the fast link setting while it lasts
                // (len -1 = a live recording, still being made: faster answers, 2026-11-27)
                val len = rxHeader?.optInt("len") ?: 0
                if (len > 2000 || len < 0) {
                    gatt?.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH)
                }
            }
            2 -> if (id == rxId && v.size >= 6) {
                // a piece starts with its offset: keep it only if it is the next one
                val off = (v[2].toInt() and 0xFF) or ((v[3].toInt() and 0xFF) shl 8) or
                    ((v[4].toInt() and 0xFF) shl 16) or ((v[5].toInt() and 0xFF) shl 24)
                if (off == rxBody.size()) rxBody.write(v, 6, v.size - 6)
            }
            5 -> if (id == rxId) {
                // the pod asks how much arrived in order; it sends the rest again
                val n = rxBody.size()
                val r = byteArrayOf(4, id.toByte(), n.toByte(), (n shr 8).toByte(), (n shr 16).toByte(), (n shr 24).toByte())
                write(RESP, r, noResponse = true)
            }
            3 -> if (id == rxId) {
                val h = rxHeader ?: return
                val body = rxBody.toByteArray()
                rxId = -1
                main.postDelayed({ gatt?.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_BALANCED) }, 3_000)
                val want = h.optInt("len", -1)
                if (want >= 0 && body.size != want) {
                    // parts got lost on the way: say so instead of sending noise
                    LinkState.lastRelay = "incomplete: ${body.size} of $want bytes"
                    LinkState.lastRelayAt = System.currentTimeMillis()
                    respond(id, 400, """{"error":"Part of the recording got lost over Bluetooth. Try again."}""".toByteArray())
                    return
                }
                net.execute { relay(id, h, body) }
            }
        }
    }

    /** Runs on the network thread: one HTTPS call, then the answer to the pod. */
    /** Keeps the last question and answer for the app's Home (and over restarts). */
    private fun rememberAnswer(bytes: ByteArray) {
        val j = runCatching { JSONObject(String(bytes)) }.getOrNull() ?: return
        val text = j.optString("text")
        if (text.isEmpty()) return
        LinkState.lastHeard = j.optString("heard")
        LinkState.lastAnswer = text
        LinkState.lastAnswerAt = System.currentTimeMillis()
        j.optJSONObject("totals")?.optJSONObject("day")?.let {
            LinkState.askedToday = it.optInt("asks", -1)
            LinkState.spentToday = it.optDouble("usd", -1.0)
        }
        prefs().edit().putString("last_heard", LinkState.lastHeard).putString("last_answer", text)
            .putLong("last_answer_at", LinkState.lastAnswerAt).apply()
    }

    private fun relay(id: Int, h: JSONObject, body: ByteArray) {
        val worker = h.optString("w")
        var url = ALLOWED[worker]
        if (worker == "todo") {
            val p = h.optString("p")
            url = if (TODO_PATH.matches(p)) url + p else null
            if (url != null) {
                val tid = p.substringBefore('/').toInt()
                main.post { todoAct(tid, p.substringAfter('/'), fromPod = true) }
                syncSoon(3_000)
            }
        }
        if (url == null) {
            respond(id, 403, """{"error":"not allowed"}""".toByteArray())
            return
        }
        // Phase 2b: keep the pod's token (Keystore-encrypted) for the Memory screen
        h.optString("tok").takeIf { it.isNotEmpty() }?.let {
            val first = !Brain.hasToken(this)
            TokenStore.save(this, it)
            if (first) syncSoon(2_000)  // the first key (new install): read the reminders now
        }
        if (worker == "speak") {
            relaySpeak(id, url, h, body)
            return
        }
        var payload = body
        var ct = h.optString("ct")
        if (ct == "audio/adpcm") {
            payload = Adpcm.toWav(body)
            ct = "audio/wav"
        }
        val t0 = System.currentTimeMillis()
        try {
            val conn = URL(url).openConnection() as HttpURLConnection
            conn.connectTimeout = 10_000
            conn.readTimeout = 40_000
            val tok = h.optString("tok")
            if (tok.isNotEmpty()) conn.setRequestProperty("x-pod-token", tok)
            if (payload.isNotEmpty()) {
                conn.requestMethod = "POST"
                conn.doOutput = true
                conn.setRequestProperty("Content-Type", ct)
                conn.setFixedLengthStreamingMode(payload.size)
                conn.outputStream.use { it.write(payload) }
            }
            val status = conn.responseCode
            val bytes = (if (status < 400) conn.inputStream else conn.errorStream)?.use { it.readBytes() } ?: ByteArray(0)
            conn.disconnect()
            LinkState.relayed++
            val day = Calendar.getInstance().get(Calendar.DAY_OF_YEAR)
            if (day != LinkState.todayDay) {
                LinkState.todayDay = day
                LinkState.today = 0
            }
            LinkState.today++
            LinkState.lastRelay = "$worker: HTTP $status in ${System.currentTimeMillis() - t0} ms"
            LinkState.lastRelayAt = System.currentTimeMillis()
            respond(id, status, bytes)
            // the pod will ask for this answer's voice next: start fetching it now
            if (worker == "ask" && status == 200) {
                rememberAnswer(bytes)
                startPrefetch(h, bytes)
                // the brain learns in the background: a new reminder shows up a few seconds later
                syncSoon(15_000)
            }
        } catch (e: Exception) {
            LinkState.lastRelay = "$worker: ${e.javaClass.simpleName}"
            LinkState.lastRelayAt = System.currentTimeMillis()
            respond(id, 502, """{"error":"the phone could not reach the internet"}""".toByteArray())
        }
    }

    /**
     * The natural voice (protocol v3, 2026-11-25). The Worker streams 24 kHz
     * 16-bit PCM; this resamples it to 16 kHz, packs it as IMA ADPCM (6 times
     * smaller, about 8 KB/s) and sends each block to the pod as soon as it is
     * ready: a header with "stream":true, one block per body frame, then end.
     * Every block carries its own start state, so a lost frame is a short gap.
     *
     * To start talking sooner, the voice is fetched as soon as an answer passes
     * through here (prefetch, below); the pod's "speak" request then takes the
     * blocks already waiting instead of starting from scratch.
     */
    private class VoiceFetch(val text: String) {
        val blocks = LinkedBlockingQueue<ByteArray>()  // ADPCM blocks, then END
        @Volatile var status = 0                         // 0 = not answered yet
        @Volatile var error = ByteArray(0)
    }
    private val voiceEnd = ByteArray(0)
    @Volatile private var prefetch: VoiceFetch? = null

    /** Fetches the voice into f.blocks (on its own thread). */
    private fun fetchVoice(f: VoiceFetch, url: String, tok: String, body: ByteArray) {
        try {
            val conn = URL(url).openConnection() as HttpURLConnection
            conn.connectTimeout = 10_000
            conn.readTimeout = 20_000
            if (tok.isNotEmpty()) conn.setRequestProperty("x-pod-token", tok)
            conn.requestMethod = "POST"
            conn.doOutput = true
            conn.setRequestProperty("Content-Type", "application/json")
            conn.setFixedLengthStreamingMode(body.size)
            conn.outputStream.use { it.write(body) }
            val status = conn.responseCode
            if (status != 200) {
                f.error = conn.errorStream?.use { it.readBytes() } ?: ByteArray(0)
                conn.disconnect()
                f.status = status
                return
            }
            val srcRate = conn.getHeaderField("x-sample-rate")?.toIntOrNull() ?: 24000
            f.status = 200
            val enc = Adpcm.Encoder()
            // samples per frame from the link's size (2 + 4 header bytes, 2 samples per byte)
            val blockN = (2 * (minOf(mtu - 3, 512) - 2 - 4) + 1).coerceIn(41, VOICE_BLOCK)
            val block = ShortArray(blockN)
            var fill = 0
            // linear resampling srcRate -> 16 kHz
            val step = srcRate / 16000.0
            var pos = 0.0          // next output position, in input samples
            var index = 0L         // input samples seen
            var prev = 0
            var carry = -1         // an odd byte from the last read
            val buf = ByteArray(4096)
            conn.inputStream.use { input ->
                while (true) {
                    val n = input.read(buf)
                    if (n < 0) break
                    var i = 0
                    while (i < n) {
                        val lo: Int
                        val hi: Int
                        if (carry >= 0) { lo = carry; hi = buf[i].toInt() and 0xFF; carry = -1; i += 1 }
                        else if (i + 1 < n) { lo = buf[i].toInt() and 0xFF; hi = buf[i + 1].toInt() and 0xFF; i += 2 }
                        else { carry = buf[i].toInt() and 0xFF; i += 1; continue }
                        val v = ((hi shl 8) or lo).toShort().toInt()
                        while (pos <= index) {
                            val frac = pos - (index - 1)
                            block[fill++] = (prev + (v - prev) * frac).toInt().coerceIn(-32768, 32767).toShort()
                            pos += step
                            if (fill == blockN) { f.blocks.put(enc.block(block, fill)); fill = 0 }
                        }
                        prev = v
                        index++
                    }
                }
            }
            conn.disconnect()
            if (fill > 1) f.blocks.put(enc.block(block, fill))
        } catch (e: Exception) {
            Log.w(TAG, "voice fetch failed: $e")
            if (f.status == 0) f.status = -1
        } finally {
            f.blocks.put(voiceEnd)
        }
    }

    /** An answer just went to the pod: start fetching its voice right away. */
    private fun startPrefetch(h: JSONObject, answer: ByteArray) {
        val j = runCatching { JSONObject(String(answer)) }.getOrNull() ?: return
        val text = j.optString("text")
        if (text.isEmpty()) return
        val f = VoiceFetch(text)
        prefetch = f
        val body = JSONObject().put("text", text).put("lang", j.optString("lang", "en")).toString().toByteArray()
        val tok = h.optString("tok")
        Thread({ fetchVoice(f, ALLOWED.getValue("speak"), tok, body) }, "voice").start()
    }

    private fun relaySpeak(id: Int, url: String, h: JSONObject, body: ByteArray) {
        val t0 = System.currentTimeMillis()
        fun frame(type: Int, payload: ByteArray): ByteArray {
            val f = ByteArray(2 + payload.size)
            f[0] = type.toByte(); f[1] = id.toByte()
            System.arraycopy(payload, 0, f, 2, payload.size)
            return f
        }
        fun send(type: Int, payload: ByteArray) = main.post { write(RESP, frame(type, payload), noResponse = true) }
        val text = runCatching { JSONObject(String(body)).optString("text") }.getOrDefault("")
        // the voice already on its way (prefetched), or fetch it now
        var f = prefetch?.takeIf { it.text == text && it.status >= 0 }
        prefetch = null
        val reused = f != null
        if (f == null) {
            val fresh = VoiceFetch(text)
            Thread({ fetchVoice(fresh, url, h.optString("tok"), body) }, "voice").start()
            f = fresh
        }
        try {
            val waitUntil = System.currentTimeMillis() + 20_000
            while (f.status == 0 && System.currentTimeMillis() < waitUntil) Thread.sleep(10)
            if (f.status != 200) {
                LinkState.lastRelay = "speak: HTTP ${f.status}"
                LinkState.lastRelayAt = System.currentTimeMillis()
                respond(id, if (f.status > 0) f.status else 502,
                    if (f.error.isNotEmpty()) f.error else """{"error":"the phone could not get the voice"}""".toByteArray())
                return
            }
            main.post { gatt?.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH) }
            send(1, JSONObject().put("id", id).put("status", 200).put("stream", true)
                .put("ct", "audio/adpcm16k").toString().toByteArray())
            var sent = 0
            while (true) {
                val b = f.blocks.poll(20, TimeUnit.SECONDS) ?: break
                if (b === voiceEnd) break
                send(2, b)
                sent++
            }
            send(3, ByteArray(0))
            main.postDelayed({ gatt?.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_BALANCED) }, 3_000)
            LinkState.relayed++
            LinkState.lastRelay = "speak: $sent voice blocks in ${System.currentTimeMillis() - t0} ms" +
                if (reused) " (fetched early)" else ""
            LinkState.lastRelayAt = System.currentTimeMillis()
            Log.i(TAG, LinkState.lastRelay)
        } catch (e: Exception) {
            Log.w(TAG, "speak failed: $e")
            LinkState.lastRelay = "speak: ${e.javaClass.simpleName}"
            LinkState.lastRelayAt = System.currentTimeMillis()
            respond(id, 502, """{"error":"the phone could not get the voice"}""".toByteArray())
        }
    }

    private fun respond(id: Int, status: Int, bytes: ByteArray) {
        main.post {
            // A frame is 2 bytes + data and Android refuses writes over 512 bytes.
            val chunk = (mtu - 3 - 2).coerceIn(20, 510)
            fun frame(type: Int, payload: ByteArray, from: Int = 0, n: Int = payload.size): ByteArray {
                val f = ByteArray(2 + n)
                f[0] = type.toByte(); f[1] = id.toByte()
                System.arraycopy(payload, from, f, 2, n)
                return f
            }
            val header = JSONObject().put("id", id).put("status", status).put("len", bytes.size)
            write(RESP, frame(1, header.toString().toByteArray()), noResponse = true)
            var off = 0
            while (off < bytes.size) {
                val n = minOf(chunk, bytes.size - off)
                write(RESP, frame(2, bytes, off, n), noResponse = true)
                off += n
            }
            write(RESP, frame(3, ByteArray(0)), noResponse = true)
        }
    }
}