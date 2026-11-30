// The headful fence. D00 T02 §10; the contract is in fence.h.

#include "fence.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>

namespace fence {

namespace {

Mode  g_mode             = Mode::Skip;
bool  g_open             = false;
bool  g_hasBaseline      = false;
DWORD g_baseline         = 0;

std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

bool TryLastInput(DWORD& out) {
    LASTINPUTINFO li{};
    li.cbSize = sizeof(li);
    if (!GetLastInputInfo(&li)) return false;
    out = li.dwTime;
    return true;
}

// A locked workstation, or any desktop but the user's, cannot take input.
bool Locked() {
    HDESK desk = OpenInputDesktop(0, FALSE, DESKTOP_SWITCHDESKTOP);
    if (!desk) return true;
    CloseDesktop(desk);
    return false;
}

std::string Clock(int minuteOfDay) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", minuteOfDay / 60, minuteOfDay % 60);
    return buf;
}

}  // namespace

bool InQuietHours(int minuteOfDay) { return minuteOfDay >= kQuietStart && minuteOfDay < kQuietEnd; }

Verdict Decide(const std::string& headfulEnv, const std::string& idleCollectEnv, int minuteOfDay,
               unsigned long idleMs, bool locked) {
    if (headfulEnv == "visible") return {Mode::Visible, "visible run requested (RESOLUTE_HEADFUL=visible)", false, 0};
    const bool collecting = idleCollectEnv == "1" || InQuietHours(minuteOfDay);
    if (!collecting)
        return {Mode::Skip,
                "headful: outside the quiet-hours window 02:00-06:50 local (now " + Clock(minuteOfDay) +
                    "); RESOLUTE_HEADFUL=visible runs it on demand",
                false, 0};
    if (locked)
        return {Mode::Skip, "headful: the session is locked, so no window can be shown; re-queued", false, 0};
    if (idleMs < kCollectIdleMs)
        return {Mode::Skip,
                "headful: the operator is active (last input " + std::to_string(idleMs / 1000) +
                    " s ago, under the " + std::to_string(kCollectIdleMs / 1000) +
                    " s a collecting case needs); re-queued",
                false, 0};
    if (idleCollectEnv == "1") return {Mode::Collect, "idle collection (RESOLUTE_IDLE_COLLECT=1)", false, 0};
    return {Mode::Collect, "quiet hours " + Clock(minuteOfDay), false, 0};
}

Verdict Now() {
    const std::string headfulEnv     = Env("RESOLUTE_HEADFUL");
    const std::string idleCollectEnv = Env("RESOLUTE_IDLE_COLLECT");
    SYSTEMTIME        st{};
    GetLocalTime(&st);
    const int minuteOfDay = st.wHour * 60 + st.wMinute;

    if (headfulEnv == "visible") return Decide(headfulEnv, idleCollectEnv, minuteOfDay, 0, false);

    DWORD sample = 0;
    if (!TryLastInput(sample)) {
        const bool collecting = idleCollectEnv == "1" || InQuietHours(minuteOfDay);
        if (!collecting) return Decide(headfulEnv, idleCollectEnv, minuteOfDay, 0, false);
        return {Mode::Skip, "headful: could not read last-input time; standing down", false, 0};
    }

    const unsigned long idle = GetTickCount() - sample;
    Verdict             v    = Decide(headfulEnv, idleCollectEnv, minuteOfDay, idle, Locked());
    v.hasInputSample         = true;
    v.inputBaseline          = sample;
    return v;
}

void Open(const Verdict& verdict) {
    g_mode = verdict.mode;
    g_open = verdict.mode != Mode::Skip;
    if (verdict.hasInputSample) {
        g_hasBaseline = true;
        g_baseline    = static_cast<DWORD>(verdict.inputBaseline);
    } else {
        DWORD sample  = 0;
        g_hasBaseline = TryLastInput(sample);
        g_baseline    = sample;
    }
}

void Open(Mode mode) {
    Verdict v{};
    v.mode = mode;
    Open(v);
}

void Close() {
    g_mode        = Mode::Skip;
    g_open        = false;
    g_hasBaseline = false;
    g_baseline    = 0;
}

bool Headful() { return g_open; }

bool InputResumed() {
    if (!g_open || g_mode != Mode::Collect) return false;
    if (!g_hasBaseline || Locked()) return true;
    DWORD now = 0;
    if (!TryLastInput(now)) return true;
    return now != g_baseline;
}

}  // namespace fence
