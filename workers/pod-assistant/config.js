// Who MiniMux belongs to, and where. Everything personal comes from the
// Worker's settings ([vars] in wrangler.toml), nothing is written into the
// code (public repo plan, the design notes, 2026-11-29):
//
//   OWNER_NAME       "the owner"                      what the assistant calls its owner
//   OWNER_ABOUT      "an economist"             one phrase about them (optional)
//   OWNER_PLACE      "Your city, your country"
//   OWNER_LANGUAGES  "English or Spanish"       what they speak to it in
//   TIMEZONE         "Your/Zone"    an IANA name (daylight saving is handled)
//   FEED_URL         ""                         the dashboard feed the brain reads as
//                                               "live data" (empty = none)
//   FEED_LABEL       "the dashboard feed"       what the live data is, in a few words, so the
//                                               assistant knows when a question is about it
//
// The Worker calls setConfig(env) at the start of every request; the time
// helpers below then use that zone.

let C = {
  name: "the owner",
  about: "",
  place: "",
  languages: "English or Spanish",
  tz: "UTC",
  feedUrl: "",
  feedLabel: "the dashboard feed",
};

export function setConfig(env) {
  C = {
    name: String(env.OWNER_NAME || "the owner").trim(),
    about: String(env.OWNER_ABOUT || "").trim(),
    place: String(env.OWNER_PLACE || "").trim(),
    languages: String(env.OWNER_LANGUAGES || "English or Spanish").trim(),
    tz: String(env.TIMEZONE || "UTC").trim(),
    feedUrl: String(env.FEED_URL || "").trim(),
    feedLabel: String(env.FEED_LABEL || "the dashboard feed").trim(),
  };
  fmt = null;  // the formatter belongs to the zone
}

export const owner = () => C;
export const tzName = () => C.tz;

// "the owner's" / "the owner's"
export const possessive = () => (/s$/i.test(C.name) ? `${C.name}'` : `${C.name}'s`);

// "an economist in Your city, your country" (whatever is set)
export function ownerLine() {
  const parts = [C.about, C.place ? `${C.about ? "in " : "lives in "}${C.place}` : ""].filter(Boolean);
  return parts.length ? `${C.name} is ${parts.join(" ")}.` : "";
}

// ---------------------------------------------------------------- time zone

let fmt = null;
function formatter() {
  return fmt || (fmt = new Intl.DateTimeFormat("en-US", {
    timeZone: C.tz, hourCycle: "h23",
    year: "numeric", month: "2-digit", day: "2-digit", hour: "2-digit", minute: "2-digit", second: "2-digit",
  }));
}

// The zone's offset from UTC at this moment, in ms (-4 h for local,
// -5 or -4 h for New York depending on the date).
export function tzOffsetMs(utcMs) {
  const whole = Math.floor(utcMs / 1000) * 1000;
  const p = {};
  for (const x of formatter().formatToParts(new Date(whole))) p[x.type] = x.value;
  const wall = Date.UTC(+p.year, +p.month - 1, +p.day, +p.hour % 24, +p.minute, +p.second);
  return wall - whole;
}

// "YYYY-MM-DD" and "YYYY-MM-DD HH:MM" in the zone
export const localDay = ms => new Date(ms + tzOffsetMs(ms)).toISOString().slice(0, 10);
export const localText = ms => new Date(ms + tzOffsetMs(ms)).toISOString().slice(0, 16).replace("T", " ");

// A wall-clock time in the zone -> ms (the offset is looked up at that moment,
// so a time after a daylight-saving change is right too).
export function wallToUtc(y, mo, d, h, mi) {
  const asUtc = Date.UTC(y, mo - 1, d, h, mi);
  let ms = asUtc - tzOffsetMs(asUtc);
  ms = asUtc - tzOffsetMs(ms);
  return ms;
}

// "-04:00" for the zone at that wall time (for Google Calendar's RFC 3339).
export function offsetAt(day, hm = "00:00") {
  const [y, mo, d] = day.split("-").map(Number);
  const [h, mi] = hm.split(":").map(Number);
  const off = tzOffsetMs(wallToUtc(y, mo, d, h, mi));
  const a = Math.abs(off) / 60000;
  return `${off < 0 ? "-" : "+"}${String(Math.floor(a / 60)).padStart(2, "0")}:${String(a % 60).padStart(2, "0")}`;
}

// "Friday, November 27, 2026 at 9:05 PM"
export const longLocal = ms =>
  new Date(ms).toLocaleString("en-US", { timeZone: C.tz, dateStyle: "full", timeStyle: "short" });
