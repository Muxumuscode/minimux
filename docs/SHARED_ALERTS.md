# Connect your own alert publisher

MiniMux accepts events from a desk display, home dashboard, or monitoring job. An awake pod checks for events during its usual refresh over MiniMux Link on Android or directly over Wi-Fi. A pod in deep sleep checks after waking. The pod stores received notices until you clear them on the device.

## Enable the private feed

1. Set up the brain worker and apply its D1 migrations using the [build guide](BUILD_GUIDE.md). The alert table is created by `0006_dashboard_alerts.sql`.
2. From `workers/pod-assistant`, run `wrangler secret put DASHBOARD_ALERT_TOKEN` and enter a new random publisher key. Deploy the worker. Keep the key on the trusted publishing device or service.
3. Point the publisher at your brain worker’s HTTPS `/dashboard-alerts` endpoint. The publishing key goes in the `x-alert-token` header. MiniMux Link and the pod already use their configured pod token to read.

## Event format

Send `POST /dashboard-alerts` with `Content-Type: application/json` and up to 16 events in the `alerts` array. This example represents a practice event. At send time, set `expiresAt` to a future Unix timestamp in seconds.

```json
{
  "alerts": [
    {
      "id": "desk:test:001",
      "category": "weather",
      "severity": "notice",
      "title": "Weather demo",
      "text": "Test only. Check the weather card.",
      "detail": "Practice notice",
      "expiresAt": 1800000000
    }
  ]
}
```

Use a stable ID for retries of the same event and a new one for a new occurrence. IDs accept up to 47 letters, digits, underscores, periods, colons, or hyphens. Severity is `notice` or `alert`. The private feed returns up to 24 active items, with alerts first. Set a useful expiry so the device can skip stale events on reconnect.

The Epaper Dash integration uses the same contract for its silent desk view. Its firmware and personal integrations live in a separate project. See the [joint roadmap](../android/PocketLink/design/ROADMAP.md) for shared history, delivery receipts, and the phone redesign.
