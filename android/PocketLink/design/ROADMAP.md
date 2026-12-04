# MiniMux and Epaper Dash assistant roadmap

The pod handles quick questions, capture, and alerts. The phone gives you the full context and controls. Start with the moments when you need to know what changed, decide what matters, or remember something before it slips away.

## One assistant across three surfaces

| Surface | Role | How it presents the same information |
| --- | --- | --- |
| **Epaper Dash** | Always-on desk display | Silent visual briefings, an at-a-glance dashboard, and an alert history. Favor readable summaries, clear priority, and a persistent view. |
| **MiniMux pod** | Portable assistant | Quick voice questions and capture, glanceable cards, and optional alert sounds or voice. Pick up missed items when the pod reconnects after sleep. |
| **MiniMux Link** | Phone app, connection hub, and control panel | Today, Inbox, Ask, and Settings. Configure rules and connections here, see delivery status, and manage what knowledge is available offline. |

- [ ] Use one event model for IDs, priority, source, timestamps, expiry, and alert reasons. Keep history and acknowledgement behavior consistent, with each surface choosing its own presentation.
- [ ] Apply the same alert rules and names across Epaper Dash and MiniMux. Track delivery separately per device and show when data is stale or a device was asleep.
- [ ] Build shared **Today** and **What changed?** summaries. Define the brief once, then render it as a silent desk view, glanceable pod view, or detailed phone view.
- [ ] Verify parity with a real market or weather alert, a reviewed protocol-security finding, and a calendar notice. Check that the dashboards agree on the event and history, and that the desk stays silent.

## First milestone · Today and Inbox

- [x] Build a standalone [Today and Inbox prototype](today-inbox.html) with sample alerts and working navigation, filters, details, snooze, and clear.
- [ ] Review the prototype on the S22 Ultra. Agree on the first-screen hierarchy, which alerts earn an interruption, and what the pod status needs to say.
- [ ] Build a read-only Today screen in Compose. Show pod state, battery and last sync, next event, priority tasks, and the latest brief. Give missing data and offline states useful labels.
- [ ] Add the Compose Inbox and alert detail. Group related BTC and risk-band events while retaining each event's source, time, and reason. Keep a history of cleared alerts.
- [ ] Add stable shared IDs and per-device receipts. Show **Received on phone**, **Delivered to pod**, and **Cleared** only when the corresponding event was observed. Sync acknowledgement on reconnect without replaying a cleared alert.
- [ ] Test one real event from publisher through the phone and Bluetooth pod. Cover delayed reconnect, retries, acknowledgement from each device, and an alert that expires while the pod is asleep.

Use four app destinations once the flows are ready. **Today** is the daily brief. **Inbox** is alert history and actions. **Ask** continues the pod conversation by text or voice. **Settings** groups Pod, Alert rules, Connections, and Memory & privacy. Keep the existing pairing and memory flows accessible through the rollout.

## Phone voice and local intelligence viability exercises

- [ ] **Generate voice on the phone to reduce cloud speech costs.** Try Android text-to-speech with an installed voice, and test playing it on the phone and relaying audio to the pod over Bluetooth. Include English and Latin American Spanish, online and in airplane mode. Compare the same answers against the current cloud voice for time to first audio, intelligibility, preference, phone battery and heat, Bluetooth reliability, and cost per 100 answers. Keep the current route available during the trial.
- [ ] **Try a lightweight model on the S22 Ultra.** Build a small, opt-in local cache from the app's notes, selected tasks and calendar entries, saved alerts, and last-known dashboard values. Start with local search and direct answers as the baseline. In airplane mode, run the same benchmark questions through search and a small local model. Compare answer accuracy, source citations, stale-data handling, response time, memory, storage, heat, and battery. Use realistic questions like “What’s next on my calendar?” and “Why did the last alert fire?”
- [ ] **Decide after measuring.** Define which data can be cached, how much to keep, and how to delete it. Label offline data with its last sync, and queue external actions for confirmation after reconnect. Choose voice quality, cost, and battery targets before deciding whether either experiment belongs in the app.

## Connections and context

- [ ] Finish Google setup in the app. Show access granted and last successful sync for Calendar, Tasks, and Gmail. Use Calendar and Tasks for commitments, Gmail for search and drafts, and a one-tap morning briefing for the most useful context.
- [ ] Add quick capture with a receipt. Repeat what was saved and when it is due. Queue or clearly report an offline capture and reconcile after reconnect.
- [ ] Connect reviewed the dashboard protocol-security findings to the shared alert feed alongside the existing Telegram path. Include affected protocol, checked time, source, and reason for the alert.
- [ ] Preserve the Epaper Dash publishers for weather, earthquakes, and other existing notices. Prototype solar alerts that explain production relative to weather and time of day.
- [ ] Pilot selective WhatsApp and Telegram intake with a small allowlist. Use sender-only previews by default. Keep drafts and external actions behind explicit confirmation.
- [ ] Show health and permissions for each connection in the app. Make disconnect and retention controls easy to find.

## Assistant ideas to prototype

- [ ] **What changed since I last checked?** A catch-up after a drive, meeting, or night asleep. Group related events, with individual items available on demand.
- [ ] **Why did you buzz?** Read the triggering rule, value, and source on the pod and show the evidence in the app.
- [ ] **What was I doing?** Save a short resume point with the last task, draft, and next step when leaving the desk.
- [ ] **Attention budget.** Give each rule or important sender the choice to interrupt, wait for the next check, or go into a digest. Keep phone delivery for chosen timely alerts while the pod sleeps.
- [ ] **Ask anywhere.** Continue the last conversation on phone or pod. Turn a useful answer into a note, task, or draft. Add fast follow-ups, then test offline capture and speech before committing to an offline model.
- [ ] **Sleep and reconnect.** Measure automatic sleep and the Bluetooth reconnect time on the S22 Ultra before scheduling pod wakeups outside quiet hours.

## Design constraints

Keep the pod's black, cyan, and illustrated alert motif. Use one expressive surface on Today and calm, readable rows for most of the app. For the prototype, all data is illustrative and stays in the browser tab. Delivery indicators and actions are examples of the proposed behavior.
