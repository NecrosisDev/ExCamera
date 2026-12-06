#pragma once
#include "settings_model.h"

namespace panel {
// One Settings form's pending values. The native form edits this copy and only
// hands it to the mod on Apply; Cancel restores the values it opened with.
class SettingsDraft {
public:
    ModSettings initial, value;
    void begin(const ModSettings& live) { initial = value = live; }
    bool step(int id, int direction) {
        if (!rowInfo(id).editable()) return false;
        value.step(id, direction);
        value.normalize();
        return true;
    }
    bool slider(int id, float position) {
        const auto& info = rowInfo(id);
        const auto& r = info.range;
        if (!info.editable() || !r.count || !info.value || !std::isfinite(position)) return false;
        const int at = std::clamp(int(std::lround(std::clamp(position,0.f,1.f)*float(r.count))),0,r.count);
        value.*(info.value) = r.inherit ? (at==0 ? 0 : fp::fovMin+(at-1)*r.step)
                                      : std::clamp(r.min+at*r.step,r.min,r.max);
        value.normalize();
        return true;
    }
    bool capture(int id, int key) {
        const auto& info = rowInfo(id);
        if (!info.editable() || info.kind!=RowInfo::keyList || !info.value ||
            !validSettingBinding(id, key)) return false;
        value.*(info.value)=key;
        value.normalize();
        return true;
    }
    // Defaults for a section's rows: every value a listed row's control edits (rowCompanion), not only the
    // row's own member. A hidden row is not shown, so it is not reset; sub-header markers are no rows at all.
    void resetRows(const int* rows, int count) {
        const ModSettings defaults;
        const auto restore = [&](int row) {
            const RowInfo& i = rowInfo(row);
            if (i.value) value.*i.value = defaults.*i.value;
            if (i.flag) value.*i.flag = defaults.*i.flag;
        };
        for (int k = 0; k < count; ++k) {
            if (rowHidden(rows[k])) continue;
            restore(rows[k]);
            if (rowCompanion(rows[k]) >= 0) restore(rowCompanion(rows[k]));
        }
        value.normalize();
    }
    // Live capabilities can change while the form stays open. The draft keeps
    // its edits but follows the current availability so rows enable or disable.
    bool refreshStatus(const ModSettings& live) {
        if (value.trackingStatus==live.trackingStatus && value.rawMouseFallback==live.rawMouseFallback &&
            value.manualDefenseAvailable==live.manualDefenseAvailable &&
            value.scriptRuntimeAvailable==live.scriptRuntimeAvailable && value.headsetLive==live.headsetLive &&
            value.unavailable==live.unavailable && value.faulted==live.faulted) return false;
        value.trackingStatus=live.trackingStatus;
        value.rawMouseFallback=live.rawMouseFallback;
        value.manualDefenseAvailable=live.manualDefenseAvailable;
        value.scriptRuntimeAvailable=live.scriptRuntimeAvailable;
        value.headsetLive=live.headsetLive;
        value.unavailable=live.unavailable;
        value.faulted=live.faulted;
        return true;
    }
    static float sliderPosition(const ModSettings& m,int id) {
        const auto& info=rowInfo(id);
        const auto& r=info.range;
        if (!r.count || !info.value) return 0.f;
        const int v=m.*(info.value);
        const int index=r.inherit ? (v ? 1+(v-fp::fovMin)/r.step : 0) :
            int(std::lround(double(v-r.min)/double(r.step)));
        return float(std::clamp(index,0,r.count))/float(r.count);
    }
};
// How one Settings form's draft ended, for the tabs the form hosts (the runtime's events: 1 applied,
// 2 cancelled, 4 closed). Each form is applied or cancelled once and then closed, however it went: Apply,
// Cancel, F8, Esc, the game closing the form, or F7.
class FormEnding {
public:
    static constexpr int applied = 1, cancelled = 2, closed = 4;
    void begin() { settled = false; }
    // Apply or Cancel: true when it is this form's first ending, so its event is sent.
    bool settle() {
        const bool first = !settled;
        settled = true;
        return first;
    }
    // The form is gone: the events still owed, in order. A cancel when nothing ended the draft, then closed.
    int close(int (&events)[2]) {
        int n = 0;
        if (settle()) events[n++] = cancelled;
        events[n++] = closed;
        return n;
    }
private:
    bool settled = true; // no form yet: only closed is owed
};
// The game's own Apply has run. member: the form is still on the desktop (1), gone (0), or the desktop could
// not be read (-1); applied: the form's own applied flag, read only while it is still there. A refusal
// leaves the form open with the flag clear, so a form that Apply itself has already closed was accepted.
enum class NativeApply { accepted, refused, unknown };
inline NativeApply nativeApplyResult(int member, bool applied) {
    if (member < 0) return NativeApply::unknown;
    return member == 0 || applied ? NativeApply::accepted : NativeApply::refused;
}
} // namespace panel
