#include "w3_log.h"
#include "w3_scale.h"
#include <math.h>

#include "wylyn3d_v03_config.h"
#include "w3_m5_u177_probe.h"

#ifndef W3_SCALE_BACKEND_DISABLED
#define W3_SCALE_BACKEND_DISABLED 0
#endif
#ifndef W3_SCALE_BACKEND_SIMULATED
#define W3_SCALE_BACKEND_SIMULATED 2
#endif
#ifndef W3_SCALE_BACKEND_REAL_U177
#define W3_SCALE_BACKEND_REAL_U177 1
#endif
#ifndef W3_SCALE_BACKEND
#define W3_SCALE_BACKEND W3_SCALE_BACKEND_DISABLED
#endif

namespace w3 {
namespace {
} // namespace

void Scale::begin() {
    state_ = ScaleState{};
    changed_ = true;
#if W3_SCALE_BACKEND == W3_SCALE_BACKEND_SIMULATED
    state_.online = true;
    state_.valid = true;
    state_.tare_ok = true;
    state_.cal_ok = true;
    state_.stable = true;
    state_.fault = false;
    state_.weight_g = 0.0f;
    state_.instant_g = 0.0f;
    state_.range_g = 0.0f;
    state_.raw = 0;
    state_.fault_count = 0;
    state_.message = "SIMULATION : vide 0 g";
#elif W3_SCALE_BACKEND == W3_SCALE_BACKEND_REAL_U177
    state_.message = "M5 U177 : attente capteur / tare";
#elif W3_SCALE_BACKEND == W3_SCALE_BACKEND_DISABLED
    state_.message = "Source balance desactivee";
#endif
}

const char* Scale::backendName() const {
#if W3_SCALE_BACKEND == W3_SCALE_BACKEND_SIMULATED
    return "simulated";
#elif W3_SCALE_BACKEND == W3_SCALE_BACKEND_REAL_U177
    return "real-u177";
#else
    return "disabled";
#endif
}

bool Scale::isSimulated() const {
#if W3_SCALE_BACKEND == W3_SCALE_BACKEND_SIMULATED
    return true;
#else
    return false;
#endif
}

bool Scale::consumeChanged() {
    const bool result = changed_;
    changed_ = false;
    return result;
}

void Scale::markChanged() {
    changed_ = true;
}

void Scale::setSimulatedWeight(float weight_g, bool stable) {
#if W3_SCALE_BACKEND == W3_SCALE_BACKEND_SIMULATED
    if (weight_g < 0.0f) weight_g = 0.0f;

    state_.online = true;
    state_.valid = true;
    state_.tare_ok = true;
    state_.cal_ok = true;
    state_.stable = stable;
    state_.fault = false;
    state_.fault_count = 0;
    state_.weight_g = weight_g;
    state_.instant_g = weight_g;
    state_.range_g = stable ? 0.2f : 8.0f;
    state_.raw = (int)lroundf(weight_g * 100.0f);

    if (weight_g < 1.0f) {
        state_.message = stable
            ? "SIMULATION : vide 0 g"
            : "SIMULATION : vide instable";
    } else {
        state_.message = String("SIMULATION : bobine ") +
            String((int)lroundf(weight_g)) + " g";
        if (!stable) state_.message += " (instable)";
    }

    markChanged();
#else
    (void)weight_g;
    (void)stable;
#endif
}

void Scale::service() {
#if W3_SCALE_BACKEND == W3_SCALE_BACKEND_REAL_U177
    // Ne jamais relire Wire ici : la sonde U177 / le mutex gardent
    // l'exclusivite des acquisitions et des operations de tare/calibration.
    static uint32_t lastPoll = 0;
    const uint32_t now = millis();
    if ((uint32_t)(now - lastPoll) < 150UL) return;
    lastPoll = now;

    W3M5U177View v;
    w3_m5_u177_get_view(v);
    // Un poids 'stable' de plusieurs secondes n'est PAS une preuve fraiche.
    // Lorsqu'une tare/calibration est en cours, toute transaction est bloquee.
    const bool fresh = v.confirmed_ms != 0 &&
                       (uint32_t)(now - v.confirmed_ms) <= 3000UL;
    const bool busy = w3_m5_u177_cal_busy();
    // Une forte valeur negative reste visible sur l'interface locale
    // pour recuperer la tare, mais n'est jamais une pesee exploitable
    // par le Web, Bambuddy ou les transactions NFC.
    const bool weight_sane_for_stock = isfinite(v.weight_g) &&
                                      v.weight_g >= -5.0f &&
                                      v.weight_g <= 5200.0f;
    const bool usable = v.online && v.valid && v.tare_ok && v.cal_ok &&
                        weight_sane_for_stock && fresh && !v.fault && !busy;
    const bool stable = usable && v.stable;
    const bool changed = state_.online != v.online ||
                         state_.valid != usable ||
                         state_.tare_ok != v.tare_ok ||
                         state_.cal_ok != v.cal_ok ||
                         state_.stable != stable ||
                         state_.fault != v.fault ||
                         state_.raw != v.raw ||
                         state_.fault_count != v.fault_count ||
                         state_.weight_g != v.weight_g ||
                         state_.instant_g != v.instant_g ||
                         state_.range_g != v.range_g;
    state_.online = v.online;
    state_.valid = usable;
    state_.tare_ok = v.tare_ok;
    state_.cal_ok = v.cal_ok;
    state_.stable = stable;
    state_.fault = v.fault || busy || !fresh;
    state_.raw = v.raw;
    state_.fault_count = v.fault_count;
    // C'est la mesure CONFIRMEE, jamais instant_g, qui circule dans
    // nfc_weight_sync_service, identify, l'offline queue et le Bridge.
    state_.weight_g = v.weight_g;
    state_.instant_g = v.instant_g;
    state_.range_g = v.range_g;
    const char* message = !v.online ? "M5 U177 : indisponible" :
                          busy ? "M5 U177 : tare/calibration en cours" :
                          !v.tare_ok ? "M5 U177 : tare requise" :
                          !v.cal_ok ? "M5 U177 : calibration requise" :
                          !fresh ? "M5 U177 : mesure trop ancienne" :
                          stable ? "M5 U177 : pesee stable" :
                                   "M5 U177 : stabilisation";
    const bool messageChanged = state_.message != message;
    if (messageChanged) state_.message = message;
    if (changed || messageChanged) markChanged();
#endif
}

void Scale::requestTare() {
#if W3_SCALE_BACKEND == W3_SCALE_BACKEND_SIMULATED
    setSimulatedWeight(0.0f, true);
    state_.message = "SIMULATION : tare 0 g";
    markChanged();
    return;
#elif W3_SCALE_BACKEND == W3_SCALE_BACKEND_REAL_U177
    // L'interface tactile continue d'utiliser tare_start_ui(), qui affiche
    // le suivi asynchrone. Cet appel reste disponible pour les autres clients.
    if (!w3_m5_u177_cal_busy()) w3_m5_u177_cal_start_tare();
    return;
#endif
    state_.message = "Tare indisponible pour ce backend";
    markChanged();
}

} // namespace w3
