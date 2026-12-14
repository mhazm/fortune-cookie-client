#include "core/telemetry_state.hpp"
#include "core/logger.hpp"

#include <algorithm>
#include <cctype>

namespace nismara::core {

namespace {

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string StripVehiclePrefix(const std::string& id) {
    const std::string lower = ToLowerAscii(id);
    if (lower.rfind("vehicle.", 0) == 0) {
        return lower.substr(8);
    }
    return lower;
}

std::string NormalizeStrictName(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    bool prev_space = true;
    for (unsigned char ch : raw) {
        if (std::isspace(ch)) {
            if (!prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
        } else {
            out.push_back(static_cast<char>(std::tolower(ch)));
            prev_space = false;
        }
    }
    if (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

bool IsGenericModFleetId(const std::string& db_in_game_id, const std::string& active_game_id) {
    const std::string g = ToLowerAscii(active_game_id);
    const bool is_ats_session = (g == "ats" || g == "amtrucks" || g == "2");
    const std::string expected_full =
        is_ats_session ? "vehicle.generic.mod.ats" : "vehicle.generic.mod.ets2";
    const std::string expected_short = StripVehiclePrefix(expected_full);
    const std::string lower = ToLowerAscii(db_in_game_id);
    const std::string short_id = StripVehiclePrefix(lower);
    return !lower.empty() && (lower == expected_full || short_id == expected_short);
}

bool IsAnyGenericModFleetId(const std::string& db_in_game_id) {
    const std::string lower = ToLowerAscii(db_in_game_id);
    return lower.rfind("vehicle.generic.mod.", 0) == 0 || lower.rfind("generic.mod.", 0) == 0;
}

bool IsKnownStoreVehicleId(
    const std::string& in_game_canonical,
    const std::string& in_game_short,
    const std::vector<std::string>& known_store_ids) {
    if (in_game_canonical.empty() || known_store_ids.empty()) {
        return false;
    }
    for (const auto& raw_id : known_store_ids) {
        const std::string sid = ToLowerAscii(raw_id);
        if (sid.empty()) continue;
        if (sid == in_game_canonical || (!in_game_short.empty() && StripVehiclePrefix(sid) == in_game_short)) {
            return true;
        }
    }
    return false;
}

bool IsFleetAtsVehicle(const DriverFleetVehicle& f) {
    const std::string gid = ToLowerAscii(f.game_id);
    if (gid == "2" || gid == "ats" || gid == "amtrucks") {
        return true;
    }
    const std::string ig = ToLowerAscii(f.in_game_id);
    if (ig.find("westernstar") != std::string::npos ||
        ig.find("mack.") != std::string::npos ||
        ig.find("kenworth") != std::string::npos ||
        ig.find("peterbilt") != std::string::npos ||
        ig.find("freightliner") != std::string::npos ||
        ig.find("international") != std::string::npos ||
        ig.find("volvo.vnl") != std::string::npos ||
        ig.find(".ats") != std::string::npos) {
        return true;
    }
    return false;
}

bool IsFleetMatchingGame(const DriverFleetVehicle& f, const std::string& active_game_id) {
    const std::string g = ToLowerAscii(active_game_id);
    const bool is_ats_session = (g == "ats" || g == "amtrucks" || g == "2");
    return IsFleetAtsVehicle(f) == is_ats_session;
}

} // namespace

TelemetryState& TelemetryState::Instance() {
    static TelemetryState instance;
    return instance;
}

TelemetrySnapshot TelemetryState::GetSnapshot() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return snapshot_;
}

DriverAccountProfile TelemetryState::GetDriverAccount() const {
    std::shared_lock<std::shared_mutex> lock(account_mutex_);
    return driver_account_;
}

void TelemetryState::SetManualFleetOverride(const std::string& fleet_number) {
    {
        std::unique_lock<std::shared_mutex> lock(account_mutex_);
        driver_account_.manual_override_fleet_number = fleet_number;
    }
    MatchActiveFleet();
}

void TelemetryState::MatchActiveFleet() {
    const TelemetrySnapshot snap = GetSnapshot();

    std::unique_lock<std::shared_mutex> lock(account_mutex_);
    auto& acc = driver_account_;

    if (acc.fleets.empty()) {
        acc.active_fleet_index = -1;
        acc.active_fleet_match_reason = "No fleets in garage";
        return;
    }

    const std::string in_game_canonical = ToLowerAscii(snap.truck_in_game_id);
    const std::string in_game_short = StripVehiclePrefix(snap.truck_in_game_id);
    const std::string in_game_full_title = NormalizeStrictName(snap.truck_brand + " " + snap.truck_name);
    const std::string in_game_model_norm = NormalizeStrictName(snap.truck_name);
    const std::string in_game_brand_norm = NormalizeStrictName(snap.truck_brand);
    const std::string in_game_brand_id_norm = NormalizeStrictName(snap.truck_brand_id);
    const bool has_store_catalog = !acc.known_store_in_game_ids.empty();
    const bool is_known_store_vehicle =
        IsKnownStoreVehicleId(in_game_canonical, in_game_short, acc.known_store_in_game_ids);

    // 0. Check manual override first, but only when compatible with the actually driven vehicle
    //    (e.g. choosing between duplicate owned units or selecting a generic mod slot for a real mod truck).
    if (!acc.manual_override_fleet_number.empty()) {
        for (size_t i = 0; i < acc.fleets.size(); ++i) {
            const auto& f = acc.fleets[i];
            if (f.fleet_number != acc.manual_override_fleet_number) {
                continue;
            }
            if (!IsFleetMatchingGame(f, snap.game_id)) {
                break;
            }
            const std::string db_in_game_id = ToLowerAscii(f.in_game_id);
            const std::string db_short_id = StripVehiclePrefix(f.in_game_id);
            const bool is_generic_mod = IsGenericModFleetId(db_in_game_id, snap.game_id);
            const bool exact_id_ok = !in_game_canonical.empty() && !db_in_game_id.empty() &&
                                     !IsAnyGenericModFleetId(db_in_game_id) &&
                                     (in_game_canonical == db_in_game_id ||
                                      (!in_game_short.empty() && in_game_short == db_short_id));
            const bool generic_mod_ok =
                is_generic_mod && !in_game_canonical.empty() && (!has_store_catalog || !is_known_store_vehicle);
            const bool missing_id_ok = in_game_canonical.empty() || db_in_game_id.empty();

            if (exact_id_ok || generic_mod_ok || missing_id_ok) {
                acc.active_fleet_index = static_cast<int>(i);
                acc.active_fleet_match_reason = "Manual Selection (" + f.fleet_number + ")";
                return;
            }
            break;
        }
    }

    if (snap.truck_in_game_id.empty() && snap.truck_brand.empty() && snap.truck_name.empty()) {
        acc.active_fleet_index = -1;
        acc.active_fleet_match_reason = "Waiting for in-game vehicle";
        return;
    }

    int best_idx = -1;
    int best_score = 0;
    std::string best_reason = "Unregistered vehicle in garage";

    for (size_t i = 0; i < acc.fleets.size(); ++i) {
        const auto& f = acc.fleets[i];
        if (!IsFleetMatchingGame(f, snap.game_id)) {
            continue;
        }
        int score = 0;
        std::string reason;

        const std::string db_in_game_id = ToLowerAscii(f.in_game_id);
        const std::string db_short_id = StripVehiclePrefix(f.in_game_id);
        const bool is_any_generic_mod = IsAnyGenericModFleetId(db_in_game_id);
        const bool is_game_generic_mod = IsGenericModFleetId(db_in_game_id, snap.game_id);

        // Tier 1: Exact in_game_id match (e.g. "vehicle.renault.t" == "vehicle.renault.t")
        if (!in_game_canonical.empty() && !db_in_game_id.empty() && !is_any_generic_mod) {
            if (in_game_canonical == db_in_game_id || (!in_game_short.empty() && in_game_short == db_short_id)) {
                score = 1000;
                reason = "Auto-Matched via ID (" + f.fleet_number + ")";
            }
        }

        // Tier 2: Strict exact Brand + Model Name match ONLY when either side lacks an in_game_id.
        // Never run fuzzy/substring matching when both sides have explicit, differing in_game_id values
        // (prevents 1-letter models like "T"/"S"/"R" matching "Renault Premium" or other models).
        const bool both_have_explicit_ids = !in_game_canonical.empty() && !db_in_game_id.empty();
        if (score == 0 && !both_have_explicit_ids && !is_any_generic_mod && !f.model_name.empty()) {
            const std::string fleet_model_norm = NormalizeStrictName(f.model_name);
            const std::string fleet_brand_norm = NormalizeStrictName(f.brand_name);
            const std::string fleet_full_norm =
                NormalizeStrictName(f.brand_name + " " + f.model_name);

            const bool model_match =
                (!in_game_model_norm.empty() && in_game_model_norm == fleet_model_norm) ||
                (!in_game_full_title.empty() && !fleet_full_norm.empty() && in_game_full_title == fleet_full_norm);

            const bool brand_match =
                fleet_brand_norm.empty() ||
                (!in_game_brand_norm.empty() && in_game_brand_norm == fleet_brand_norm) ||
                (!in_game_brand_id_norm.empty() && in_game_brand_id_norm == fleet_brand_norm);

            if (model_match && brand_match) {
                score = 500;
                reason = "Auto-Matched via Model (" + f.fleet_number + ")";
            }
        }

        // Tier 3: Generic Mod Unit Fallback (vehicle.generic.mod.ets2 / vehicle.generic.mod.ats)
        // ONLY when the driven vehicle is confirmed NOT to be an official Fleet Store model.
        if (score == 0 && is_game_generic_mod && !in_game_canonical.empty() &&
            has_store_catalog && !is_known_store_vehicle) {
            score = 400;
            reason = "Auto-Matched via Mod Unit (" + f.fleet_number + ")";
        }

        if (score > 0) {
            // Tie-breakers when driver owns multiple trucks of the same model:
            if (f.status == "active") {
                score += 20;
            }
            if (f.is_assigned_driver) {
                score += 10;
            }

            if (score > best_score) {
                best_score = score;
                best_idx = static_cast<int>(i);
                best_reason = reason;
            }
        }
    }

    acc.active_fleet_index = best_idx;
    acc.active_fleet_match_reason = best_reason;

    const std::string match_key = snap.game_id + "|" + snap.truck_in_game_id + "|" + best_reason;
    static std::string last_logged_match;
    if (match_key != last_logged_match) {
        last_logged_match = match_key;
        Logger::Instance().Info(
            "FLEET",
            "Vehicle '" + snap.truck_in_game_id + "' (" + snap.truck_brand + " " + snap.truck_name +
                ", game=" + snap.game_id + ") -> " + best_reason);
    }
}

void TelemetryState::Reset() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    snapshot_ = TelemetrySnapshot{};
}

} // namespace nismara::core
