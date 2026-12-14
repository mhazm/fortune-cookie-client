#include "ui/cabin_hud.hpp"

#include "core/config_manager.hpp"
#include "core/logger.hpp"
#include "core/radio_link.hpp"
#include "core/telemetry_state.hpp"

#include <windows.h>
#include "imgui.h"
#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <thread>
#include <vector>

namespace nismara::ui {

namespace {

using json = nlohmann::json;

std::string SafeStr(const json& j, const char* key, const std::string& def) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_string()) return def;
    return j[key].get<std::string>();
}

bool SafeBool(const json& j, const char* key, bool def) {
    if (!j.is_object() || !j.contains(key)) return def;
    const auto& v = j[key];
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number_integer()) return v.get<int>() != 0;
    return def;
}

int SafeInt(const json& j, const char* key, int def) {
    if (!j.is_object() || !j.contains(key)) return def;
    const auto& v = j[key];
    if (v.is_number_integer()) return v.get<int>();
    if (v.is_number()) return static_cast<int>(v.get<double>());
    return def;
}

float SafeFloat(const json& j, const char* key, float def) {
    if (!j.is_object() || !j.contains(key)) return def;
    const auto& v = j[key];
    if (v.is_number()) return static_cast<float>(v.get<double>());
    return def;
}

ImVec4 HexToImVec4(const std::string& hex, float alpha, const ImVec4& fallback) {
    if (hex.size() == 7 && hex[0] == '#') {
        unsigned int r = 0, g = 0, b = 0;
        if (std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b) == 3) {
            return ImVec4(
                static_cast<float>(r) / 255.0f,
                static_cast<float>(g) / 255.0f,
                static_cast<float>(b) / 255.0f,
                alpha);
        }
    }
    return ImVec4(fallback.x, fallback.y, fallback.z, alpha);
}

std::string FormatGear(int32_t gear) {
    if (gear == 0) return "N";
    if (gear < 0) return "R" + std::to_string(-gear);
    return "D" + std::to_string(gear);
}

std::string FormatShortDuration(int32_t total_min) {
    const int32_t abs_m = std::max<int32_t>(1, std::abs(total_min));
    const int32_t h = abs_m / 60;
    const int32_t m = abs_m % 60;
    char buf[32];
    if (h > 0 && m > 0) {
        std::snprintf(buf, sizeof(buf), "%dh %02dm", h, m);
    } else if (h > 0) {
        std::snprintf(buf, sizeof(buf), "%dh", h);
    } else {
        std::snprintf(buf, sizeof(buf), "%dm", m);
    }
    return buf;
}

std::string FormatGameClock(uint32_t game_time_minutes) {
    static const char* kDays[7] = {"Sen", "Sel", "Rab", "Kam", "Jum", "Sab", "Min"};
    const uint32_t day_idx = (game_time_minutes / 1440u) % 7u;
    const uint32_t rem = game_time_minutes % 1440u;
    const uint32_t hh = rem / 60u;
    const uint32_t mm = rem % 60u;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%s %02u:%02u", kDays[day_idx], hh, mm);
    return buf;
}

std::string FormatRealClock() {
    std::time_t now = std::time(nullptr);
    std::tm local_tm = {};
    localtime_s(&local_tm, &now);
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M", &local_tm);
    return buf;
}

struct MilesBadgeInfo {
    std::string label;
    ImVec4 color;
    bool blink{false};
};

MilesBadgeInfo ComputeMilesBadge(const nismara::core::TelemetrySnapshot& s) {
    const ImVec4 col_green(0.20f, 0.83f, 0.60f, 1.0f);
    const ImVec4 col_amber(0.98f, 0.75f, 0.14f, 1.0f);
    const ImVec4 col_orange(0.98f, 0.45f, 0.18f, 1.0f);
    const ImVec4 col_red(0.97f, 0.32f, 0.32f, 1.0f);

    if (s.sustained_invalid_stats) {
        return {"Invalid", col_red, true};
    }
    if (s.invalid_speed_continuous_sec > 0.15f) {
        const int rem = std::max(1, static_cast<int>(std::ceil(s.invalid_grace_limit_sec - s.invalid_speed_continuous_sec)));
        return {"Overspeed " + std::to_string(rem) + "s", col_red, true};
    }
    if (s.sustained_race_miles) {
        return {"Race Miles", col_orange, false};
    }
    if (s.overspeed_continuous_sec > 0.15f) {
        const int rem = std::max(1, static_cast<int>(std::ceil(s.speed_grace_limit_sec - s.overspeed_continuous_sec)));
        return {"Cooldown " + std::to_string(rem) + "s", col_amber, true};
    }
    return {"Real Miles", col_green, false};
}

struct DrivingStyleInfo {
    const char* grade;
    const char* label;
    int score;
    ImVec4 color;
};

DrivingStyleInfo ComputeDrivingStyle(const nismara::core::TelemetrySnapshot& s) {
    const float max_dmg_pct = std::max({
        s.job_accum_vehicle_damage * 100.0f,
        s.job_accum_trailer_damage * 100.0f,
        s.job_accum_cargo_damage * 100.0f,
    });
    const float raw = std::clamp(s.comfort_score - max_dmg_pct * 0.5f, 0.0f, 100.0f);
    const int score = static_cast<int>(std::lround(raw));

    if (score >= 95) return {"S", "Sangat Halus", score, ImVec4(0.20f, 0.83f, 0.60f, 1.0f)};
    if (score >= 85) return {"A", "Halus", score, ImVec4(0.22f, 0.74f, 0.97f, 1.0f)};
    if (score >= 70) return {"B", "Cukup", score, ImVec4(0.98f, 0.75f, 0.14f, 1.0f)};
    if (score >= 50) return {"C", "Agresif", score, ImVec4(0.98f, 0.45f, 0.18f, 1.0f)};
    return {"D", "Kasar", score, ImVec4(0.97f, 0.32f, 0.32f, 1.0f)};
}

ImVec4 DamagePctColor(float pct) {
    if (pct <= 1.0f) return ImVec4(0.20f, 0.83f, 0.60f, 1.0f);
    if (pct <= 10.0f) return ImVec4(0.98f, 0.75f, 0.14f, 1.0f);
    return ImVec4(0.97f, 0.32f, 0.32f, 1.0f);
}

ImVec4 SatisfactionPctColor(float pct) {
    if (pct >= 80.0f) return ImVec4(0.20f, 0.83f, 0.60f, 1.0f);
    if (pct >= 60.0f) return ImVec4(0.98f, 0.75f, 0.14f, 1.0f);
    return ImVec4(0.97f, 0.32f, 0.32f, 1.0f);
}

enum class HudVehicleKind {
    Truck,
    Car,
    Coach
};

HudVehicleKind DetectHudVehicleKind(
    const nismara::core::TelemetrySnapshot& snap,
    const nismara::core::DriverAccountProfile& acc,
    bool is_ats) {
    if (snap.job_active) {
        if (snap.job_category == "coach") return HudVehicleKind::Coach;
        if (snap.job_category == "car") return HudVehicleKind::Car;
    }

    if (acc.active_fleet_index >= 0 &&
        static_cast<size_t>(acc.active_fleet_index) < acc.fleets.size()) {
        std::string mt = acc.fleets[static_cast<size_t>(acc.active_fleet_index)].model_type;
        std::transform(mt.begin(), mt.end(), mt.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
        if (mt == "bus" || mt == "coach") return HudVehicleKind::Coach;
        if (mt == "car" || mt == "van") return HudVehicleKind::Car;
    }

    std::string sig = snap.truck_in_game_id + " " + snap.truck_brand + " " + snap.truck_name;
    std::transform(sig.begin(), sig.end(), sig.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });

    if (sig.find("coach") != std::string::npos ||
        sig.find("lions_24") != std::string::npos ||
        sig.find("tourismo") != std::string::npos ||
        sig.find("skyliner") != std::string::npos ||
        sig.find("tourliner") != std::string::npos ||
        sig.find("irizar") != std::string::npos ||
        sig.find("touring") != std::string::npos ||
        sig.find("setra") != std::string::npos ||
        sig.find("bus") != std::string::npos) {
        return HudVehicleKind::Coach;
    }

    if (sig.find("skoda") != std::string::npos ||
        sig.find("scout") != std::string::npos ||
        sig.find("superb") != std::string::npos ||
        sig.find("sprinter") != std::string::npos ||
        sig.find("crafter") != std::string::npos ||
        sig.find("transit") != std::string::npos ||
        sig.find("ducato") != std::string::npos ||
        sig.find("ford.") != std::string::npos ||
        sig.find("dodge.") != std::string::npos ||
        sig.find("ram.") != std::string::npos ||
        sig.find("chevrolet.") != std::string::npos ||
        sig.find("nissan.") != std::string::npos ||
        sig.find("toyota.") != std::string::npos ||
        sig.find("jeep.") != std::string::npos ||
        sig.find("crown_vic") != std::string::npos ||
        sig.find("mustang") != std::string::npos ||
        sig.find("charger") != std::string::npos ||
        sig.find("challenger") != std::string::npos ||
        sig.find("bronco") != std::string::npos ||
        sig.find("_car") != std::string::npos ||
        sig.find(".car") != std::string::npos ||
        (is_ats && sig.find("car") != std::string::npos)) {
        return HudVehicleKind::Car;
    }

    return HudVehicleKind::Truck;
}

std::string FormatCoachPassengersLabel(const nismara::core::TelemetrySnapshot& snap) {
    const uint32_t total_stops = snap.coach_stages_count > 0
                                     ? snap.coach_stages_count
                                     : (snap.coach_stops.size() > 1 ? static_cast<uint32_t>(snap.coach_stops.size() - 1) : 0u);
    const uint32_t cur_stop = total_stops > 0 ? std::min(snap.coach_current_stage + 1u, total_stops) : 0u;
    char buf[64];
    if (snap.coach_total_passengers > 0 && total_stops > 0) {
        std::snprintf(buf, sizeof(buf), "%u Pax (Stop %u/%u)", snap.coach_total_passengers, cur_stop, total_stops);
        return buf;
    }
    if (snap.coach_total_passengers > 0) {
        std::snprintf(buf, sizeof(buf), "%u Pax", snap.coach_total_passengers);
        return buf;
    }
    if (total_stops > 0) {
        std::snprintf(buf, sizeof(buf), "Stop %u/%u", cur_stop, total_stops);
        return buf;
    }
    return snap.cargo_name;
}

void DrawPillBadge(const char* text, const ImVec4& fg, const ImVec4& bg) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 pad(7.0f, 2.0f);
    const ImVec2 txt_sz = ImGui::CalcTextSize(text);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + txt_sz.x + pad.x * 2.0f, p0.y + txt_sz.y + pad.y * 2.0f);

    dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(bg), 5.0f);
    dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(ImVec4(fg.x, fg.y, fg.z, 0.45f)), 5.0f, 0, 1.0f);
    dl->AddText(ImVec2(p0.x + pad.x, p0.y + pad.y), ImGui::ColorConvertFloat4ToU32(fg), text);
    ImGui::Dummy(ImVec2(txt_sz.x + pad.x * 2.0f, txt_sz.y + pad.y * 2.0f));
}

void DrawRecordingPill(float blink_phase) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const char* label = "REC";
    const ImVec2 pad(7.0f, 2.0f);
    const float dot_r = 3.5f;
    const float dot_gap = 6.0f;
    const ImVec2 txt_sz = ImGui::CalcTextSize(label);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float total_w = pad.x * 2.0f + dot_r * 2.0f + dot_gap + txt_sz.x;
    const float total_h = txt_sz.y + pad.y * 2.0f;
    const ImVec2 p1(p0.x + total_w, p0.y + total_h);

    dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(ImVec4(0.86f, 0.15f, 0.15f, 0.24f)), 5.0f);
    dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(ImVec4(0.97f, 0.35f, 0.35f, 0.55f)), 5.0f, 0, 1.0f);
    const ImVec2 dot_c(p0.x + pad.x + dot_r, p0.y + total_h * 0.5f);
    dl->AddCircleFilled(dot_c, dot_r, ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.25f, 0.25f, 0.55f + 0.45f * blink_phase)));
    dl->AddText(ImVec2(p0.x + pad.x + dot_r * 2.0f + dot_gap, p0.y + pad.y),
                ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.85f, 0.85f, 1.0f)), label);
    ImGui::Dummy(ImVec2(total_w, total_h));
}

enum class HudTokenKind {
    Text,
    Pill,
    RecordingPill,
    FuelBadge,
    CruiseBadge,
    Indicators,
    Sep
};

struct IndicatorFlags {
    bool left_blink{false};
    bool right_blink{false};
    bool low_beam{false};
    bool high_beam{false};
    bool beacon{false};
    bool parking_brake{false};
    bool diff_lock{false};
};

struct HudToken {
    HudTokenKind kind{HudTokenKind::Text};
    std::string text;
    ImVec4 fg{1.0f, 1.0f, 1.0f, 1.0f};
    ImVec4 bg{0.0f, 0.0f, 0.0f, 0.0f};
    float blink_phase{0.0f};
    float extra_gap_before{0.0f};
    float min_w{0.0f};
    IndicatorFlags indicators{};
};

float IndicatorsStripWidth(float scale) {
    // Fixed width across all 6 slots: L-Blink(12) + gap(4) + R-Blink(12) + gap(6) + Beam(17) + gap(5) + Beacon(13) + gap(5) + P(16) + gap(4) + DL(22)
    return 116.0f * scale;
}

void DrawIndicatorsStrip(ImDrawList* dl, float start_x, float row_y, float row_h, float scale, const IndicatorFlags& ind, const ImVec4& muted) {
    const float s = scale;
    const float cy = row_y + row_h * 0.5f;
    const ImU32 col_off = ImGui::ColorConvertFloat4ToU32(ImVec4(muted.x, muted.y, muted.z, 0.22f));
    const ImU32 col_off_border = ImGui::ColorConvertFloat4ToU32(ImVec4(muted.x, muted.y, muted.z, 0.18f));
    const ImU32 col_green = ImGui::ColorConvertFloat4ToU32(ImVec4(0.18f, 0.88f, 0.45f, 1.0f));
    const ImU32 col_blue = ImGui::ColorConvertFloat4ToU32(ImVec4(0.22f, 0.74f, 0.99f, 1.0f));
    const ImU32 col_amber = ImGui::ColorConvertFloat4ToU32(ImVec4(0.98f, 0.72f, 0.12f, 1.0f));
    const ImU32 col_red_bg = ImGui::ColorConvertFloat4ToU32(ImVec4(0.88f, 0.16f, 0.16f, 0.50f));
    const ImU32 col_red_bd = ImGui::ColorConvertFloat4ToU32(ImVec4(0.98f, 0.32f, 0.32f, 0.95f));
    const ImU32 col_amber_bg = ImGui::ColorConvertFloat4ToU32(ImVec4(0.96f, 0.65f, 0.10f, 0.30f));
    const ImU32 col_white = ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, 1.0f));

    float x = start_x;

    // 1. Left Blinker (triangle pointing left) — 12px
    dl->AddTriangleFilled(
        ImVec2(x + 1.0f * s, cy),
        ImVec2(x + 10.5f * s, cy - 4.5f * s),
        ImVec2(x + 10.5f * s, cy + 4.5f * s),
        ind.left_blink ? col_green : col_off);
    x += 16.0f * s;

    // 2. Right Blinker (triangle pointing right) — 12px
    dl->AddTriangleFilled(
        ImVec2(x + 11.0f * s, cy),
        ImVec2(x + 1.5f * s, cy - 4.5f * s),
        ImVec2(x + 1.5f * s, cy + 4.5f * s),
        ind.right_blink ? col_green : col_off);
    x += 18.0f * s;

    // 3. Headlights (D-lamp + 3 rays) — 17px
    const ImU32 beam_col = ind.high_beam ? col_blue : (ind.low_beam ? col_green : col_off);
    dl->AddRectFilled(
        ImVec2(x + 8.5f * s, cy - 4.0f * s),
        ImVec2(x + 15.5f * s, cy + 4.0f * s),
        beam_col, 3.5f * s);
    if (ind.high_beam) {
        dl->AddLine(ImVec2(x + 1.0f * s, cy - 3.0f * s), ImVec2(x + 6.5f * s, cy - 3.0f * s), beam_col, 1.4f * s);
        dl->AddLine(ImVec2(x + 1.0f * s, cy), ImVec2(x + 6.5f * s, cy), beam_col, 1.4f * s);
        dl->AddLine(ImVec2(x + 1.0f * s, cy + 3.0f * s), ImVec2(x + 6.5f * s, cy + 3.0f * s), beam_col, 1.4f * s);
    } else {
        dl->AddLine(ImVec2(x + 1.5f * s, cy - 1.5f * s), ImVec2(x + 6.5f * s, cy - 3.2f * s), beam_col, 1.4f * s);
        dl->AddLine(ImVec2(x + 1.5f * s, cy + 1.2f * s), ImVec2(x + 6.5f * s, cy - 0.5f * s), beam_col, 1.4f * s);
        dl->AddLine(ImVec2(x + 1.5f * s, cy + 3.8f * s), ImVec2(x + 6.5f * s, cy + 2.1f * s), beam_col, 1.4f * s);
    }
    x += 22.0f * s;

    // 4. Beacon (dome + base + rays when lit) — 13px
    const ImU32 bcn_col = ind.beacon ? col_amber : col_off;
    dl->AddCircleFilled(ImVec2(x + 6.5f * s, cy + 0.8f * s), 3.4f * s, bcn_col, 12);
    dl->AddRectFilled(ImVec2(x + 2.5f * s, cy + 3.2f * s), ImVec2(x + 10.5f * s, cy + 5.0f * s), bcn_col, 1.0f * s);
    if (ind.beacon) {
        dl->AddLine(ImVec2(x + 6.5f * s, cy - 5.5f * s), ImVec2(x + 6.5f * s, cy - 3.5f * s), col_amber, 1.3f * s);
        dl->AddLine(ImVec2(x + 1.5f * s, cy - 3.8f * s), ImVec2(x + 3.2f * s, cy - 2.2f * s), col_amber, 1.3f * s);
        dl->AddLine(ImVec2(x + 11.5f * s, cy - 3.8f * s), ImVec2(x + 9.8f * s, cy - 2.2f * s), col_amber, 1.3f * s);
    }
    x += 18.0f * s;

    // 5. Parking Brake [P] — 16px
    {
        const float w = 16.0f * s;
        const ImVec2 p0(x, row_y + 1.0f * s);
        const ImVec2 p1(x + w, row_y + row_h - 1.0f * s);
        if (ind.parking_brake) {
            dl->AddRectFilled(p0, p1, col_red_bg, 3.5f * s);
            dl->AddRect(p0, p1, col_red_bd, 3.5f * s, 0, 1.0f);
        } else {
            dl->AddRect(p0, p1, col_off_border, 3.5f * s, 0, 1.0f);
        }
        const ImVec2 psz = ImGui::CalcTextSize("P");
        dl->AddText(ImVec2(x + (w - psz.x) * 0.5f, row_y + (row_h - psz.y) * 0.5f),
                    ind.parking_brake ? col_white : col_off, "P");
        x += w + 4.0f * s;
    }

    // 6. Diff Lock [DL] — 22px
    {
        const float w = 22.0f * s;
        const ImVec2 p0(x, row_y + 1.0f * s);
        const ImVec2 p1(x + w, row_y + row_h - 1.0f * s);
        if (ind.diff_lock) {
            dl->AddRectFilled(p0, p1, col_amber_bg, 3.5f * s);
            dl->AddRect(p0, p1, col_amber, 3.5f * s, 0, 1.0f);
        } else {
            dl->AddRect(p0, p1, col_off_border, 3.5f * s, 0, 1.0f);
        }
        const ImVec2 dsz = ImGui::CalcTextSize("DL");
        dl->AddText(ImVec2(x + (w - dsz.x) * 0.5f, row_y + (row_h - dsz.y) * 0.5f),
                    ind.diff_lock ? col_amber : col_off, "DL");
    }
}

void DrawFuelPumpIcon(ImDrawList* dl, float x, float row_y, float row_h, float scale, const ImVec4& col, const ImVec4& cutout_col) {
    const float s = scale;
    const float cy = row_y + row_h * 0.5f;
    const ImU32 c = ImGui::ColorConvertFloat4ToU32(col);
    const ImU32 cut = ImGui::ColorConvertFloat4ToU32(cutout_col);

    // Dispenser body + top display window cutout + base foot
    dl->AddRectFilled(ImVec2(x + 1.0f * s, cy - 5.4f * s), ImVec2(x + 8.4f * s, cy + 4.8f * s), c, 1.5f * s);
    dl->AddRectFilled(ImVec2(x + 2.3f * s, cy - 4.0f * s), ImVec2(x + 7.1f * s, cy - 0.8f * s), cut, 0.8f * s);
    dl->AddRectFilled(ImVec2(x + 0.0f * s, cy + 4.2f * s), ImVec2(x + 9.4f * s, cy + 5.5f * s), c, 0.6f * s);

    // Hose + nozzle on right side
    dl->AddLine(ImVec2(x + 8.4f * s, cy - 1.6f * s), ImVec2(x + 10.9f * s, cy - 1.6f * s), c, 1.3f * s);
    dl->AddLine(ImVec2(x + 10.9f * s, cy - 1.6f * s), ImVec2(x + 10.9f * s, cy + 2.8f * s), c, 1.3f * s);
    dl->AddLine(ImVec2(x + 10.9f * s, cy + 2.8f * s), ImVec2(x + 9.4f * s, cy + 2.8f * s), c, 1.3f * s);
    dl->AddLine(ImVec2(x + 9.7f * s, cy - 4.5f * s), ImVec2(x + 11.8f * s, cy - 2.3f * s), c, 1.4f * s);
}

void DrawCruiseSpeedoIcon(ImDrawList* dl, float x, float row_y, float row_h, float scale, const ImVec4& col) {
    const float s = scale;
    const float cx = x + 6.8f * s;
    const float cy = row_y + row_h * 0.5f + 1.1f * s;
    const float r = 5.3f * s;
    const ImU32 c = ImGui::ColorConvertFloat4ToU32(col);

    // Open-bottom speedometer arc (~235 degrees)
    dl->PathClear();
    dl->PathArcTo(ImVec2(cx, cy), r, 3.1415926f * 0.82f, 3.1415926f * 2.18f, 14);
    dl->PathStroke(c, 0, 1.45f * s);

    // Center hub + cruise needle pointing upper-right
    dl->AddCircleFilled(ImVec2(cx, cy), 1.35f * s, c, 8);
    dl->AddLine(ImVec2(cx, cy), ImVec2(cx + 3.5f * s, cy - 3.2f * s), c, 1.45f * s);

    // Cruise set target pointer at upper-left rim
    dl->AddLine(ImVec2(cx - 5.4f * s, cy - 4.6f * s), ImVec2(cx - 3.4f * s, cy - 2.8f * s), c, 1.45f * s);
}

float MeasureTokenWidth(const HudToken& t, float scale) {
    const float pad_x = 7.0f * scale;
    const float dot_r = 3.5f * scale;
    const float dot_gap = 6.0f * scale;
    const float sep_margin = 9.0f * scale;
    switch (t.kind) {
        case HudTokenKind::Text: {
            const float nw = ImGui::CalcTextSize(t.text.c_str()).x;
            return t.extra_gap_before + std::max(nw, t.min_w);
        }
        case HudTokenKind::Pill: {
            const float nw = ImGui::CalcTextSize(t.text.c_str()).x + pad_x * 2.0f;
            return t.extra_gap_before + std::max(nw, t.min_w);
        }
        case HudTokenKind::RecordingPill:
            return t.extra_gap_before + pad_x * 2.0f + dot_r * 2.0f + dot_gap + ImGui::CalcTextSize(t.text.c_str()).x;
        case HudTokenKind::FuelBadge: {
            const float icon_w = 12.5f * scale + 5.0f * scale;
            const float nw = icon_w + ImGui::CalcTextSize(t.text.c_str()).x;
            return t.extra_gap_before + std::max(nw, t.min_w);
        }
        case HudTokenKind::CruiseBadge: {
            const float icon_w = 13.5f * scale + 4.0f * scale;
            const float nw = icon_w + ImGui::CalcTextSize(t.text.c_str()).x;
            return t.extra_gap_before + std::max(nw, t.min_w);
        }
        case HudTokenKind::Indicators:
            return t.extra_gap_before + IndicatorsStripWidth(scale);
        case HudTokenKind::Sep:
            return sep_margin * 2.0f + ImGui::CalcTextSize("|").x;
    }
    return 0.0f;
}

float MeasureTokensWidth(const std::vector<HudToken>& tokens, float scale) {
    float w = 0.0f;
    for (const auto& t : tokens) {
        w += MeasureTokenWidth(t, scale);
    }
    return w;
}

void DrawTokensAt(ImDrawList* dl, const std::vector<HudToken>& tokens, float start_x, float row_y, float row_h, float scale) {
    const float pad_x = 7.0f * scale;
    const float dot_r = 3.5f * scale;
    const float dot_gap = 6.0f * scale;
    const float sep_margin = 9.0f * scale;
    const float rounding = 5.0f * scale;

    float x = start_x;
    for (const auto& t : tokens) {
        x += t.extra_gap_before;
        switch (t.kind) {
            case HudTokenKind::Text: {
                const ImVec2 sz = ImGui::CalcTextSize(t.text.c_str());
                const float slot_w = std::max(sz.x, t.min_w);
                const float tx = x + (slot_w - sz.x) * 0.5f;
                const float ty = row_y + (row_h - sz.y) * 0.5f;
                dl->AddText(ImVec2(tx, ty), ImGui::ColorConvertFloat4ToU32(t.fg), t.text.c_str());
                x += slot_w;
                break;
            }
            case HudTokenKind::Sep: {
                const ImVec2 sz = ImGui::CalcTextSize("|");
                const float ty = row_y + (row_h - sz.y) * 0.5f;
                dl->AddText(ImVec2(x + sep_margin, ty), ImGui::ColorConvertFloat4ToU32(t.fg), "|");
                x += sep_margin * 2.0f + sz.x;
                break;
            }
            case HudTokenKind::Pill: {
                const ImVec2 sz = ImGui::CalcTextSize(t.text.c_str());
                const float w = std::max(sz.x + pad_x * 2.0f, t.min_w);
                const ImVec2 p0(x, row_y);
                const ImVec2 p1(x + w, row_y + row_h);
                dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(t.bg), rounding);
                dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(ImVec4(t.fg.x, t.fg.y, t.fg.z, 0.45f)), rounding, 0, 1.0f);
                dl->AddText(ImVec2(x + (w - sz.x) * 0.5f, row_y + (row_h - sz.y) * 0.5f),
                            ImGui::ColorConvertFloat4ToU32(t.fg), t.text.c_str());
                x += w;
                break;
            }
            case HudTokenKind::RecordingPill: {
                const ImVec2 sz = ImGui::CalcTextSize(t.text.c_str());
                const float w = pad_x * 2.0f + dot_r * 2.0f + dot_gap + sz.x;
                const ImVec2 p0(x, row_y);
                const ImVec2 p1(x + w, row_y + row_h);
                dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(ImVec4(0.86f, 0.15f, 0.15f, 0.24f)), rounding);
                dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(ImVec4(0.97f, 0.35f, 0.35f, 0.55f)), rounding, 0, 1.0f);
                const ImVec2 dot_c(x + pad_x + dot_r, row_y + row_h * 0.5f);
                dl->AddCircleFilled(dot_c, dot_r, ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.25f, 0.25f, 0.55f + 0.45f * t.blink_phase)));
                dl->AddText(ImVec2(x + pad_x + dot_r * 2.0f + dot_gap, row_y + (row_h - sz.y) * 0.5f),
                            ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.85f, 0.85f, 1.0f)), t.text.c_str());
                x += w;
                break;
            }
            case HudTokenKind::FuelBadge: {
                const float icon_w = 12.5f * scale + 5.0f * scale;
                const ImVec2 sz = ImGui::CalcTextSize(t.text.c_str());
                const float nw = icon_w + sz.x;
                const float slot_w = std::max(nw, t.min_w);
                const float ox = x + (slot_w - nw) * 0.5f;
                DrawFuelPumpIcon(dl, ox, row_y, row_h, scale, t.bg, ImVec4(0.04f, 0.06f, 0.10f, 0.95f));
                dl->AddText(ImVec2(ox + icon_w, row_y + (row_h - sz.y) * 0.5f),
                            ImGui::ColorConvertFloat4ToU32(t.fg), t.text.c_str());
                x += slot_w;
                break;
            }
            case HudTokenKind::CruiseBadge: {
                const float icon_w = 13.5f * scale + 4.0f * scale;
                const ImVec2 sz = ImGui::CalcTextSize(t.text.c_str());
                const float nw = icon_w + sz.x;
                const float slot_w = std::max(nw, t.min_w);
                const float ox = x + (slot_w - nw) * 0.5f;
                DrawCruiseSpeedoIcon(dl, ox, row_y, row_h, scale, t.fg);
                dl->AddText(ImVec2(ox + icon_w, row_y + (row_h - sz.y) * 0.5f),
                            ImGui::ColorConvertFloat4ToU32(t.fg), t.text.c_str());
                x += slot_w;
                break;
            }
            case HudTokenKind::Indicators: {
                DrawIndicatorsStrip(dl, x, row_y, row_h, scale, t.indicators, t.fg);
                x += IndicatorsStripWidth(scale);
                break;
            }
        }
    }
}

std::vector<std::vector<HudToken>> WrapTokensIntoLines(const std::vector<HudToken>& flat, float max_w, float scale) {
    std::vector<std::vector<HudToken>> lines;
    if (flat.empty()) return lines;

    // Split flat tokens into atomic segments separated by HudTokenKind::Sep
    std::vector<std::vector<HudToken>> segs;
    std::vector<HudToken> cur_seg;
    HudToken sep_proto{};
    bool has_sep_proto = false;
    for (const auto& t : flat) {
        if (t.kind == HudTokenKind::Sep) {
            if (!cur_seg.empty()) {
                segs.push_back(std::move(cur_seg));
                cur_seg.clear();
            }
            sep_proto = t;
            has_sep_proto = true;
        } else {
            cur_seg.push_back(t);
        }
    }
    if (!cur_seg.empty()) {
        segs.push_back(std::move(cur_seg));
    }

    const float sep_w = has_sep_proto ? MeasureTokenWidth(sep_proto, scale) : (18.0f * scale);
    std::vector<HudToken> cur_line;
    float cur_w = 0.0f;

    for (const auto& seg : segs) {
        const float seg_w = MeasureTokensWidth(seg, scale);
        if (!cur_line.empty() && cur_w + sep_w + seg_w > max_w) {
            lines.push_back(std::move(cur_line));
            cur_line.clear();
            cur_w = 0.0f;
        }
        if (!cur_line.empty() && has_sep_proto) {
            cur_line.push_back(sep_proto);
            cur_w += sep_w;
        }
        for (const auto& t : seg) {
            cur_line.push_back(t);
        }
        cur_w += seg_w;
    }
    if (!cur_line.empty()) {
        lines.push_back(std::move(cur_line));
    }
    return lines;
}

std::vector<HudToken> MergeZones(
    const std::vector<HudToken>& left,
    const std::vector<HudToken>& center,
    const std::vector<HudToken>& right,
    const ImVec4& sep_col) {
    std::vector<HudToken> out;
    auto append_zone = [&](const std::vector<HudToken>& z) {
        if (z.empty()) return;
        if (!out.empty()) {
            HudToken sep;
            sep.kind = HudTokenKind::Sep;
            sep.fg = sep_col;
            out.push_back(sep);
        }
        out.insert(out.end(), z.begin(), z.end());
    };
    append_zone(left);
    append_zone(center);
    append_zone(right);
    return out;
}

void RenderTokenRow(
    const std::vector<HudToken>& left,
    const std::vector<HudToken>& center,
    const std::vector<HudToken>& right,
    const ImVec4& sep_col,
    float container_w,
    float max_wrap_w,
    bool auto_width_mode,
    bool spread_three_zones,
    const std::string& align_mode,
    float scale) {
    if (left.empty() && center.empty() && right.empty()) return;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float text_h = ImGui::CalcTextSize("Ay").y;
    const float row_h = text_h + 4.0f * scale;
    const float gap = 20.0f * scale;

    if (spread_three_zones && !auto_width_mode) {
        const float wl = MeasureTokensWidth(left, scale);
        const float wc = MeasureTokensWidth(center, scale);
        const float wr = MeasureTokensWidth(right, scale);
        const int active_zones = (left.empty() ? 0 : 1) + (center.empty() ? 0 : 1) + (right.empty() ? 0 : 1);
        const float needed = wl + wc + wr + (active_zones > 1 ? gap * static_cast<float>(active_zones - 1) : 0.0f);

        if (needed <= container_w) {
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            if (active_zones == 1) {
                const auto& only = !left.empty() ? left : (!center.empty() ? center : right);
                const float ow = MeasureTokensWidth(only, scale);
                DrawTokensAt(dl, only, p0.x + std::max(0.0f, (container_w - ow) * 0.5f), p0.y, row_h, scale);
            } else if (active_zones == 2) {
                const auto& first = !left.empty() ? left : center;
                const auto& second = !right.empty() ? right : center;
                const float sw = MeasureTokensWidth(second, scale);
                DrawTokensAt(dl, first, p0.x, p0.y, row_h, scale);
                DrawTokensAt(dl, second, p0.x + std::max(0.0f, container_w - sw), p0.y, row_h, scale);
            } else {
                const float left_x = p0.x;
                const float right_x = p0.x + container_w - wr;
                const float ideal_cx = p0.x + (container_w - wc) * 0.5f;
                const float min_cx = left_x + wl + gap;
                const float max_cx = right_x - gap - wc;
                const float center_x = std::clamp(ideal_cx, min_cx, std::max(min_cx, max_cx));
                DrawTokensAt(dl, left, left_x, p0.y, row_h, scale);
                DrawTokensAt(dl, center, center_x, p0.y, row_h, scale);
                DrawTokensAt(dl, right, right_x, p0.y, row_h, scale);
            }
            ImGui::Dummy(ImVec2(container_w, row_h));
            return;
        }
    }

    const auto flat = MergeZones(left, center, right, sep_col);
    const auto lines = WrapTokensIntoLines(flat, auto_width_mode ? max_wrap_w : container_w, scale);
    float widest_line = 0.0f;
    for (const auto& ln : lines) {
        widest_line = std::max(widest_line, MeasureTokensWidth(ln, scale));
    }
    const float target_w = auto_width_mode ? std::max(container_w, widest_line) : container_w;
    const bool center_lines = (align_mode != "left");

    for (const auto& ln : lines) {
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float lw = MeasureTokensWidth(ln, scale);
        const float draw_x = center_lines ? (p0.x + std::max(0.0f, (target_w - lw) * 0.5f)) : p0.x;
        DrawTokensAt(dl, ln, draw_x, p0.y, row_h, scale);
        ImGui::Dummy(ImVec2(target_w, row_h));
    }
}

void PlaySpeedBeepAsync() {
    try {
        std::thread([]() {
            try {
                Beep(920, 95);
            } catch (...) {}
        }).detach();
    } catch (...) {}
}

std::string NormalizeLayout(const std::string& raw) {
    if (raw == "full_top" || raw == "full_bottom" || raw == "horizontal" || raw == "vertical") {
        return raw;
    }
    return "full_top";
}

std::string NormalizeBarAlign(const std::string& raw) {
    if (raw == "center" || raw == "spread" || raw == "left") {
        return raw;
    }
    return "center";
}

json SerializeSettings(const CabinHudSettings& s) {
    const auto& c = s.components;
    return json{
        {"version", s.version},
        {"enabled", s.enabled},
        {"layout", NormalizeLayout(s.layout)},
        {"barAlign", NormalizeBarAlign(s.bar_align)},
        {"theme", s.theme},
        {"bgColor", s.bg_color},
        {"textColor", s.text_color},
        {"accentColor", s.accent_color},
        {"opacity", s.opacity},
        {"scale", std::round(s.scale * 100.0f) / 100.0f},
        {"boxWidth", s.box_width},
        {"posX", std::round(s.pos_x * 10000.0f) / 10000.0f},
        {"posY", std::round(s.pos_y * 10000.0f) / 10000.0f},
        {"toggleHotkeyVk", s.toggle_hotkey_vk},
        {"toggleHotkeyMod", s.toggle_hotkey_mod},
        {"editHotkeyVk", s.edit_hotkey_vk},
        {"editHotkeyMod", s.edit_hotkey_mod},
        {"showSectionTitles", s.show_section_titles},
        {"speedLimitAlertEnabled", s.speed_limit_alert_enabled},
        {"speedLimitToleranceKmh", s.speed_limit_tolerance_kmh},
        {"components", {
            {"truckBrandModel", c.truck_brand_model},
            {"truckFleetOrPlate", c.truck_fleet_or_plate},
            {"truckOdometer", c.truck_odometer},
            {"truckDamage", c.truck_damage},
            {"truckGear", c.truck_gear},
            {"truckSpeed", c.truck_speed},
            {"truckCruiseControl", c.truck_cruise_control},
            {"truckRpm", c.truck_rpm},
            {"truckRpmBar", c.truck_rpm_bar},
            {"truckRetarder", c.truck_retarder},
            {"truckAirPressure", c.truck_air_pressure},
            {"truckLiftAxle", c.truck_lift_axle},
            {"fuelSection", c.fuel_section},
            {"fuelVolume", c.fuel_volume},
            {"fuelRange", c.fuel_range},
            {"indicatorsSection", c.indicators_section},
            {"trailerDamage", c.trailer_damage},
            {"trailerLiftAxle", c.trailer_lift_axle},
            {"jobInfo", c.job_info},
            {"jobTrackedId", c.job_tracked_id},
            {"jobMilesType", c.job_miles_type},
            {"jobMilesBlink", c.job_miles_blink},
            {"jobDrivingStyle", c.job_driving_style},
            {"jobHardcoreBadge", c.job_hardcore_badge},
            {"jobCargo", c.job_cargo},
            {"jobCargoMass", c.job_cargo_mass},
            {"jobCargoPrice", c.job_cargo_price},
            {"jobCargoDamage", c.job_cargo_damage},
            {"jobRoute", c.job_route},
            {"jobLoggedDistance", c.job_logged_distance},
            {"jobDeliveryRemaining", c.job_delivery_remaining},
            {"jobFuelEconomy", c.job_fuel_economy},
            {"navSection", c.nav_section},
            {"navRemainingDistance", c.nav_remaining_distance},
            {"navRemainingTime", c.nav_remaining_time},
            {"navRealEta", c.nav_real_eta},
            {"navSpeedLimit", c.nav_speed_limit},
            {"restGameTime", c.rest_game_time},
            {"restRealTime", c.rest_real_time},
            {"mpServer", c.mp_server},
            {"recordingStatus", c.recording_status},
            {"radioStatus", c.radio_status},
            {"realClock", c.real_clock},
            {"gameClock", c.game_clock},
        }},
    };
}

CabinHudSettings DeserializeSettings(const json& doc) {
    CabinHudSettings s{};
    if (!doc.is_object()) return s;

    s.version = SafeInt(doc, "version", 1);
    s.enabled = SafeBool(doc, "enabled", true);
    s.layout = NormalizeLayout(SafeStr(doc, "layout", "full_top"));
    s.bar_align = NormalizeBarAlign(SafeStr(doc, "barAlign", "center"));
    s.theme = SafeStr(doc, "theme", "nismara_dark");
    s.bg_color = SafeStr(doc, "bgColor", "#090D16");
    s.text_color = SafeStr(doc, "textColor", "#F8FAFC");
    s.accent_color = SafeStr(doc, "accentColor", "#38BDF8");
    s.opacity = std::clamp(SafeInt(doc, "opacity", 78), 20, 100);
    s.scale = std::clamp(SafeFloat(doc, "scale", 1.0f), 0.70f, 1.50f);
    const int raw_bw = SafeInt(doc, "boxWidth", 0);
    s.box_width = (raw_bw <= 0) ? 0 : std::clamp(raw_bw, 220, 1800);
    s.pos_x = std::clamp(SafeFloat(doc, "posX", 0.5f), 0.0f, 1.0f);
    s.pos_y = std::clamp(SafeFloat(doc, "posY", 0.015f), 0.0f, 1.0f);
    s.toggle_hotkey_vk = SafeInt(doc, "toggleHotkeyVk", 0x41);
    s.toggle_hotkey_mod = SafeInt(doc, "toggleHotkeyMod", 2);
    s.edit_hotkey_vk = SafeInt(doc, "editHotkeyVk", 0x41);
    s.edit_hotkey_mod = SafeInt(doc, "editHotkeyMod", 6);
    s.show_section_titles = SafeBool(doc, "showSectionTitles", true);
    s.speed_limit_alert_enabled = SafeBool(doc, "speedLimitAlertEnabled", false);
    s.speed_limit_tolerance_kmh = std::clamp(SafeInt(doc, "speedLimitToleranceKmh", 5), 0, 40);

    if (doc.contains("components") && doc["components"].is_object()) {
        const auto& j = doc["components"];
        auto& c = s.components;
        c.truck_brand_model = SafeBool(j, "truckBrandModel", c.truck_brand_model);
        c.truck_fleet_or_plate = SafeBool(j, "truckFleetOrPlate", c.truck_fleet_or_plate);
        c.truck_odometer = SafeBool(j, "truckOdometer", c.truck_odometer);
        c.truck_damage = SafeBool(j, "truckDamage", c.truck_damage);
        c.truck_gear = SafeBool(j, "truckGear", c.truck_gear);
        c.truck_speed = SafeBool(j, "truckSpeed", c.truck_speed);
        c.truck_cruise_control = SafeBool(j, "truckCruiseControl", c.truck_cruise_control);
        c.truck_rpm = SafeBool(j, "truckRpm", c.truck_rpm);
        c.truck_rpm_bar = SafeBool(j, "truckRpmBar", c.truck_rpm_bar);
        c.truck_retarder = SafeBool(j, "truckRetarder", c.truck_retarder);
        c.truck_air_pressure = SafeBool(j, "truckAirPressure", c.truck_air_pressure);
        c.truck_lift_axle = SafeBool(j, "truckLiftAxle", c.truck_lift_axle);
        c.fuel_section = SafeBool(j, "fuelSection", c.fuel_section);
        c.fuel_volume = SafeBool(j, "fuelVolume", c.fuel_volume);
        c.fuel_range = SafeBool(j, "fuelRange", c.fuel_range);
        c.indicators_section = SafeBool(j, "indicatorsSection", c.indicators_section);
        c.trailer_damage = SafeBool(j, "trailerDamage", c.trailer_damage);
        c.trailer_lift_axle = SafeBool(j, "trailerLiftAxle", c.trailer_lift_axle);
        c.job_info = SafeBool(j, "jobInfo", c.job_info);
        c.job_tracked_id = SafeBool(j, "jobTrackedId", c.job_tracked_id);
        c.job_miles_type = SafeBool(j, "jobMilesType", c.job_miles_type);
        c.job_miles_blink = SafeBool(j, "jobMilesBlink", c.job_miles_blink);
        c.job_driving_style = SafeBool(j, "jobDrivingStyle", c.job_driving_style);
        c.job_hardcore_badge = SafeBool(j, "jobHardcoreBadge", c.job_hardcore_badge);
        c.job_cargo = SafeBool(j, "jobCargo", c.job_cargo);
        c.job_cargo_mass = SafeBool(j, "jobCargoMass", c.job_cargo_mass);
        c.job_cargo_price = SafeBool(j, "jobCargoPrice", c.job_cargo_price);
        c.job_cargo_damage = SafeBool(j, "jobCargoDamage", c.job_cargo_damage);
        c.job_route = SafeBool(j, "jobRoute", c.job_route);
        c.job_logged_distance = SafeBool(j, "jobLoggedDistance", c.job_logged_distance);
        c.job_delivery_remaining = SafeBool(j, "jobDeliveryRemaining", c.job_delivery_remaining);
        c.job_fuel_economy = SafeBool(j, "jobFuelEconomy", c.job_fuel_economy);
        c.nav_section = SafeBool(j, "navSection", c.nav_section);
        c.nav_remaining_distance = SafeBool(j, "navRemainingDistance", c.nav_remaining_distance);
        c.nav_remaining_time = SafeBool(j, "navRemainingTime", c.nav_remaining_time);
        c.nav_real_eta = SafeBool(j, "navRealEta", c.nav_real_eta);
        c.nav_speed_limit = SafeBool(j, "navSpeedLimit", c.nav_speed_limit);
        c.rest_game_time = SafeBool(j, "restGameTime", c.rest_game_time);
        c.rest_real_time = SafeBool(j, "restRealTime", c.rest_real_time);
        c.mp_server = SafeBool(j, "mpServer", c.mp_server);
        c.recording_status = SafeBool(j, "recordingStatus", c.recording_status);
        c.radio_status = SafeBool(j, "radioStatus", c.radio_status);
        c.real_clock = SafeBool(j, "realClock", c.real_clock);
        c.game_clock = SafeBool(j, "gameClock", c.game_clock);
    }

    return s;
}

} // namespace

CabinHud& CabinHud::Instance() {
    static CabinHud instance;
    return instance;
}

std::filesystem::path CabinHud::GetSettingsFilePath() {
    const auto dir = nismara::core::ConfigManager::Instance().GetCompanionDataDirectory();
    if (dir.empty()) return {};
    return dir / L"hud_settings.json";
}

bool CabinHud::LoadFromDiskLocked() {
    const auto path = GetSettingsFilePath();
    if (path.empty()) return false;

    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        loaded_ = true;
        return false;
    }

    try {
        std::ifstream f(path, std::ios::in | std::ios::binary);
        if (!f.is_open()) return false;
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const auto parsed = json::parse(content, nullptr, false);
        if (!parsed.is_discarded() && parsed.is_object()) {
            settings_ = DeserializeSettings(parsed);
            last_mtime_ = std::filesystem::last_write_time(path, ec);
            has_last_mtime_ = !ec;
            loaded_ = true;
            return true;
        }
    } catch (...) {}
    loaded_ = true;
    return false;
}

bool CabinHud::SaveLocked() const {
    const auto path = GetSettingsFilePath();
    if (path.empty()) return false;

    try {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        const std::string dump = SerializeSettings(settings_).dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
        auto tmp = path;
        tmp += L".tmp";
        {
            std::ofstream f(tmp, std::ios::out | std::ios::trunc | std::ios::binary);
            if (!f.is_open()) return false;
            f.write(dump.data(), static_cast<std::streamsize>(dump.size()));
            f.flush();
        }
        return MoveFileExW(tmp.wstring().c_str(), path.wstring().c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    } catch (...) {
        return false;
    }
}

bool CabinHud::Load() {
    std::lock_guard<std::mutex> lock(mutex_);
    return LoadFromDiskLocked();
}

bool CabinHud::ReloadIfModified() {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto path = GetSettingsFilePath();
    if (path.empty()) return false;

    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        if (!loaded_) loaded_ = true;
        return false;
    }
    const auto mtime = std::filesystem::last_write_time(path, ec);
    if (ec) return false;
    if (loaded_ && has_last_mtime_ && mtime == last_mtime_) {
        return false;
    }
    return LoadFromDiskLocked();
}

bool CabinHud::Save() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return SaveLocked();
}

CabinHudSettings CabinHud::GetSettings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_;
}

bool CabinHud::IsEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_.enabled;
}

void CabinHud::SetEnabled(bool enabled, bool persist) {
    std::lock_guard<std::mutex> lock(mutex_);
    settings_.enabled = enabled;
    if (!enabled) {
        edit_mode_.store(false);
    }
    if (persist) {
        SaveLocked();
        std::error_code ec;
        const auto p = GetSettingsFilePath();
        if (!p.empty() && std::filesystem::exists(p, ec)) {
            last_mtime_ = std::filesystem::last_write_time(p, ec);
            has_last_mtime_ = !ec;
        }
    }
}

void CabinHud::ToggleEnabled() {
    bool next = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        settings_.enabled = !settings_.enabled;
        next = settings_.enabled;
        if (!next) {
            edit_mode_.store(false);
        }
        SaveLocked();
        std::error_code ec;
        const auto p = GetSettingsFilePath();
        if (!p.empty() && std::filesystem::exists(p, ec)) {
            last_mtime_ = std::filesystem::last_write_time(p, ec);
            has_last_mtime_ = !ec;
        }
    }
    nismara::core::Logger::Instance().Info("HUD", std::string("Cabin HUD toggled: ") + (next ? "ON" : "OFF"));
}

void CabinHud::SetEditMode(bool edit) {
    if (edit) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!settings_.enabled) {
            settings_.enabled = true;
        }
    }
    edit_mode_.store(edit);
    nismara::core::Logger::Instance().Info("HUD", std::string("Cabin HUD Edit Mode: ") + (edit ? "ON" : "OFF"));
}

void CabinHud::ToggleEditMode() {
    SetEditMode(!edit_mode_.load());
}

bool CabinHud::ShouldRender() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_.enabled || edit_mode_.load();
}

void CabinHud::Render() {
    CabinHudSettings cfg;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!loaded_) {
            LoadFromDiskLocked();
        }
        cfg = settings_;
    }

    const bool is_edit = edit_mode_.load();
    if (!cfg.enabled && !is_edit) return;

    const auto snap = nismara::core::TelemetryState::Instance().GetSnapshot();
    const auto acc = nismara::core::TelemetryState::Instance().GetDriverAccount();
    const auto radio = nismara::core::RadioLink::Instance().GetState();
    const auto& c = cfg.components;

    const bool is_ats = (snap.game_id == "ats" || snap.game_id == "amtrucks");
    const HudVehicleKind veh_kind = DetectHudVehicleKind(snap, acc, is_ats);
    const bool is_coach_job = (snap.job_active && snap.job_category == "coach");
    const bool is_car_job = (snap.job_active && snap.job_category == "car");
    const char* veh_dmg_label = (veh_kind == HudVehicleKind::Coach)
                                    ? "Coach"
                                    : ((veh_kind == HudVehicleKind::Car) ? "Car" : "Truck");
    const float coach_sat_pct = std::clamp(snap.coach_satisfaction * 100.0f, 0.0f, 100.0f);
    const float speed_disp = is_ats ? (snap.speed_kmh * 0.621371f) : snap.speed_kmh;
    const float limit_disp = is_ats ? (snap.speed_limit_kmh * 0.621371f) : snap.speed_limit_kmh;
    const float cc_disp = is_ats ? (snap.cruise_control_kmh * 0.621371f) : snap.cruise_control_kmh;
    const char* speed_unit = is_ats ? "mph" : "km/h";

    const bool over_road_limit =
        (snap.speed_limit_kmh > 1.0f) &&
        (snap.speed_kmh > snap.speed_limit_kmh + static_cast<float>(cfg.speed_limit_tolerance_kmh));

    if (cfg.speed_limit_alert_enabled && over_road_limit && !snap.is_paused) {
        const uint64_t now_ms = GetTickCount64();
        if (now_ms - last_sound_alert_tick_ms_ >= 10000ULL) {
            last_sound_alert_tick_ms_ = now_ms;
            PlaySpeedBeepAsync();
        }
    }

    const float alpha = std::clamp(static_cast<float>(cfg.opacity) / 100.0f, 0.20f, 1.0f);
    const ImVec4 bg_col = HexToImVec4(cfg.bg_color, alpha, ImVec4(0.035f, 0.05f, 0.086f, alpha));
    const ImVec4 txt_col = HexToImVec4(cfg.text_color, 1.0f, ImVec4(0.97f, 0.98f, 0.99f, 1.0f));
    const ImVec4 acc_col = HexToImVec4(cfg.accent_color, 1.0f, ImVec4(0.22f, 0.74f, 0.97f, 1.0f));
    const ImVec4 muted_col(txt_col.x * 0.68f, txt_col.y * 0.72f, txt_col.z * 0.78f, 0.88f);
    const ImVec4 green_col(0.20f, 0.83f, 0.60f, 1.0f);
    const ImVec4 amber_col(0.98f, 0.75f, 0.14f, 1.0f);
    const ImVec4 red_col(0.97f, 0.32f, 0.32f, 1.0f);

    const float blink_phase = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 7.5f);
    const ImGuiIO& io = ImGui::GetIO();
    const float disp_w = std::max(640.0f, io.DisplaySize.x);
    const float disp_h = std::max(360.0f, io.DisplaySize.y);

    const bool is_full_top = (cfg.layout == "full_top");
    const bool is_full_bottom = (cfg.layout == "full_bottom");
    const bool is_full_width = is_full_top || is_full_bottom;
    const bool is_bar_layout = is_full_width || (cfg.layout == "horizontal");

    // Resolve fleet number or plate
    std::string fleet_tag;
    if (acc.active_fleet_index >= 0 &&
        static_cast<size_t>(acc.active_fleet_index) < acc.fleets.size()) {
        fleet_tag = acc.fleets[static_cast<size_t>(acc.active_fleet_index)].fleet_number;
    }
    if (fleet_tag.empty()) {
        fleet_tag = snap.license_plate.empty() ? "Sewa" : snap.license_plate;
    }

    const float truck_dmg_pct = std::max({
        snap.wear_engine, snap.wear_transmission, snap.wear_cabin, snap.wear_chassis
    }) * 100.0f;
    const float trailer_dmg_pct = std::max({
        snap.wear_trailer_chassis, snap.wear_trailer_body
    }) * 100.0f;
    const float cargo_dmg_pct = snap.cargo_damage * 100.0f;

    // ETS2/ATS drops local_scale to 3.0 inside cities/garages/ferries.
    // Remember highway scale (>= 8.0: 19 EU, 15 UK, 20 ATS) or 1:1 mod map scale (<= 1.5),
    // and ignore momentary city scale so ETA & Rest real-time estimates never spike 6x.
    const float default_world_scale = is_ats ? 20.0f : 19.0f;
    if (snap.local_scale >= 8.0f && snap.local_scale <= 30.0f) {
        last_highway_scale_ = snap.local_scale;
    } else if (snap.local_scale >= 0.5f && snap.local_scale <= 1.5f) {
        last_highway_scale_ = snap.local_scale;
    }
    const float world_scale = (last_highway_scale_ >= 0.5f) ? last_highway_scale_ : default_world_scale;

    const int32_t nav_game_min = static_cast<int32_t>(std::lround(snap.navigation_time_sec / 60.0f));
    const int32_t nav_real_min = (snap.navigation_time_sec > 30.0f)
                                     ? std::max<int32_t>(1, static_cast<int32_t>(std::lround((snap.navigation_time_sec / 60.0f) / world_scale)))
                                     : 0;
    const int32_t rest_real_min = (snap.next_rest_stop_minutes != 0)
                                      ? static_cast<int32_t>(std::lround(static_cast<float>(snap.next_rest_stop_minutes) / world_scale))
                                      : 0;

    // 3-tier clear Rest status (safe vs approaching vs mandatory overdue)
    const bool rest_mandatory = (snap.next_rest_stop_minutes < 0);
    const bool rest_soon = (snap.next_rest_stop_minutes > 0 && snap.next_rest_stop_minutes < 120);

    ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav;

    if (!is_edit) {
        flags |= ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
    } else if (is_full_width) {
        flags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
    }

    if (is_full_top) {
        flags |= ImGuiWindowFlags_AlwaysAutoResize;
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always, ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(disp_w, 0.0f), ImVec2(disp_w, disp_h * 0.35f));
    } else if (is_full_bottom) {
        flags |= ImGuiWindowFlags_AlwaysAutoResize;
        ImGui::SetNextWindowPos(ImVec2(0.0f, disp_h), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(disp_w, 0.0f), ImVec2(disp_w, disp_h * 0.35f));
    } else if (cfg.layout == "horizontal") {
        const ImVec2 pivot(0.5f, 0.0f);
        ImGui::SetNextWindowPos(
            ImVec2(cfg.pos_x * disp_w, cfg.pos_y * disp_h),
            is_edit ? ImGuiCond_Appearing : ImGuiCond_Always,
            pivot);
        if (cfg.box_width > 0) {
            const float bw = std::clamp(static_cast<float>(cfg.box_width), 280.0f, disp_w - 24.0f);
            if (!is_edit) {
                flags |= ImGuiWindowFlags_AlwaysAutoResize;
                ImGui::SetNextWindowSizeConstraints(ImVec2(bw, 0.0f), ImVec2(bw, disp_h * 0.50f));
            } else {
                ImGui::SetNextWindowSize(ImVec2(bw, 0.0f), ImGuiCond_Appearing);
                ImGui::SetNextWindowSizeConstraints(ImVec2(280.0f, 44.0f), ImVec2(disp_w - 24.0f, disp_h * 0.50f));
            }
        } else {
            flags |= ImGuiWindowFlags_AlwaysAutoResize;
            ImGui::SetNextWindowSizeConstraints(ImVec2(260.0f, 0.0f), ImVec2(disp_w - 32.0f, disp_h * 0.45f));
        }
    } else {
        // Vertical Boxed
        const ImVec2 pivot(0.0f, 0.0f);
        ImGui::SetNextWindowPos(
            ImVec2(cfg.pos_x * disp_w, cfg.pos_y * disp_h),
            is_edit ? ImGuiCond_Appearing : ImGuiCond_Always,
            pivot);
        const float default_v_w = std::clamp(268.0f * cfg.scale, 220.0f, 400.0f);
        const float bw = (cfg.box_width > 0)
                             ? std::clamp(static_cast<float>(cfg.box_width), 220.0f, 520.0f)
                             : default_v_w;
        if (!is_edit) {
            flags |= ImGuiWindowFlags_AlwaysAutoResize;
            ImGui::SetNextWindowSizeConstraints(ImVec2(bw, 0.0f), ImVec2(bw, disp_h - 24.0f));
        } else {
            ImGui::SetNextWindowSize(ImVec2(bw, 0.0f), ImGuiCond_Appearing);
            ImGui::SetNextWindowSizeConstraints(ImVec2(220.0f, 80.0f), ImVec2(520.0f, disp_h - 24.0f));
        }
    }

    const ImVec4 border_col = is_edit
                                  ? ImVec4(acc_col.x, acc_col.y, acc_col.z, 0.95f)
                                  : (is_full_width
                                         ? ImVec4(0.0f, 0.0f, 0.0f, 0.0f)
                                         : ImVec4(acc_col.x, acc_col.y, acc_col.z, 0.30f));

    ImGui::PushStyleColor(ImGuiCol_WindowBg, bg_col);
    ImGui::PushStyleColor(ImGuiCol_Border, border_col);
    ImGui::PushStyleColor(ImGuiCol_Text, txt_col);
    ImGui::PushStyleColor(ImGuiCol_Separator, ImVec4(txt_col.x, txt_col.y, txt_col.z, 0.12f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, is_full_width ? 0.0f : 11.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, is_edit ? 2.0f : (is_full_width ? 0.0f : 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2((is_full_width ? 16.0f : 12.0f) * cfg.scale, 8.0f * cfg.scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f * cfg.scale, 4.0f * cfg.scale));

    bool layout_changed_in_edit = false;
    std::string next_layout_choice = cfg.layout;
    bool align_changed_in_edit = false;
    std::string next_align_choice = cfg.bar_align;

    if (ImGui::Begin("##NismaraCabinHud", nullptr, flags)) {
        ImGui::SetWindowFontScale(cfg.scale);

        // Subtle inner edge accent line for Full-Width Top/Bottom docked bars
        if (is_full_width && !is_edit) {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 wp = ImGui::GetWindowPos();
            const ImVec2 ws = ImGui::GetWindowSize();
            const float y_line = is_full_top ? (wp.y + ws.y - 1.0f) : wp.y;
            dl->AddLine(
                ImVec2(wp.x, y_line),
                ImVec2(wp.x + ws.x, y_line),
                ImGui::ColorConvertFloat4ToU32(ImVec4(acc_col.x, acc_col.y, acc_col.z, 0.45f)),
                1.5f);
        }

        // In-Game Quick Edit Toolbar (`Alt+Shift+A`)
        if (is_edit) {
            ImGui::TextColored(acc_col,
                               is_full_width
                                   ? "[Atur HUD] Pilih posisi bar atau ganti ke kotak:"
                                   : "[Atur HUD] Seret untuk geser / tarik sudut untuk ubah lebar:");
            ImGui::SameLine();
            auto mode_btn = [&](const char* lbl, const char* val) {
                const bool active = (cfg.layout == val);
                ImGui::PushStyleColor(ImGuiCol_Button, active ? ImVec4(acc_col.x, acc_col.y, acc_col.z, 0.35f)
                                                              : ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
                if (ImGui::SmallButton(lbl)) {
                    next_layout_choice = val;
                    layout_changed_in_edit = true;
                }
                ImGui::PopStyleColor();
                ImGui::SameLine();
            };
            mode_btn("Bar Atas", "full_top");
            mode_btn("Bar Bawah", "full_bottom");
            mode_btn("Kotak H", "horizontal");
            mode_btn("Kotak V", "vertical");
            if (is_full_width) {
                ImGui::TextColored(muted_col, "| Isi:");
                ImGui::SameLine();
                auto align_btn = [&](const char* lbl, const char* val) {
                    const bool active = (cfg.bar_align == val);
                    ImGui::PushStyleColor(ImGuiCol_Button, active ? ImVec4(acc_col.x, acc_col.y, acc_col.z, 0.35f)
                                                                  : ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
                    if (ImGui::SmallButton(lbl)) {
                        next_align_choice = val;
                        align_changed_in_edit = true;
                    }
                    ImGui::PopStyleColor();
                    ImGui::SameLine();
                };
                align_btn("Tengah", "center");
                align_btn("Sebar", "spread");
                align_btn("Kiri", "left");
            }
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.65f, 0.42f, 0.65f));
            if (ImGui::SmallButton("Selesai")) {
                edit_mode_.store(false);
            }
            ImGui::PopStyleColor();
            ImGui::Separator();
        }

        if (is_bar_layout) {
            const ImVec4 sep_col(muted_col.x, muted_col.y, muted_col.z, 0.34f);
            auto push_sep = [&](std::vector<HudToken>& vec) {
                if (!vec.empty()) {
                    HudToken s;
                    s.kind = HudTokenKind::Sep;
                    s.fg = sep_col;
                    vec.push_back(s);
                }
            };
            auto push_text = [&](std::vector<HudToken>& vec, const std::string& txt, const ImVec4& col, bool with_sep = true, float extra_gap = 0.0f, float min_w = 0.0f) {
                if (with_sep) push_sep(vec);
                HudToken t;
                t.kind = HudTokenKind::Text;
                t.text = txt;
                t.fg = col;
                t.extra_gap_before = extra_gap;
                t.min_w = min_w;
                vec.push_back(std::move(t));
            };
            auto push_pill = [&](std::vector<HudToken>& vec, const std::string& txt, const ImVec4& fg, const ImVec4& bg, float min_w = 0.0f) {
                push_sep(vec);
                HudToken t;
                t.kind = HudTokenKind::Pill;
                t.text = txt;
                t.fg = fg;
                t.bg = bg;
                t.min_w = min_w;
                vec.push_back(std::move(t));
            };
            auto push_rec = [&](std::vector<HudToken>& vec) {
                push_sep(vec);
                HudToken t;
                t.kind = HudTokenKind::RecordingPill;
                t.text = "REC";
                t.blink_phase = blink_phase;
                vec.push_back(std::move(t));
            };
            auto push_indicators = [&](std::vector<HudToken>& vec) {
                push_sep(vec);
                HudToken t;
                t.kind = HudTokenKind::Indicators;
                t.fg = muted_col;
                t.indicators.left_blink = snap.light_lblinker;
                t.indicators.right_blink = snap.light_rblinker;
                t.indicators.low_beam = snap.light_low_beam;
                t.indicators.high_beam = snap.light_high_beam;
                t.indicators.beacon = snap.light_beacon;
                t.indicators.parking_brake = snap.parking_brake;
                t.indicators.diff_lock = snap.differential_lock;
                vec.push_back(std::move(t));
            };

            const float pill_pad_x = 7.0f * cfg.scale;
            const float spd_min_w = ImGui::CalcTextSize(is_ats ? "199 mph" : "199 km/h").x;
            const float lim_min_w = ImGui::CalcTextSize("Limit 130").x + pill_pad_x * 2.0f;
            const float gear_min_w = ImGui::CalcTextSize("Gear D16").x;
            const float rpm_min_w = ImGui::CalcTextSize("2500 RPM").x;
            const float air_min_w = ImGui::CalcTextSize("Air 150 psi").x;
            const float tdmg_min_w = ImGui::CalcTextSize(
                (std::string(veh_dmg_label) + " 99%").c_str()).x;
            const float trdmg_min_w = ImGui::CalcTextSize("Trailer 99%").x;
            const float cdmg_min_w = ImGui::CalcTextSize(is_coach_job ? "Satisfaction 100%" : "Cargo 99%").x;

            // ======================== ROW 1 ZONES ========================
            std::vector<HudToken> r1_left, r1_center, r1_right;

            // Zone Left: Recording, Fleet/Plate, Truck Brand, Speed, Limit, Gear, RPM, Retarder, Air, Lift
            if (c.recording_status && snap.job_active) {
                push_rec(r1_left);
            }
            if (c.truck_fleet_or_plate) {
                push_pill(r1_left, fleet_tag, acc_col, ImVec4(acc_col.x, acc_col.y, acc_col.z, 0.18f));
            }
            if (c.truck_brand_model && !snap.truck_name.empty()) {
                push_text(r1_left, snap.truck_brand + " " + snap.truck_name, txt_col);
            }
            if (c.truck_speed) {
                char sbuf[32];
                std::snprintf(sbuf, sizeof(sbuf), "%d %s", static_cast<int>(std::lround(speed_disp)), speed_unit);
                push_text(r1_left, sbuf, over_road_limit ? red_col : txt_col, true, 0.0f, spd_min_w);
                if (c.truck_cruise_control && snap.cruise_control_kmh > 1.0f) {
                    char cbuf[16];
                    std::snprintf(cbuf, sizeof(cbuf), "%d", static_cast<int>(std::lround(cc_disp)));
                    HudToken ct;
                    ct.kind = HudTokenKind::CruiseBadge;
                    ct.text = cbuf;
                    ct.fg = green_col;
                    ct.extra_gap_before = 8.0f * cfg.scale;
                    ct.min_w = 17.5f * cfg.scale + ImGui::CalcTextSize("130").x;
                    r1_left.push_back(std::move(ct));
                }
            }
            if (c.nav_section && c.nav_speed_limit) {
                if (snap.speed_limit_kmh > 1.0f) {
                    char lbuf[32];
                    std::snprintf(lbuf, sizeof(lbuf), "Limit %d", static_cast<int>(std::lround(limit_disp)));
                    const ImVec4 lim_fg = over_road_limit ? ImVec4(1.0f, 1.0f, 1.0f, 1.0f) : amber_col;
                    const ImVec4 lim_bg = over_road_limit
                                              ? ImVec4(0.90f, 0.16f, 0.16f, 0.55f + 0.40f * blink_phase)
                                              : ImVec4(0.98f, 0.75f, 0.14f, 0.16f);
                    push_pill(r1_left, lbuf, lim_fg, lim_bg, lim_min_w);
                } else {
                    push_pill(r1_left, "Limit --", ImVec4(muted_col.x, muted_col.y, muted_col.z, 0.55f),
                              ImVec4(1.0f, 1.0f, 1.0f, 0.05f), lim_min_w);
                }
            }
            if (c.truck_gear) {
                const std::string g = FormatGear(snap.displayed_gear != 0 ? snap.displayed_gear : snap.current_gear);
                push_text(r1_left, "Gear " + g, acc_col, true, 0.0f, gear_min_w);
            }
            if (c.truck_rpm) {
                push_text(r1_left, std::to_string(static_cast<int>(std::lround(snap.engine_rpm))) + " RPM", muted_col, true, 0.0f, rpm_min_w);
            }
            if (c.truck_retarder && snap.retarder_level > 0) {
                push_text(r1_left, "Retarder " + std::to_string(snap.retarder_level), amber_col);
            }
            if (c.truck_air_pressure) {
                char abuf[32];
                std::snprintf(abuf, sizeof(abuf), "Air %.0f psi", snap.brake_air_pressure_psi);
                push_text(r1_left, abuf, snap.brake_air_pressure_psi < 70.0f ? red_col : muted_col, true, 0.0f, air_min_w);
            }
            if (c.truck_lift_axle && snap.truck_lift_axle) {
                push_text(r1_left, "Axle Up", amber_col);
            }

            // Zone Center: Fuel (Vector Pump Icon), Truck/Trailer Damage, Lift Axle, Fixed-Width Indicators
            if (c.fuel_section && (c.fuel_volume || c.fuel_range)) {
                char fbuf[48];
                float fuel_min_w = 17.5f * cfg.scale;
                if (c.fuel_volume && c.fuel_range) {
                    std::snprintf(fbuf, sizeof(fbuf), "%.0fL (%.0f km)", snap.fuel_current, snap.fuel_range_km);
                    fuel_min_w += ImGui::CalcTextSize("1200L (3000 km)").x;
                } else if (c.fuel_volume) {
                    std::snprintf(fbuf, sizeof(fbuf), "%.0fL", snap.fuel_current);
                    fuel_min_w += ImGui::CalcTextSize("1200L").x;
                } else {
                    std::snprintf(fbuf, sizeof(fbuf), "%.0f km", snap.fuel_range_km);
                    fuel_min_w += ImGui::CalcTextSize("3000 km").x;
                }
                const float fuel_pct = (snap.fuel_capacity > 1.0f) ? (snap.fuel_current / snap.fuel_capacity) : 1.0f;
                const ImVec4 f_icon_col = snap.fuel_warning
                                              ? ImVec4(red_col.x, red_col.y, red_col.z, 0.55f + 0.45f * blink_phase)
                                              : (fuel_pct <= 0.25f ? amber_col : green_col);
                const ImVec4 f_txt_col = snap.fuel_warning ? red_col : (fuel_pct <= 0.25f ? amber_col : txt_col);

                push_sep(r1_center);
                HudToken ft;
                ft.kind = HudTokenKind::FuelBadge;
                ft.text = fbuf;
                ft.fg = f_txt_col;
                ft.bg = f_icon_col;
                ft.min_w = fuel_min_w;
                r1_center.push_back(std::move(ft));
            }
            if (c.truck_damage) {
                char dbuf[32];
                std::snprintf(dbuf, sizeof(dbuf), "%s %.0f%%", veh_dmg_label, truck_dmg_pct);
                push_text(r1_center, dbuf, DamagePctColor(truck_dmg_pct), true, 0.0f, tdmg_min_w);
            }
            if (c.trailer_damage && snap.trailer_connected) {
                char dbuf[32];
                std::snprintf(dbuf, sizeof(dbuf), "Trailer %.0f%%", trailer_dmg_pct);
                push_text(r1_center, dbuf, DamagePctColor(trailer_dmg_pct), true, 0.0f, trdmg_min_w);
            }
            if (c.trailer_lift_axle && snap.trailer_lift_axle) {
                push_text(r1_center, "Trl Axle Up", amber_col);
            }
            if (c.indicators_section) {
                push_indicators(r1_center);
            }

            // Zone Right: MP Server, Radio, Real Clock, Game Clock
            if (c.mp_server) {
                push_text(r1_right, snap.server_mode, muted_col);
            }
            if (c.radio_status && radio.connected && !radio.channel.empty()) {
                push_text(r1_right,
                          "Radio: " + radio.channel + (radio.transmitting ? " (TX)" : ""),
                          radio.transmitting ? red_col : green_col);
            }
            if (c.real_clock) {
                push_text(r1_right, FormatRealClock(), muted_col);
            }
            if (c.game_clock && snap.game_time_minutes > 0) {
                push_text(r1_right, "Game " + FormatGameClock(snap.game_time_minutes), muted_col);
            }

            // ======================== ROW 2 ZONES ========================
            std::vector<HudToken> r2_left, r2_center, r2_right;
            const bool want_row2 =
                (c.job_info && snap.job_active) ||
                (c.nav_section && snap.navigation_distance_m > 10.0f) ||
                c.rest_game_time || c.rest_real_time;
            if (want_row2) {
                if (c.job_info && snap.job_active) {
                    if (c.job_tracked_id && !snap.active_job_db_id.empty()) {
                        push_text(r2_left, "#" + snap.active_job_db_id, muted_col);
                    }
                    if (c.job_miles_type) {
                        const auto mb = ComputeMilesBadge(snap);
                        const float b_alpha = (mb.blink && c.job_miles_blink) ? (0.35f + 0.65f * blink_phase) : 0.20f;
                        push_pill(r2_left, mb.label, mb.color, ImVec4(mb.color.x, mb.color.y, mb.color.z, b_alpha));
                    }
                    if (c.job_hardcore_badge) {
                        const bool hc_ok = snap.hardcore_eligible_at_start && !snap.hardcore_disqualified;
                        const ImVec4 hc_col = hc_ok ? green_col : muted_col;
                        push_pill(r2_left, hc_ok ? "Hardcore" : "Standard", hc_col, ImVec4(hc_col.x, hc_col.y, hc_col.z, 0.16f));
                    }
                    if (c.job_driving_style) {
                        const auto ds = ComputeDrivingStyle(snap);
                        char ds_buf[48];
                        std::snprintf(ds_buf, sizeof(ds_buf), "Style %s (%d)", ds.grade, ds.score);
                        push_pill(r2_left, ds_buf, ds.color, ImVec4(ds.color.x, ds.color.y, ds.color.z, 0.18f));
                    }
                    if (c.job_route && !snap.origin_city.empty()) {
                        push_text(r2_center, snap.origin_city + " -> " + snap.destination_city, txt_col);
                    }
                    if (c.job_cargo) {
                        if (is_coach_job) {
                            const std::string pax_lbl = FormatCoachPassengersLabel(snap);
                            if (!pax_lbl.empty()) {
                                push_text(r2_center, pax_lbl, txt_col);
                            }
                        } else if (!snap.cargo_name.empty()) {
                            if (c.job_cargo_mass && snap.cargo_mass_kg > 100.0f) {
                                char cbuf[96];
                                std::snprintf(cbuf, sizeof(cbuf), "%s (%.0ft)", snap.cargo_name.c_str(), snap.cargo_mass_kg / 1000.0f);
                                push_text(r2_center, cbuf, muted_col);
                            } else {
                                push_text(r2_center, snap.cargo_name, muted_col);
                            }
                        }
                    }
                    if (c.job_cargo_price) {
                        const double rate = (snap.active_job_locked_price > 0.0) ? snap.active_job_locked_price : 1.5;
                        const double mult = snap.is_special_job ? 2.0 : 1.0;
                        const double planned_km = static_cast<double>(snap.planned_distance_km);
                        const double driven_km = snap.job_driven_distance_km;
                        const double eff_km = (planned_km > 0.0)
                                                  ? std::min(std::max(driven_km, planned_km), planned_km * 1.25)
                                                  : std::max(0.0, driven_km);
                        const long long est_nc = static_cast<long long>(std::llround(eff_km * rate * mult));
                        char pbuf[64];
                        if (est_nc > 0) {
                            if (snap.is_special_job) {
                                std::snprintf(pbuf, sizeof(pbuf), "%.2f NC/km x2 (~%lld NC)", rate, est_nc);
                            } else {
                                std::snprintf(pbuf, sizeof(pbuf), "%.2f NC/km (~%lld NC)", rate, est_nc);
                            }
                        } else {
                            std::snprintf(pbuf, sizeof(pbuf), "%.2f NC/km", rate);
                        }
                        push_text(r2_center, pbuf, amber_col);
                    }
                    if (c.job_cargo_damage) {
                        if (is_coach_job) {
                            char sbuf[32];
                            std::snprintf(sbuf, sizeof(sbuf), "Satisfaction %.0f%%", coach_sat_pct);
                            push_text(r2_center, sbuf, SatisfactionPctColor(coach_sat_pct), true, 0.0f, cdmg_min_w);
                        } else if (!is_car_job) {
                            char cdbuf[32];
                            std::snprintf(cdbuf, sizeof(cdbuf), "Cargo %.0f%%", cargo_dmg_pct);
                            push_text(r2_center, cdbuf, DamagePctColor(cargo_dmg_pct), true, 0.0f, cdmg_min_w);
                        }
                    }
                    if (c.job_logged_distance) {
                        char ldbuf[32];
                        std::snprintf(ldbuf, sizeof(ldbuf), "Done %.0f km", snap.job_driven_distance_km);
                        push_text(r2_center, ldbuf, acc_col);
                    }
                    if (c.job_fuel_economy && snap.job_driven_distance_km >= 5.0f && snap.job_fuel_consumed_liters > 0.1f) {
                        char ebuf[32];
                        const float l100 = (snap.job_fuel_consumed_liters / snap.job_driven_distance_km) * 100.0f;
                        std::snprintf(ebuf, sizeof(ebuf), "%.1f L/100km", l100);
                        push_text(r2_center, ebuf, muted_col);
                    }
                }

                if (c.nav_section && snap.navigation_distance_m > 10.0f) {
                    if (c.nav_remaining_distance) {
                        char ndbuf[32];
                        std::snprintf(ndbuf, sizeof(ndbuf), "Left %.0f km", snap.navigation_distance_m / 1000.0f);
                        push_text(r2_right, ndbuf, txt_col);
                    }
                    if (c.nav_remaining_time && c.nav_real_eta && nav_game_min > 0 && nav_real_min > 0) {
                        push_text(r2_right,
                                  "ETA ~" + FormatShortDuration(nav_real_min) + " (" +
                                      FormatShortDuration(nav_game_min) + ")",
                                  acc_col);
                    } else if (c.nav_real_eta && nav_real_min > 0) {
                        push_text(r2_right, "ETA ~" + FormatShortDuration(nav_real_min), acc_col);
                    } else if (c.nav_remaining_time && nav_game_min > 0) {
                        push_text(r2_right, "ETA " + FormatShortDuration(nav_game_min), muted_col);
                    }
                }

                if ((c.rest_game_time || c.rest_real_time) && snap.next_rest_stop_minutes != 0) {
                    if (rest_mandatory) {
                        std::string rtxt = c.rest_real_time
                                               ? ("REST NOW (+" + FormatShortDuration(rest_real_min) + ")")
                                               : ("REST NOW (+" + FormatShortDuration(snap.next_rest_stop_minutes) + ")");
                        push_pill(r2_right, rtxt, ImVec4(1.0f, 1.0f, 1.0f, 1.0f),
                                  ImVec4(0.88f, 0.15f, 0.15f, 0.55f + 0.40f * blink_phase));
                    } else {
                        const std::string prefix = rest_soon ? "Rest Soon " : "Rest ";
                        const ImVec4 rcol = rest_soon ? amber_col : muted_col;
                        if (c.rest_game_time && c.rest_real_time) {
                            push_text(r2_right,
                                      prefix + "~" + FormatShortDuration(rest_real_min) + " (" +
                                          FormatShortDuration(snap.next_rest_stop_minutes) + ")",
                                      rcol);
                        } else if (c.rest_real_time) {
                            push_text(r2_right,
                                      prefix + "~" + FormatShortDuration(rest_real_min),
                                      rcol);
                        } else {
                            push_text(r2_right,
                                      prefix + FormatShortDuration(snap.next_rest_stop_minutes),
                                      rcol);
                        }
                    }
                }
            }

            // Compute exact container width for full-width bar vs boxed horizontal
            const float win_pad_x = (is_full_width ? 16.0f : 12.0f) * cfg.scale;
            const bool auto_box_mode = (!is_full_width && cfg.box_width <= 0);
            const float max_wrap_w = std::max(260.0f, disp_w - 64.0f);
            float container_w = 0.0f;
            if (is_full_width) {
                container_w = std::max(260.0f, disp_w - win_pad_x * 2.0f);
            } else if (!auto_box_mode) {
                container_w = is_edit
                                  ? std::max(240.0f, ImGui::GetContentRegionAvail().x)
                                  : std::max(240.0f, std::clamp(static_cast<float>(cfg.box_width), 280.0f, disp_w - 24.0f) - win_pad_x * 2.0f);
            } else {
                const auto f1 = MergeZones(r1_left, r1_center, r1_right, sep_col);
                const auto f2 = MergeZones(r2_left, r2_center, r2_right, sep_col);
                const float w1 = std::min(max_wrap_w, MeasureTokensWidth(f1, cfg.scale));
                const float w2 = std::min(max_wrap_w, MeasureTokensWidth(f2, cfg.scale));
                container_w = std::max(w1, w2);
            }

            const bool spread_zones = is_full_width && (cfg.bar_align == "spread");
            RenderTokenRow(r1_left, r1_center, r1_right, sep_col, container_w, max_wrap_w, auto_box_mode, spread_zones, cfg.bar_align, cfg.scale);

            if (c.truck_rpm_bar && snap.engine_rpm_limit > 100.0f) {
                const float frac = std::clamp(snap.engine_rpm / snap.engine_rpm_limit, 0.0f, 1.0f);
                const ImVec4 bar_col = (frac > 0.85f) ? red_col : ((frac > 0.65f) ? amber_col : acc_col);
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, bar_col);
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
                ImGui::ProgressBar(frac, ImVec2(container_w, 4.0f * cfg.scale), "");
                ImGui::PopStyleColor(2);
            }

            if (!r2_left.empty() || !r2_center.empty() || !r2_right.empty()) {
                RenderTokenRow(r2_left, r2_center, r2_right, sep_col, container_w, max_wrap_w, auto_box_mode, spread_zones, cfg.bar_align, cfg.scale);
            }
        } else {
            // ======================== VERTICAL BOXED PANEL MODE ========================
            auto row_kv = [&](const char* label, const std::string& val, const ImVec4& vcol) {
                ImGui::TextColored(muted_col, "%s", label);
                const float tw = ImGui::CalcTextSize(val.c_str()).x;
                const float avail = ImGui::GetContentRegionAvail().x;
                if (avail > tw + 6.0f) {
                    ImGui::SameLine(ImGui::GetCursorPosX() + avail - tw);
                } else {
                    ImGui::SameLine();
                }
                ImGui::TextColored(vcol, "%s", val.c_str());
            };
            auto section_hdr = [&](const char* title) {
                if (!cfg.show_section_titles) return;
                ImGui::Spacing();
                ImGui::TextColored(acc_col, "%s", title);
                ImGui::Separator();
            };

            if (c.truck_fleet_or_plate) {
                DrawPillBadge(fleet_tag.c_str(), acc_col, ImVec4(acc_col.x, acc_col.y, acc_col.z, 0.18f));
            }
            if (c.recording_status && snap.job_active) {
                ImGui::SameLine();
                DrawRecordingPill(blink_phase);
            }
            if (c.real_clock) {
                const std::string clk = FormatRealClock();
                const float tw = ImGui::CalcTextSize(clk.c_str()).x;
                ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 6.0f, ImGui::GetWindowContentRegionMax().x - tw));
                ImGui::TextColored(muted_col, "%s", clk.c_str());
            }

            section_hdr(veh_kind == HudVehicleKind::Coach ? "COACH" : (veh_kind == HudVehicleKind::Car ? "MOBIL" : "TRUK"));
            if (c.truck_brand_model && !snap.truck_name.empty()) {
                row_kv("Unit", snap.truck_brand + " " + snap.truck_name, txt_col);
            }
            if (c.truck_speed) {
                char sb[40];
                std::snprintf(sb, sizeof(sb), "%d %s", static_cast<int>(std::lround(speed_disp)), speed_unit);
                row_kv("Kecepatan", sb, over_road_limit ? red_col : txt_col);
            }
            if (c.truck_cruise_control && snap.cruise_control_kmh > 1.0f) {
                char cb[24];
                std::snprintf(cb, sizeof(cb), "%d %s", static_cast<int>(std::lround(cc_disp)), speed_unit);
                row_kv("Cruise Control", cb, green_col);
            }
            if (c.truck_gear) {
                row_kv("Gigi", FormatGear(snap.displayed_gear != 0 ? snap.displayed_gear : snap.current_gear), acc_col);
            }
            if (c.truck_rpm) {
                row_kv("RPM Mesin", std::to_string(static_cast<int>(std::lround(snap.engine_rpm))), txt_col);
            }
            if (c.truck_rpm_bar && snap.engine_rpm_limit > 100.0f) {
                const float frac = std::clamp(snap.engine_rpm / snap.engine_rpm_limit, 0.0f, 1.0f);
                const ImVec4 bar_col = (frac > 0.85f) ? red_col : ((frac > 0.65f) ? amber_col : acc_col);
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, bar_col);
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
                ImGui::ProgressBar(frac, ImVec2(-1.0f, 5.0f * cfg.scale), "");
                ImGui::PopStyleColor(2);
            }
            if (c.truck_odometer && snap.odometer_km > 0.0f) {
                char ob[32];
                std::snprintf(ob, sizeof(ob), "%.0f km", snap.odometer_km);
                row_kv("Odometer", ob, muted_col);
            }
            if (c.truck_retarder && snap.retarder_level > 0) {
                row_kv("Retarder", "Level " + std::to_string(snap.retarder_level), amber_col);
            }
            if (c.truck_air_pressure) {
                char ab[24];
                std::snprintf(ab, sizeof(ab), "%.0f psi", snap.brake_air_pressure_psi);
                row_kv("Angin Rem", ab, snap.brake_air_pressure_psi < 70.0f ? red_col : txt_col);
            }
            if (c.truck_damage) {
                char db[24];
                std::snprintf(db, sizeof(db), "%.1f%%", truck_dmg_pct);
                row_kv(veh_kind == HudVehicleKind::Coach ? "Kerusakan Coach"
                       : (veh_kind == HudVehicleKind::Car ? "Kerusakan Mobil" : "Kerusakan Truk"),
                       db, DamagePctColor(truck_dmg_pct));
            }
            if (c.trailer_damage && snap.trailer_connected) {
                char db[24];
                std::snprintf(db, sizeof(db), "%.1f%%", trailer_dmg_pct);
                row_kv("Kerusakan Trailer", db, DamagePctColor(trailer_dmg_pct));
            }
            if (c.fuel_section && (c.fuel_volume || c.fuel_range)) {
                char fb[40];
                if (c.fuel_volume && c.fuel_range) {
                    std::snprintf(fb, sizeof(fb), "%.0fL (%.0f km)", snap.fuel_current, snap.fuel_range_km);
                } else if (c.fuel_volume) {
                    std::snprintf(fb, sizeof(fb), "%.0f Liter", snap.fuel_current);
                } else {
                    std::snprintf(fb, sizeof(fb), "%.0f km", snap.fuel_range_km);
                }
                row_kv("Bahan Bakar", fb, snap.fuel_warning ? red_col : txt_col);
            }
            if (c.indicators_section) {
                std::string ind;
                if (snap.light_lblinker) ind += "Kiri ";
                if (snap.light_rblinker) ind += "Kanan ";
                if (snap.hazard_warning) ind += "Hazard ";
                if (snap.light_high_beam) ind += "Jauh ";
                else if (snap.light_low_beam) ind += "Lampu ";
                if (snap.light_beacon) ind += "Rotator ";
                if (snap.differential_lock) ind += "Diff ";
                if (snap.parking_brake) ind += "Parkir ";
                if (snap.truck_lift_axle && c.truck_lift_axle) ind += "As Naik ";
                if (!ind.empty()) row_kv("Indikator", ind, amber_col);
            }

            if (c.job_info && snap.job_active) {
                section_hdr("PEKERJAAN");
                if (c.job_miles_type) {
                    const auto mb = ComputeMilesBadge(snap);
                    const float b_alpha = (mb.blink && c.job_miles_blink) ? (0.35f + 0.65f * blink_phase) : 0.20f;
                    DrawPillBadge(mb.label.c_str(), mb.color, ImVec4(mb.color.x, mb.color.y, mb.color.z, b_alpha));
                    if (c.job_hardcore_badge) {
                        ImGui::SameLine();
                        const bool hc_ok = snap.hardcore_eligible_at_start && !snap.hardcore_disqualified;
                        const ImVec4 hc_col = hc_ok ? green_col : muted_col;
                        DrawPillBadge(hc_ok ? "Hardcore" : "Non-Hardcore", hc_col, ImVec4(hc_col.x, hc_col.y, hc_col.z, 0.16f));
                    }
                }
                if (c.job_driving_style) {
                    const auto ds = ComputeDrivingStyle(snap);
                    char ds_val[48];
                    std::snprintf(ds_val, sizeof(ds_val), "%s (%d) - %s", ds.grade, ds.score, ds.label);
                    row_kv("Gaya Mengemudi", ds_val, ds.color);
                }
                if (c.job_tracked_id && !snap.active_job_db_id.empty()) {
                    row_kv("ID Pekerjaan", "#" + snap.active_job_db_id, muted_col);
                }
                if (c.job_route && !snap.origin_city.empty()) {
                    row_kv("Rute", snap.origin_city + " -> " + snap.destination_city, txt_col);
                }
                if (c.job_cargo) {
                    if (is_coach_job) {
                        const std::string pax_lbl = FormatCoachPassengersLabel(snap);
                        if (!pax_lbl.empty()) row_kv("Penumpang", pax_lbl, txt_col);
                    } else if (!snap.cargo_name.empty()) {
                        std::string cg = snap.cargo_name;
                        if (c.job_cargo_mass && snap.cargo_mass_kg > 100.0f) {
                            char mb[24];
                            std::snprintf(mb, sizeof(mb), " (%.0f ton)", snap.cargo_mass_kg / 1000.0f);
                            cg += mb;
                        }
                        row_kv("Kargo", cg, txt_col);
                    }
                }
                if (c.job_cargo_price) {
                    const double rate = (snap.active_job_locked_price > 0.0) ? snap.active_job_locked_price : 1.5;
                    const double mult = snap.is_special_job ? 2.0 : 1.0;
                    const double planned_km = static_cast<double>(snap.planned_distance_km);
                    const double driven_km = snap.job_driven_distance_km;
                    const double eff_km = (planned_km > 0.0)
                                              ? std::min(std::max(driven_km, planned_km), planned_km * 1.25)
                                              : std::max(0.0, driven_km);
                    const long long est_nc = static_cast<long long>(std::llround(eff_km * rate * mult));
                    char pbuf[64];
                    if (est_nc > 0) {
                        std::snprintf(pbuf, sizeof(pbuf), "%.2f NC/km (~%lld NC)", rate, est_nc);
                    } else {
                        std::snprintf(pbuf, sizeof(pbuf), "%.2f NC/km", rate);
                    }
                    row_kv(is_coach_job ? "Tarif Rute" : "Harga Kargo", pbuf, amber_col);
                }
                if (c.job_cargo_damage) {
                    if (is_coach_job) {
                        char sb[24];
                        std::snprintf(sb, sizeof(sb), "%.0f%%", coach_sat_pct);
                        row_kv("Kepuasan Penumpang", sb, SatisfactionPctColor(coach_sat_pct));
                    } else if (!is_car_job) {
                        char cb[24];
                        std::snprintf(cb, sizeof(cb), "%.1f%%", cargo_dmg_pct);
                        row_kv("Kerusakan Kargo", cb, DamagePctColor(cargo_dmg_pct));
                    }
                }
                if (c.job_logged_distance) {
                    char jb[24];
                    std::snprintf(jb, sizeof(jb), "%.1f km", snap.job_driven_distance_km);
                    row_kv("Jarak Tercatat", jb, acc_col);
                }
                if (c.job_fuel_economy && snap.job_driven_distance_km >= 5.0f && snap.job_fuel_consumed_liters > 0.1f) {
                    char eb[24];
                    std::snprintf(eb, sizeof(eb), "%.1f L/100km", (snap.job_fuel_consumed_liters / snap.job_driven_distance_km) * 100.0f);
                    row_kv("Konsumsi BBM", eb, muted_col);
                }
            }

            if (c.nav_section || c.rest_game_time || c.rest_real_time) {
                section_hdr("NAVIGASI & ISTIRAHAT");
                if (c.nav_section && c.nav_speed_limit && snap.speed_limit_kmh > 1.0f) {
                    char lb[24];
                    std::snprintf(lb, sizeof(lb), "%d %s", static_cast<int>(std::lround(limit_disp)), speed_unit);
                    row_kv("Batas Kecepatan", lb, over_road_limit ? red_col : amber_col);
                }
                if (c.nav_section && c.nav_remaining_distance && snap.navigation_distance_m > 10.0f) {
                    char db[24];
                    std::snprintf(db, sizeof(db), "%.0f km", snap.navigation_distance_m / 1000.0f);
                    row_kv("Sisa Jarak", db, txt_col);
                }
                if (c.nav_section && c.nav_remaining_time && nav_game_min > 0) {
                    row_kv("ETA (Game)", FormatShortDuration(nav_game_min), muted_col);
                }
                if (c.nav_section && c.nav_real_eta && nav_real_min > 0) {
                    row_kv("ETA (Real)", "~" + FormatShortDuration(nav_real_min), acc_col);
                }
                if ((c.rest_game_time || c.rest_real_time) && snap.next_rest_stop_minutes != 0) {
                    if (rest_mandatory) {
                        row_kv("Rest Now",
                               c.rest_real_time
                                   ? ("+" + FormatShortDuration(rest_real_min))
                                   : ("+" + FormatShortDuration(snap.next_rest_stop_minutes)),
                               red_col);
                    } else {
                        const char* rest_lbl = rest_soon ? "Rest Soon" : "Next Rest";
                        const ImVec4 rcol = rest_soon ? amber_col : acc_col;
                        if (c.rest_game_time && c.rest_real_time) {
                            row_kv(rest_lbl,
                                   "~" + FormatShortDuration(rest_real_min) + " (" +
                                       FormatShortDuration(snap.next_rest_stop_minutes) + ")",
                                   rcol);
                        } else if (c.rest_real_time) {
                            row_kv(rest_lbl, "~" + FormatShortDuration(rest_real_min), rcol);
                        } else {
                            row_kv(rest_lbl, FormatShortDuration(snap.next_rest_stop_minutes), muted_col);
                        }
                    }
                }
            }

            if (c.mp_server || c.radio_status || c.game_clock) {
                section_hdr("INFO LAIN");
                if (c.mp_server) row_kv("Server", snap.server_mode, muted_col);
                if (c.radio_status && radio.connected && !radio.channel.empty()) {
                    row_kv("Radio", radio.channel + (radio.transmitting ? " (Bicara)" : ""),
                           radio.transmitting ? red_col : green_col);
                }
                if (c.game_clock && snap.game_time_minutes > 0) {
                    row_kv("Jam Game", FormatGameClock(snap.game_time_minutes), muted_col);
                }
            }
        }

        // Persist layout change, dragged position, or resized box width in Edit Mode
        if (is_edit) {
            bool need_save = false;
            float new_pos_x = cfg.pos_x;
            float new_pos_y = cfg.pos_y;
            int new_box_w = cfg.box_width;

            if (layout_changed_in_edit || align_changed_in_edit) {
                need_save = true;
            } else if (!is_full_width && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                const ImVec2 win_pos = ImGui::GetWindowPos();
                const ImVec2 win_sz = ImGui::GetWindowSize();
                const float anchor_x = (cfg.layout == "horizontal") ? (win_pos.x + win_sz.x * 0.5f) : win_pos.x;
                const float anchor_y = win_pos.y;
                const float norm_x = std::clamp(anchor_x / disp_w, 0.01f, 0.99f);
                const float norm_y = std::clamp(anchor_y / disp_h, 0.005f, 0.95f);

                if (std::fabs(norm_x - cfg.pos_x) > 0.002f || std::fabs(norm_y - cfg.pos_y) > 0.002f) {
                    new_pos_x = norm_x;
                    new_pos_y = norm_y;
                    need_save = true;
                }
                const int cur_w = static_cast<int>(std::lround(win_sz.x));
                if (cfg.box_width > 0 && std::abs(cur_w - cfg.box_width) >= 6) {
                    new_box_w = std::clamp(cur_w, 220, 1800);
                    need_save = true;
                }
            }

            if (need_save) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (layout_changed_in_edit) {
                    settings_.layout = NormalizeLayout(next_layout_choice);
                }
                if (align_changed_in_edit) {
                    settings_.bar_align = NormalizeBarAlign(next_align_choice);
                }
                settings_.pos_x = new_pos_x;
                settings_.pos_y = new_pos_y;
                settings_.box_width = new_box_w;
                SaveLocked();
                std::error_code ec;
                const auto p = GetSettingsFilePath();
                if (!p.empty() && std::filesystem::exists(p, ec)) {
                    last_mtime_ = std::filesystem::last_write_time(p, ec);
                    has_last_mtime_ = !ec;
                }
            }
        }
    }
    ImGui::End();

    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor(4);
}

} // namespace nismara::ui
