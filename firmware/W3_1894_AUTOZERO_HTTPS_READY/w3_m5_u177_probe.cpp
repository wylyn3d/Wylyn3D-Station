#include <Arduino.h>
#include <Preferences.h>
#include <Wire.h>
#include <math.h>
#include <string.h>

#include "w3_log.h"
#include "w3_m5_u177_probe.h"
#include "w3_u177_zero_reference.h"
#include "w3_i2c_bus.h"
#include "w3_bridge_runtime.h"
#include "w3_tls_serial_commands.h"
#include "w3_setup_serial_status.h"
#include "w3_setup_wifi_hook.h"
#include <HTTPClient.h>
#include "w3_serial_http_client.h"

namespace {

constexpr uint8_t ADDR = 0x26;
constexpr uint8_t REG_RAW = 0x00;
constexpr uint8_t REG_WEIGHT = 0x10;
constexpr uint8_t REG_GAP = 0x40;
constexpr uint8_t REG_TARE = 0x50;
// V1.8.80 : reference physique du plateau vide (ADC brut, non tare).
// La reference est enregistree UNIQUEMENT apres une tare demandee par
// l'utilisateur et validee. Jamais apres une tare automatique.
// V1.8.93 : U177 derive sensiblement au redemarrage. L'ancien seuil de
// 2000 points (~11g) rejetait une tare meme si le plateau vide affichait -1g.
// Marge demandee : ~100g pour GAP=-179.804 (18 000 points RAW).
// Elle ne constitue PAS une preuve absolue que le plateau est vide : toute
// masse <100g oubliee pourrait etre confondue avec une derive. Ne jamais
// mettre le plateau en charge pendant le demarrage/la tare.
// Securites independantes conservees : reference NVS, GAP, RAW stable,
// masse apparente, lecture pre/post tare stable et verification du zero.
// L'auto-tare ne re-ecrit jamais la reference NVS ; seule la tare MANUELLE
// confirmee par l'utilisateur actualise cette reference.
constexpr int32_t ZERO_RAW_MATCH_LIMIT = 18000;
constexpr int32_t ZERO_RAW_MANUAL_LIMIT = 18000;
// FIX-L : seule la tare MANUELLE explicite peut revalider un GAP change,
// a condition que le RAW reste tres proche de l'ancienne reference de vide
// et que la mesure de poids soit elle-meme proche de zero. La tare AUTO
// conserve la comparaison stricte au GAP NVS.
constexpr int32_t ZERO_RAW_MANUAL_GAP_CHANGED_LIMIT = 1500;
constexpr float ZERO_WEIGHT_MANUAL_GAP_CHANGED_LIMIT_G = 3.0f;
constexpr int32_t ZERO_RAW_LOG_DRIFT_LIMIT = 750;
constexpr int32_t ZERO_RAW_SPREAD_LIMIT = 500;
// V1.8.88 : la recuperation de zero est EXCEPTIONNELLE, jamais automatique.
// Ces seuils ne changent PAS la tare normale ni le seuil strict de demarrage.
constexpr int32_t ZERO_RECOVERY_DRIFT_RAW_LIMIT = 12000; // ~67 g avec GAP usuel
constexpr int32_t ZERO_RECOVERY_RETURN_RAW_LIMIT = 350;
constexpr int32_t ZERO_RECOVERY_LOAD_RAW_MIN = 12000;
constexpr float ZERO_RECOVERY_LOAD_WEIGHT_MIN_G = 100.0f;
constexpr float ZERO_RECOVERY_WEIGHT_RETURN_LIMIT_G = 3.0f;
constexpr uint32_t ZERO_RECOVERY_TIMEOUT_MS = 180000UL;
constexpr uint32_t ZERO_REFERENCE_MAGIC = W3_ZERO_REFERENCE_MAGIC; // W3Z1
using EmptyZeroReference = W3U177ZeroReference;
static_assert(sizeof(EmptyZeroReference) == 12, "Zero reference size");

// V1.8.66 : statistiques cumulatives depuis le demarrage du firmware.
// Elles n'interviennent PAS dans la tare ou les ecritures de GAP.
struct U177Diagnostics {
    uint32_t reads = 0;       // Operations logiques (max 2 tentatives)
    uint32_t read_ok = 0;
    uint32_t read_fail = 0;
    uint32_t retries_ok = 0;
    uint32_t tx_fail = 0;     // Tentatives I2C en echec TX
    uint32_t rx_fail = 0;     // Trames I2C incompletes, dont RX=0
    uint32_t lock_fail = 0;   // Mutex indisponible (diagnostic)
    uint32_t weight_invalid = 0;
    uint32_t raw_invalid = 0;
    uint32_t gap_invalid = 0;
    uint32_t pairs_ok = 0;    // Poids + RAW valides au meme cycle
    uint32_t suspect = 0;     // Candidats non confirmes par le filtre anti-pic
};
U177Diagnostics diag;

// Mutex deja cree dans lvgl_port_init(). Chaque transaction inclut
// la selection du registre ET la reception des octets (repeated-start).
struct U177BusGuard {
    bool ok;
    explicit U177BusGuard(uint32_t timeoutMs = 80)
        : ok(w3::shared_i2c_lock(timeoutMs)) {
        if (!ok) ++diag.lock_fail;
    }
    ~U177BusGuard() { if (ok) w3::shared_i2c_unlock(); }
    U177BusGuard(const U177BusGuard&) = delete;
    U177BusGuard& operator=(const U177BusGuard&) = delete;
};

void printDiagnostics(const char* label) {
    W3_LOG.printf(
        "[W3 M5 U177] DIAG %s reads=%lu ok=%lu fail=%lu recovered=%lu tx=%lu rx=%lu lock=%lu bad_weight=%lu bad_raw=%lu bad_gap=%lu pairs=%lu suspect=%lu\n",
        label,
        (unsigned long)diag.reads, (unsigned long)diag.read_ok,
        (unsigned long)diag.read_fail, (unsigned long)diag.retries_ok,
        (unsigned long)diag.tx_fail, (unsigned long)diag.rx_fail,
        (unsigned long)diag.lock_fail, (unsigned long)diag.weight_invalid,
        (unsigned long)diag.raw_invalid, (unsigned long)diag.gap_invalid,
        (unsigned long)diag.pairs_ok, (unsigned long)diag.suspect
    );
}

bool probeAddress() {
    U177BusGuard guard;
    if (!guard.ok) return false;
    Wire.beginTransmission(ADDR);
    return Wire.endTransmission(true) == 0;
}

// Diagnostic bref pour l'assistant tactile, sans dependance au moniteur serie.
char calError[112] = {};
char sampleError[104] = {};
void setCalError(const char* message) {
    snprintf(calError, sizeof(calError), "%s", message ? message : "");
}



bool detected = false;
bool manualTareReferenceRequested = false;
// FIX-M : une tare manuelle sous charge n'est PAS une reference de plateau vide.
// La mesure nette reste affichable localement mais le stock/NFC reste bloque.
bool manualLoadedTareSession = false;
// RAM uniquement : toute coupure redemarre la procedure a zero.
enum class ZeroRecoveryStage : uint8_t { Idle, EmptyVerified, LoadedVerified, Authorized };
struct ZeroRecoverySession {
    ZeroRecoveryStage stage = ZeroRecoveryStage::Idle;
    uint32_t started_ms = 0;
    int32_t empty_raw = 0;
    float empty_weight = 0.0f;
    float gap = 0.0f;
};
ZeroRecoverySession recovery;
char zeroNotice[160] = "Plateau vide : aucune masse ni bobine.";
void zeroNote(const char* text) {
    snprintf(zeroNotice, sizeof(zeroNotice), "%s", text ? text : "");
}
void clearZeroRecovery() { recovery = ZeroRecoverySession{}; }
bool recoveryExpired() {
    return recovery.stage != ZeroRecoveryStage::Idle &&
           (uint32_t)(millis() - recovery.started_ms) > ZERO_RECOVERY_TIMEOUT_MS;
}
// Empêche un GAP non confirme d'être considere calibre apres une seule lecture.
bool gapUncertain = false;
W3M5U177View view;
W3U177GapCache backupGap;
bool viewChanged = true;
bool hasAccepted = false;
float acceptedWeight = 0.0f;
float pendingWeight = 0.0f;
uint8_t pendingCount = 0;
float recent[4] = {};
uint8_t recentCount = 0;
uint8_t recentNext = 0;
uint32_t lastGoodMs = 0;
uint8_t consecutiveReadErrors = 0;

void resetWeightFilter() {
    hasAccepted = false;
    pendingCount = 0;
    recentCount = 0;
    recentNext = 0;
    view.stable = false;
    view.valid = false; // une tare invalide le poids confirme precedent
    view.confirmed_ms = 0;
    viewChanged = true;
}

bool acceptWeight(float weight, int32_t raw, uint32_t now) {
    // V1.8.81 : si le U177 prend une bobine comme zero au boot,
    // son retrait produit une grande valeur NEGATIVE. Il s'agit d'une
    // mesure lisible (recuperation tare), pas d'une panne I2C.
    // Les transactions stock/NFC restent verrouillees sans tare valide.
    if (!isfinite(weight) || weight < -5200.0f || weight > 5200.0f) {
        view.fault_count++;
        view.fault = true;
        viewChanged = true;
        return false;
    }

    view.online = true;
    view.fault = false;
    lastGoodMs = now;
    consecutiveReadErrors = 0;

    // V1.8.69 : l'interface voit chaque mesure physiquement plausible,
    // sans attendre le filtre de confirmation (qui reste inchange).
    // Une lecture isolee peut etre affichee en "Mesure...", mais elle
    // n'est PAS promue dans weight_g avant confirmation.
    view.instant_g = weight;
    if (raw > -100000000 && raw < 100000000) view.raw = (int)raw;
    viewChanged = true;

    // V1.8.68 : confirmer toute variation soudaine > 3 g, y compris
    // les floats plausibles mais incoherents vus apres plusieurs heures.
    // 2 lectures coherentes pour une charge reelle, 3 au-dela de 50 g.
    if (hasAccepted && fabsf(weight - acceptedWeight) > 3.0f) {
        const float tolerance = fmaxf(2.0f, fabsf(weight) * 0.01f);
        if (pendingCount > 0 && fabsf(weight - pendingWeight) <= tolerance) {
            if (pendingCount < 255) pendingCount++;
        } else {
            pendingWeight = weight;
            pendingCount = 1;
        }
        const uint8_t required = fabsf(weight - acceptedWeight) > 50.0f ? 3 : 2;
        if (pendingCount < required) {
            // Ne plus afficher "STABLE" pendant une transition de charge,
            // meme si le dernier poids confirme etait stable a zero.
            view.stable = false;
            ++diag.suspect;
            return false;
        }
    }

    pendingCount = 0;
    acceptedWeight = weight;
    hasAccepted = true;
    recent[recentNext] = weight;
    recentNext = (uint8_t)((recentNext + 1) % 4);
    if (recentCount < 4) recentCount++;

    float minWeight = recent[0];
    float maxWeight = recent[0];
    for (uint8_t i = 1; i < recentCount; i++) {
        minWeight = fminf(minWeight, recent[i]);
        maxWeight = fmaxf(maxWeight, recent[i]);
    }

    view.valid = true;
    view.confirmed_ms = now;
    view.weight_g = weight;
    view.instant_g = weight;
    view.range_g = maxWeight - minWeight;
    view.stable = (recentCount >= 3 && view.range_g <= 2.0f);
    // Une valeur RAW corrompue ne doit pas saturer l'affichage.
    if (raw > -100000000 && raw < 100000000) view.raw = (int)raw;
    viewChanged = true;
    return true;
}

bool read4(uint8_t reg, uint8_t data[4]) {
    ++diag.reads;
    uint8_t txCode = 0;
    uint8_t rxCount = 0;
    for (int attempt = 0; attempt < 2; ++attempt) {
        txCode = 0;
        rxCount = 0;
        {
            U177BusGuard guard;
            if (guard.ok) {
                Wire.beginTransmission(ADDR);
                Wire.write(reg);
                txCode = Wire.endTransmission(false);
                if (txCode == 0) {
                    rxCount = Wire.requestFrom(
                        ADDR, (uint8_t)4, (uint8_t)true);
                    if (rxCount == 4) {
                        bool allBytes = true;
                        for (int i = 0; i < 4; ++i) {
                            const int b = Wire.read();
                            if (b < 0) { allBytes = false; break; }
                            data[i] = (uint8_t)b;
                        }
                        if (allBytes) {
                            ++diag.read_ok;
                            if (attempt > 0) ++diag.retries_ok;
                            return true;
                        }
                    }
                    ++diag.rx_fail;
                    while (Wire.available()) Wire.read();
                } else {
                    ++diag.tx_fail;
                }
            }
        } // Liberer le mutex AVANT le delai de nouvelle tentative.
        if (attempt == 0) delay(5);
    }
    ++diag.read_fail;
    W3_LOG.printf(
        "[W3 M5 U177] I2C erreur reg=0x%02X TX=%u RX=%u\n",
        (unsigned)reg, (unsigned)txCode, (unsigned)rxCount);
    return false;
}

bool readFloat(uint8_t reg, float& value) {
    uint8_t data[4] = {};
    if (!read4(reg, data)) {
        if (reg == REG_GAP) backupGap.invalidate();
        return false;
    }
    float decoded = 0.0f;
    memcpy(&decoded, data, sizeof(decoded));
    // Eviter d'accepter des floats 'finis' mais irrealistes (ex: -1e38).
    if (!isfinite(decoded) ||
        (reg == REG_WEIGHT && (decoded < -5200.0f || decoded > 5200.0f)) ||
        (reg == REG_GAP && (fabsf(decoded) < 1.0f || fabsf(decoded) > 100000.0f))) {
        if (reg == REG_WEIGHT) ++diag.weight_invalid;
        if (reg == REG_GAP) ++diag.gap_invalid;
        if (reg == REG_GAP) backupGap.invalidate();
        return false;
    }
    value = decoded;
    if (reg == REG_GAP) backupGap.observe(decoded, millis());
    return true;
}

bool readRaw(int32_t& value) {
    uint8_t data[4] = {};
    if (!read4(REG_RAW, data)) return false;
    int32_t decoded = 0;
    memcpy(&decoded, data, sizeof(decoded));
    // Les RAW mesures (8.6M a 8.8M) sont encodes ici en positif.
    // Ecarter valeurs negatives/zero ou hors mot de 24 bits (0xFFFFFF).
    if (decoded <= 0 || decoded > 0x00FFFFFF) {
        ++diag.raw_invalid;
        return false;
    }
    value = decoded;
    return true;
}

// 5 lectures sans delai bloqueur prolonge ; la mediane ecarte les glitches
// d'une lecture I2C plausible mais corrompue. Le plateau doit etre stable.
bool stableRawSample(int32_t& median) {
    int32_t values[5] = {};
    int count = 0;
    for (int i = 0; i < 5; ++i) {
        int32_t raw = 0;
        if (readRaw(raw)) values[count++] = raw;
    }
    if (count < 4) return false;
    for (int i = 1; i < count; ++i) {
        int32_t current = values[i];
        int j = i;
        while (j > 0 && values[j - 1] > current) {
            values[j] = values[j - 1];
            --j;
        }
        values[j] = current;
    }
    if (values[count - 1] - values[0] > ZERO_RAW_SPREAD_LIMIT)
        return false;
    median = values[count / 2];
    return true;
}

bool loadEmptyZeroReference(EmptyZeroReference& ref) {
    return w3_u177_read_zero_reference(ref) == W3ZeroRead::Valid;
}

// Exigence supplementaire : deux medianes RAW rapprochees, en plus des
// 18 mesures de poids echantillonnees par stableWeight().
bool stableRecoveryRaw(int32_t& median) {
    int32_t first = 0, second = 0;
    if (!stableRawSample(first)) return false;
    delay(130);
    if (!stableRawSample(second)) return false;
    if (labs((long)first - (long)second) > ZERO_RECOVERY_RETURN_RAW_LIMIT)
        return false;
    median = (int32_t)(((int64_t)first + (int64_t)second) / 2);
    return true;
}

// Comparaison commune : verifie reference NVS, GAP identique et 5 RAW
// stables AVANT d'appliquer la limite propre au contexte (auto/manuelle).
// Important : une difference de GAP ne doit jamais etre assimilee a
// un simple depassement tolerable de RAW.
W3U177ZeroMatch checkSavedEmptyRawWithLimit(
    int32_t& delta, int32_t limit,
    bool explicitManualTare = false, float stableApparentWeight = NAN) {
    delta = 0;
    EmptyZeroReference ref{};
    if (!loadEmptyZeroReference(ref)) return W3U177ZeroMatch::NoReference;

    int32_t nowRaw = 0;
    float gap = 0.0f;
    if (!stableRawSample(nowRaw) || !readFloat(REG_GAP, gap))
        return W3U177ZeroMatch::ReadError;
    delta = nowRaw - ref.raw;
    if (fabsf(gap - ref.gap) > 0.03f) {
        // Apres une calibration MANUELLE reussie, le GAP du U177 a change
        // mais le RAW du plateau vide ne change pas. Autoriser UNIQUEMENT
        // une nouvelle tare manuelle si la reference NVS de vide existe,
        // si le RAW est encore tres proche et si les 18 mesures de poids
        // etaient stables pres de zero. Une tare validee mettra a jour
        // la reference NVS via saveEmptyZeroReference().
        // L'auto-tare et la verification de demarrage restent fail-closed.
        if (explicitManualTare && isfinite(stableApparentWeight) &&
            fabsf(stableApparentWeight) <= ZERO_WEIGHT_MANUAL_GAP_CHANGED_LIMIT_G &&
            delta >= -ZERO_RAW_MANUAL_GAP_CHANGED_LIMIT &&
            delta <= ZERO_RAW_MANUAL_GAP_CHANGED_LIMIT) {
            W3_LOG.printf("[W3 M5 U177] TARE MANUELLE : nouveau GAP %.6f (ref %.6f), RAW vide confirme delta=%ld. Revalidation autorisee\n",
                          (double)gap, (double)ref.gap, (long)delta);
            return W3U177ZeroMatch::Match;
        }
        W3_LOG.printf("[W3 M5 U177] ZERO RAW : GAP modifie %.6f vs %.6f, deltaRAW=%ld (refus hors tare manuelle vide)\n",
                      (double)gap, (double)ref.gap, (long)delta);
        return W3U177ZeroMatch::Mismatch;
    }
    return (delta >= -limit && delta <= limit)
        ? W3U177ZeroMatch::Match : W3U177ZeroMatch::Mismatch;
}

// V1.8.81 : la masse apparente n'est PAS suffisante pour autoriser
// la tare manuelle : si le U177 demarre sous une bobine, il peut
// afficher +3 g sous 1,2 kg de charge. Le RAW pre-tare doit confirmer
// physiquement le plateau vide si nous avons une reference NVS.
// Inversement, plateau vide avec -1250 g devient recuperable.
enum class TarePhysicalCheck : uint8_t {
    AllowedSavedRaw,
    AllowedFirstManualWithoutReference,
    AllowedExplicitLoadedTare,
    DeniedRawMismatch,
    DeniedI2C,
    DeniedApparentLoad
};

TarePhysicalCheck checkPhysicalEmptyForTare(float weight, bool explicitManual,
                                            bool allowVerifiedRecovery = false) {
    // Autorisation PONCTUELLE seulement lors du precontrole asynchrone de
    // la tare de recuperation, apres cycle charge/decharge et confirmation.
    // Aucun autre appel (tare tactile, auto, serial classique) ne peut l'utiliser.
    if (allowVerifiedRecovery && explicitManual &&
        recovery.stage == ZeroRecoveryStage::Authorized && !recoveryExpired()) {
        int32_t raw = 0;
        float gap = 0.0f;
        if (isfinite(weight) &&
            fabsf(weight - recovery.empty_weight) <= ZERO_RECOVERY_WEIGHT_RETURN_LIMIT_G &&
            stableRecoveryRaw(raw) && readFloat(REG_GAP, gap) &&
            fabsf(gap - recovery.gap) <= 0.03f &&
            labs((long)raw - (long)recovery.empty_raw) <= ZERO_RECOVERY_RETURN_RAW_LIMIT) {
            W3_LOG.println("[W3 ZERO-RECOVERY] Plateau vide confirme a nouveau : tare ponctuelle autorisee");
            return TarePhysicalCheck::AllowedSavedRaw;
        }
        W3_LOG.println("[W3 ZERO-RECOVERY] Autorisation annulee : RAW/GAP/poids modifies");
        return TarePhysicalCheck::DeniedRawMismatch;
    }
    // FIX-M : une tare TACTILE/MANUELLE peut etre demandee sur n'importe
    // quelle charge stable dans la plage du U177, mais une tare en charge
    // NE DOIT JAMAIS reecrire la reference NVS de plateau vide.
    // On n'atteste un plateau vide que si son RAW et son poids sont tous deux
    // compatibles avec la reference deja validee (ou premier vide proche 0).
    // En dehors de ce cas, on autorise un ZERO LOCAL avec stock/NFC suspendus.
    if (explicitManual) {
        int32_t delta = 0;
        const W3U177ZeroMatch match = checkSavedEmptyRawWithLimit(
            delta, ZERO_RAW_MANUAL_GAP_CHANGED_LIMIT, true, weight);
        if (match == W3U177ZeroMatch::ReadError) {
            W3_LOG.println("[W3 M5 U177] TARE MANUELLE : controle RAW/I2C impossible");
            return TarePhysicalCheck::DeniedI2C;
        }
        if (!isfinite(weight) || weight < -5200.0f || weight > 5200.0f) {
            W3_LOG.println("[W3 M5 U177] TARE MANUELLE : poids invalide");
            return TarePhysicalCheck::DeniedApparentLoad;
        }
        if (fabsf(weight) <= ZERO_WEIGHT_MANUAL_GAP_CHANGED_LIMIT_G &&
            match == W3U177ZeroMatch::Match)
            return TarePhysicalCheck::AllowedSavedRaw;
        if (fabsf(weight) <= ZERO_WEIGHT_MANUAL_GAP_CHANGED_LIMIT_G &&
            match == W3U177ZeroMatch::NoReference)
            return TarePhysicalCheck::AllowedFirstManualWithoutReference;

        // Deux medianes RAW rapprochees et GAP lisible : refus si I2C douteux.
        // Le controle du poids stable de 18 mesures a deja eu lieu.
        int32_t raw = 0;
        float gap = 0.0f;
        if (!stableRecoveryRaw(raw) || !readFloat(REG_GAP, gap) ||
            !isfinite(gap) || fabsf(gap) < 1.0f) {
            W3_LOG.println("[W3 M5 U177] TARE AVEC CHARGE : RAW/GAP instable ou I2C indisponible");
            return TarePhysicalCheck::DeniedI2C;
        }
        W3_LOG.printf("[W3 M5 U177] TARE AVEC CHARGE autorisee : poids=%.2f g RAW=%ld GAP=%.6f; reference plateau vide NVS conservee\n",
                      (double)weight, (long)raw, (double)gap);
        return TarePhysicalCheck::AllowedExplicitLoadedTare;
    }
    int32_t delta = 0;
    // AUTO : tolerance V1.8.93 ~100g (18 000 RAW), GAP NVS obligatoire.
    // Une vraie bobine provoque un ecart RAW bien superieur et reste refusee.
    // La masse apparente et le GAP sont controles independamment.
    const int32_t limit = explicitManual ? ZERO_RAW_MANUAL_LIMIT : ZERO_RAW_MATCH_LIMIT;
    const W3U177ZeroMatch ref = checkSavedEmptyRawWithLimit(
        delta, limit, explicitManual, weight);
    if (ref == W3U177ZeroMatch::Mismatch) {
        W3_LOG.printf("[W3 M5 U177] TARE REFUSEE : RAW plateau non vide delta=%ld limite=%ld mode=%s\n",
                      (long)delta, (long)limit, explicitManual ? "manuelle" : "auto");
        return TarePhysicalCheck::DeniedRawMismatch;
    }
    if (ref == W3U177ZeroMatch::ReadError) {
        W3_LOG.println("[W3 M5 U177] TARE REFUSEE : verification RAW/I2C impossible");
        return TarePhysicalCheck::DeniedI2C;
    }
    // Un poids POSITIF >100g reste suspect, meme si le RAW parait correspondre.
    // Un poids fortement NEGATIF est autorise UNIQUEMENT quand RAW=plateau vide.
    if (!isfinite(weight) || weight > 100.0f || weight < -5200.0f) {
        W3_LOG.printf("[W3 M5 U177] TARE REFUSEE : poids apparent %.2f g non compatible\n", (double)weight);
        return TarePhysicalCheck::DeniedApparentLoad;
    }
    if (ref == W3U177ZeroMatch::Match) {
        if (labs((long)delta) > ZERO_RAW_LOG_DRIFT_LIMIT) {
            W3_LOG.printf(explicitManual ?
                          "[W3 M5 U177] TARE MANUELLE : derive RAW acceptee delta=%ld limite=%ld, poids=%.2f g\n" :
                          "[W3 M5 U177] AUTO TARE : derive RAW acceptee delta=%ld limite=%ld, poids=%.2f g\n",
                          (long)delta, (long)limit, (double)weight);
        }
        if (weight < -50.0f) {
            W3_LOG.printf("[W3 M5 U177] TARE RECUPERATION : plateau vide RAW confirme, poids=%.2f g\n", (double)weight);
        }
        return TarePhysicalCheck::AllowedSavedRaw;
    }
    // Premier parametrage uniquement : sans reference, on ne sait pas
    // differencier une petite charge d'un offset de mise sous tension.
    // L'utilisateur doit garantir manuellement que le plateau est vide.
    if (explicitManual && fabsf(weight) <= 50.0f) {
        W3_LOG.println("[W3 M5 U177] TARE : reference RAW absente, premiere tare manuelle");
        return TarePhysicalCheck::AllowedFirstManualWithoutReference;
    }
    W3_LOG.printf("[W3 M5 U177] TARE REFUSEE : RAW absent et poids apparent %.2f g\n", (double)weight);
    return TarePhysicalCheck::DeniedApparentLoad;
}

const char* physicalTareRefusal(TarePhysicalCheck result) {
    switch (result) {
        case TarePhysicalCheck::DeniedRawMismatch:
            return "RAW incompatible : retirer la charge du plateau.";
        case TarePhysicalCheck::DeniedI2C:
            return "Controle du RAW impossible : reessayer.";
        case TarePhysicalCheck::DeniedApparentLoad:
            return "Plateau non confirme vide : tare refusee.";
        default: return "";
    }
}

bool saveEmptyZeroReference() {
    int32_t raw = 0;
    float gap = 0;
    if (!stableRawSample(raw) || !readFloat(REG_GAP, gap)) {
        W3_LOG.println("[W3 M5 U177] ZERO RAW : reference non sauvegardee (lectures instables)");
        return false;
    }
    const EmptyZeroReference ref{ZERO_REFERENCE_MAGIC, raw, gap};
    Preferences prefs;
    if (!prefs.begin("w3u177z", false)) {
        W3_LOG.println("[W3 M5 U177] ZERO RAW : erreur ouverture NVS");
        return false;
    }
    const bool ok = prefs.putBytes("zero", &ref, sizeof(ref)) == sizeof(ref);
    prefs.end();
    W3_LOG.printf(ok ?
        "[W3 M5 U177] ZERO RAW : reference plateau vide sauvegardee RAW=%ld GAP=%.6f\n" :
        "[W3 M5 U177] ZERO RAW : echec sauvegarde NVS RAW=%ld GAP=%.6f\n",
        (long)raw, (double)gap);
    // Read-back obligatoire : apres une erreur, l'ancienne reference ne
    // doit jamais etre annoncee comme remplacee avec succes.
    EmptyZeroReference checked{};
    return ok && loadEmptyZeroReference(checked) &&
           checked.raw == ref.raw && fabsf(checked.gap - ref.gap) < 0.001f;
}

bool writeData(uint8_t reg, const uint8_t* data, size_t size) {
    // Invalidate before any possible mutation, even if the bus/ACK later fails.
    if (reg == REG_GAP || reg == REG_TARE) backupGap.invalidate();
    U177BusGuard guard;
    if (!guard.ok) return false;
    Wire.beginTransmission(ADDR);
    Wire.write(reg);
    Wire.write(data, size);
    const uint8_t result = Wire.endTransmission(true);
    if (result != 0) {
        W3_LOG.printf(
            "[W3 M5 U177] ECRITURE I2C ECHEC reg=0x%02X code=%u\n",
            (unsigned)reg, (unsigned)result);
        return false;
    }
    return true;
}

bool stableWeight(float& result) {
    // Le U177 peut renvoyer ponctuellement 0 octet ou un float corrompu.
    // 18 acquisitions espacees : au moins 10 valides ET coherentes.
    constexpr int ATTEMPTS = 18;
    constexpr int MIN_VALID = 10;
    float samples[ATTEMPTS] = {};
    int valid = 0;

    for (int i = 0; i < ATTEMPTS; ++i) {
        float value = 0.0f;
        if (readFloat(REG_WEIGHT, value) &&
            value >= -5200.0f && value <= 5200.0f) {
            samples[valid++] = value;
        }
        delay(120);
    }

    if (valid < MIN_VALID) {
        snprintf(sampleError, sizeof(sampleError),
            "I2C : %d/%d lectures valides. Reessayer.", valid, ATTEMPTS);
        W3_LOG.printf("[W3 M5 U177] %s\n", sampleError);
        return false;
    }

    // Tri local (petit tableau) pour obtenir la mediane.
    for (int i = 1; i < valid; ++i) {
        const float x = samples[i];
        int j = i;
        while (j > 0 && samples[j-1] > x) {
            samples[j] = samples[j-1];
            --j;
        }
        samples[j] = x;
    }
    const float median = valid & 1
        ? samples[valid/2]
        : (samples[valid/2-1] + samples[valid/2]) / 2.0f;

    float sum = 0.0f;
    int inliers = 0;
    float minGood = INFINITY;
    float maxGood = -INFINITY;
    for (int i = 0; i < valid; ++i) {
        if (fabsf(samples[i] - median) <= 1.5f) {
            sum += samples[i];
            minGood = fminf(minGood, samples[i]);
            maxGood = fmaxf(maxGood, samples[i]);
            ++inliers;
        }
    }
    if (inliers < MIN_VALID || (maxGood - minGood) > 3.0f) {
        snprintf(sampleError, sizeof(sampleError),
            "Poids instable : %d/%d lectures coherentes.", inliers, valid);
        W3_LOG.printf("[W3 M5 U177] %s\n", sampleError);
        return false;
    }
    sampleError[0] = 0;
    result = sum / (float)inliers;
    return true;
}

void printInfo() {
    float weight = 0;
    float gap = 0;
    int32_t raw = 0;

    if (
        !readFloat(REG_WEIGHT, weight) ||
        !readFloat(REG_GAP, gap) ||
        !readRaw(raw)
    ) {
        W3_LOG.println("[W3 M5 U177] INFO : lecture impossible");
        return;
    }

    W3_LOG.printf(
        "[W3 M5 U177] INFO poids=%.2f g RAW=%ld GAP=%.6f\n",
        (double)weight,
        (long)raw,
        (double)gap
    );
}

bool doTare() {
    if (recovery.stage != ZeroRecoveryStage::Idle) {
        W3_LOG.println("[W3 ZERO-RECOVERY] Tare classique indisponible pendant recuperation; u177 zero cancel");
        return false;
    }
    float weight = 0;
    if (!detected || !stableWeight(weight)) {
        W3_LOG.println("[W3 M5 U177] TARE REFUSEE : mesure indisponible/instable");
        return false;
    }
    const TarePhysicalCheck physical = checkPhysicalEmptyForTare(weight, true);
    if (physical != TarePhysicalCheck::AllowedSavedRaw &&
        physical != TarePhysicalCheck::AllowedFirstManualWithoutReference &&
        physical != TarePhysicalCheck::AllowedExplicitLoadedTare) {
        return false;
    }
    const bool withLoad = physical == TarePhysicalCheck::AllowedExplicitLoadedTare;
    const uint8_t command = 1;
    if (!writeData(REG_TARE, &command, 1)) return false;
    delay(450);  // Le U177 traite la commande de facon asynchrone.
    float after = 0;
    if (!stableWeight(after) || fabsf(after) > 3.0f) {
        view.tare_ok = false;
        W3_LOG.printf("[W3 M5 U177] TARE non verifiee : %.2f g\n", (double)after);
        return false;
    }
    // Avec charge, le zero n'est utilisable qu'en affichage LOCAL.
    view.tare_ok = !withLoad;
    view.local_tare_with_load = withLoad;
    resetWeightFilter();
    if (!withLoad && !saveEmptyZeroReference()) {
        view.tare_ok = false;
        W3_LOG.println("[W3 M5 U177] TARE ECHEC : verification NVS impossible");
        return false;
    }
    W3_LOG.printf(withLoad ?
        "[W3 M5 U177] TARE AVEC CHARGE OK : %.2f g, STOCK/NFC SUSPENDUS, ZERO NVS INCHANGE\n" :
        "[W3 M5 U177] TARE OK : %.2f g\n", (double)after);
    return true;
}


// Maintenance exceptionnelle : protocole plateau vide -> masse >100 g
// (sans tags NFC) -> retrait -> confirmation explicite. Aucune ecriture
// NVS ou tare physique avant l'ultime validation.
bool recoveryReading(float& weight, int32_t& raw, float& gap) {
    if (!stableWeight(weight) || !stableRecoveryRaw(raw) ||
        !readFloat(REG_GAP, gap) || !isfinite(gap)) {
        zeroNote("Lecture instable ou I2C indisponible. Patienter et reessayer.");
        W3_LOG.println("[W3 ZERO-RECOVERY] Mesure invalide/instable : operation refusee");
        return false;
    }
    return true;
}

void handleZeroRecovery(const char* command) {
    if (!strcmp(command, "u177 zero cancel")) {
        if (recovery.stage == ZeroRecoveryStage::Authorized) {
            zeroNote("Tare lancee : patienter jusqu au resultat.");
            W3_LOG.println("[W3 ZERO-RECOVERY] Tare deja lancee : attendre resultat CAL OK/ECHEC. Aucun STOP tardif possible.");
            return;
        }
        clearZeroRecovery();
        zeroNote("Operation annulee : ancienne reference conservee.");
            W3_LOG.println("[W3 ZERO-RECOVERY] Annulee; aucune commande de tare ni ecriture NVS executee");
        return;
    }
    if (recoveryExpired()) {
        clearZeroRecovery();
        zeroNote("Delai de 180 s depasse. Recommencer.");
            W3_LOG.println("[W3 ZERO-RECOVERY] Delai depasse, recommencer avec u177 zero prepare");
        return;
    }
    if (!strcmp(command, "u177 zero status")) {
        W3_LOG.printf("[W3 ZERO-RECOVERY] etape=%u delai=%lus tare_valide=%s\n",
            (unsigned)recovery.stage,
            recovery.stage == ZeroRecoveryStage::Idle ? 0UL :
                (unsigned long)((millis() - recovery.started_ms) / 1000UL),
            view.tare_ok ? "oui" : "non");
        return;
    }
    if (!detected || w3_m5_u177_cal_busy() || view.fault) {
        zeroNote("Capteur absent, en erreur ou deja occupe.");
            W3_LOG.println("[W3 ZERO-RECOVERY] Capteur absent, tare en cours ou defaut");
        return;
    }
    if (!strcmp(command, "u177 zero prepare")) {
        if (recovery.stage != ZeroRecoveryStage::Idle) {
            zeroNote("Recuperation deja active : annuler avant de reprendre.");
            W3_LOG.println("[W3 ZERO-RECOVERY] Procedure deja demarree; annuler d'abord");
            return;
        }
        // FIX-J : cette action est exclusivement MANUELLE, depuis le menu
        // Recuperer le zero. L'ancienne reference NVS (RAW/GAP/offset)
        // ne doit PAS empecher le premier zero d'un U177 remplace ou neuf.
        // La tare reste interdite avant les controles physiques obligatoires
        // vide -> masse >=100 g -> retour au meme vide -> confirmation.
        EmptyZeroReference saved{};
        const bool saved_present = loadEmptyZeroReference(saved);
        float weight = 0.0f, gap = 0.0f;
        int32_t raw = 0;
        if (!recoveryReading(weight, raw, gap)) return;
        // Conserver les controles de coherence du capteur, sans plafond
        // d'offset apparent ni comparaison au GAP/RAW de l'ancien U177.
        if (!isfinite(weight) || !isfinite(gap) || fabsf(gap) < 1.0f) {
            zeroNote("Mesure U177 ou GAP invalide : reessayer.");
            W3_LOG.println("[W3 ZERO-RECOVERY] REFUS : poids/GAP invalide");
            return;
        }
        const long delta = saved_present ? (long)raw - (long)saved.raw : 0L;
        W3_LOG.printf("[W3 ZERO-RECOVERY] PREPARATION MANUELLE : poids=%.2f g RAW=%ld GAP=%.6f, ancienne ref=%s deltaRAW=%ld. Controle masse/retrait obligatoire. AUCUNE ECRITURE\n",
            (double)weight, (long)raw, (double)gap,
            saved_present ? "oui" : "non", delta);
        // Suspension des mises a jour de stock pendant toute la manoeuvre.
        view.tare_ok = false;
        resetWeightFilter();
        recovery.stage = ZeroRecoveryStage::EmptyVerified;
        zeroNote("Vide controle. Poser une masse SANS NFC de 100 g minimum.");
        recovery.started_ms = millis();
        recovery.empty_raw = raw;
        recovery.empty_weight = weight;
        recovery.gap = gap;
        W3_LOG.printf("[W3 ZERO-RECOVERY] ETAPE 1/3 : vide RAW=%ld poids=%.2f g, derive RAW=%ld. Poser une masse SANS NFC >=100 g puis u177 zero load\n",
            (long)raw, (double)weight, delta);
        return;
    }
    if (!strcmp(command, "u177 zero load")) {
        if (recovery.stage != ZeroRecoveryStage::EmptyVerified) {
            zeroNote("Commencer par PLATEAU VIDE.");
            W3_LOG.println("[W3 ZERO-RECOVERY] Faire d'abord u177 zero prepare");
            return;
        }
        float weight = 0.0f, gap = 0.0f;
        int32_t raw = 0;
        if (!recoveryReading(weight, raw, gap)) return;
        const float dWeight = weight - recovery.empty_weight;
        const long dRaw = (long)raw - (long)recovery.empty_raw;
        if (fabsf(gap - recovery.gap) > 0.03f ||
            dWeight < ZERO_RECOVERY_LOAD_WEIGHT_MIN_G ||
            labs(dRaw) < ZERO_RECOVERY_LOAD_RAW_MIN ||
            ((double)dRaw * (double)gap) <= 0.0) {
            zeroNote("Charge insuffisante ou instable : au moins 100 g, sans tag.");
            W3_LOG.printf("[W3 ZERO-RECOVERY] REFUS masse : variation poids=%.2f g RAW=%ld, verifier charge >=100 g et GAP\n",
                (double)dWeight, dRaw);
            return;
        }
        recovery.stage = ZeroRecoveryStage::LoadedVerified;
        zeroNote("Masse detectee. Retirer TOUT puis confirmer le plateau vide.");
        W3_LOG.printf("[W3 ZERO-RECOVERY] ETAPE 2/3 : charge detectee +%.1f g (RAW %+ld). RETIRER la masse, puis u177 zero confirm PLATEAU_VIDE\n",
            (double)dWeight, dRaw);
        return;
    }
    if (!strcmp(command, "u177 zero confirm PLATEAU_VIDE")) {
        if (recovery.stage != ZeroRecoveryStage::LoadedVerified) {
            zeroNote("Verifier la masse avant de confirmer le retrait.");
            W3_LOG.println("[W3 ZERO-RECOVERY] Etape masse obligatoire : u177 zero load");
            return;
        }
        float weight = 0.0f, gap = 0.0f;
        int32_t raw = 0;
        if (!recoveryReading(weight, raw, gap)) return;
        const long delta = (long)raw - (long)recovery.empty_raw;
        if (fabsf(gap - recovery.gap) > 0.03f ||
            labs(delta) > ZERO_RECOVERY_RETURN_RAW_LIMIT ||
            fabsf(weight - recovery.empty_weight) > ZERO_RECOVERY_WEIGHT_RETURN_LIMIT_G) {
            zeroNote("Retour a vide non confirme : retirer la masse et patienter.");
            W3_LOG.printf("[W3 ZERO-RECOVERY] REFUS retour a vide : delta RAW=%ld poids %.2f vs %.2f g\n",
                delta, (double)weight, (double)recovery.empty_weight);
            return;
        }
        recovery.stage = ZeroRecoveryStage::Authorized;
        if (!w3_m5_u177_cal_start_tare(true)) {
            clearZeroRecovery();
            zeroNote("Impossible de demarrer la tare. Rien enregistre.");
            W3_LOG.println("[W3 ZERO-RECOVERY] Impossible de lancer la tare : aucune reference modifiee");
            return;
        }
        zeroNote("Tare lancee, verification du zero et sauvegarde NVS...");
        W3_LOG.println("[W3 ZERO-RECOVERY] ETAPE 3/3 : tare lancee, attendre CAL OK et ZERO RAW sauvegardee");
        return;
    }
    W3_LOG.println("[W3 ZERO-RECOVERY] Commandes : u177 zero prepare | u177 zero load | u177 zero confirm PLATEAU_VIDE | u177 zero status | u177 zero cancel");
}

void handleCommand(const char* command) {
    if (!strcmp(command, "w3setup status")) {
        w3_setup_serial_status_emit();
        return;
    }
    if (!strncmp(command, "w3setup wifi ", 13)) {
        w3_setup_wifi_serial_handle(command);
        return;
    }
    if (!strncmp(command, "tls ", 4)) {
        w3_tls_serial_handle_command(command);
        return;
    }
    // Ne jamais afficher ni recopier le secret dans les logs série.
    if (!strncmp(command, "auth set ", 9)) {
        const String supplied = String(command + 9);
        W3_LOG.println(w3_bridge_auth_set_token(supplied)
            ? "[W3 AUTH] Jeton sauvegarde en NVS (non affiche)"
            : "[W3 AUTH] Jeton refuse : 64 caracteres hexadecimaux requis");
        return;
    }
    if (!strcmp(command, "auth status")) {
        W3_LOG.println(w3_bridge_auth_configured()
            ? "[W3 AUTH] Jeton NVS present"
            : "[W3 AUTH] Jeton NVS absent");
        return;
    }
    if (!strcmp(command, "auth clear")) {
        W3_LOG.println(w3_bridge_auth_clear_token()
            ? "[W3 AUTH] Jeton NVS efface (Bridge/Wi-Fi preserves)"
            : "[W3 AUTH] Echec effacement NVS");
        return;
    }
    if (!strcmp(command, "auth test")) {
        if (!w3_bridge_auth_configured() || !w3_bridge_configured()) {
            W3_LOG.println("[W3 AUTH] Configurer d'abord le jeton et le Bridge");
            return;
        }
        W3SerialHTTPClient check;
        if (!w3_bridge_http_begin(check, w3_bridge_url("/api/auth/station/check"))) {
            W3_LOG.println("[W3 AUTH] Test impossible : HTTP begin");
            return;
        }
        check.setConnectTimeout(1500);
        check.setTimeout(2500);
        w3_bridge_auth_apply(check);
        const int status = check.GET();
        check.end();
        W3_LOG.printf("[W3 AUTH] Test Bridge HTTP=%d (200 = jeton reconnu)\n", status);
        return;
    }
    if (!strncmp(command, "u177 zero", 9)) {
        handleZeroRecovery(command);
        return;
    }
    if (!strcmp(command, "u177 info")) {
        printInfo();
    }
    else if (!strcmp(command, "u177 tare")) {
        doTare();
    }
    else if (!strcmp(command, "u177 diag")) {
        printDiagnostics("manual");
    }
}

void readSerialCommands() {
    static char buffer[192] = {};
    static size_t length = 0;

    while (Serial.available() > 0) {
        const char c = (char)Serial.read();

        if (c == '\r' || c == '\n') {
            if (length > 0) {
                buffer[length] = '\0';
                handleCommand(buffer);
                // Password can arrive via setup; don't leave it in static serial RAM.
                volatile char* scrub = buffer;
                for (size_t i=0;i<sizeof(buffer);++i) scrub[i] = 0;
                length = 0;
            }
        }
        else if (length < sizeof(buffer) - 1) {
            buffer[length++] = c;
        }
        else {
            volatile char* scrub = buffer;
            for (size_t i=0;i<sizeof(buffer);++i) scrub[i] = 0;
            length = 0;
            W3_LOG.println("[W3 M5 U177] Commande trop longue");
        }
    }
}

} // namespace

// Cette API partage EXACTEMENT l'automate serie (aucune nouvelle commande I2C).
bool w3_m5_u177_zero_action(W3U177ZeroAction action) {
    switch (action) {
    case W3U177ZeroAction::Prepare:
        handleZeroRecovery("u177 zero prepare");
        return recovery.stage == ZeroRecoveryStage::EmptyVerified;
    case W3U177ZeroAction::Load:
        handleZeroRecovery("u177 zero load");
        return recovery.stage == ZeroRecoveryStage::LoadedVerified;
    case W3U177ZeroAction::Confirm:
        handleZeroRecovery("u177 zero confirm PLATEAU_VIDE");
        return recovery.stage == ZeroRecoveryStage::Authorized && w3_m5_u177_cal_busy();
    case W3U177ZeroAction::Cancel:
        if (recovery.stage == ZeroRecoveryStage::Authorized ||
            w3_m5_u177_cal_busy()) return false;
        handleZeroRecovery("u177 zero cancel");
        return recovery.stage == ZeroRecoveryStage::Idle;
    }
    return false;
}

void w3_m5_u177_zero_status(W3U177ZeroStatus& out) {
    if (recovery.stage != ZeroRecoveryStage::Authorized && recoveryExpired()) {
        clearZeroRecovery();
        zeroNote("Delai depasse (180 s) : recommencer.");
    }
    out = W3U177ZeroStatus{};
    out.stage = (uint8_t)recovery.stage;
    if (recovery.stage != ZeroRecoveryStage::Idle) {
        const uint32_t elapsed = (uint32_t)(millis() - recovery.started_ms);
        out.remaining_s = elapsed >= ZERO_RECOVERY_TIMEOUT_MS ? 0 :
            (ZERO_RECOVERY_TIMEOUT_MS - elapsed + 999UL) / 1000UL;
    }
    snprintf(out.message, sizeof(out.message), "%s", zeroNotice);
}

W3U177ZeroMatch w3_m5_u177_check_saved_empty_raw(int32_t& delta) {
    // Utilisee par tare_auto_service() : seuil revise V1.8.90, securites inchangees.
    return checkSavedEmptyRawWithLimit(delta, ZERO_RAW_MATCH_LIMIT);
}

void w3_m5_u177_probe() {
    detected = probeAddress();

    W3_LOG.println(
        detected ?
        "[W3 M5 U177] I2C 0x26 : DETECTE" :
        "[W3 M5 U177] I2C 0x26 : ABSENT"
    );

    W3_LOG.println(
        "[W3 M5 U177] Commandes : u177 info | u177 tare | u177 diag | u177 zero prepare/load/confirm/status/cancel | auth status/set/test/clear"
    );
}

void w3_m5_u177_service() {
    readSerialCommands();
    static uint32_t lastDiag = 0;
    const uint32_t diagNow = millis();
    if ((uint32_t)(diagNow - lastDiag) >= 60000UL) {
        lastDiag = diagNow;
        printDiagnostics("60s");
    }
    if (w3_m5_u177_cal_busy()) {
        w3_m5_u177_cal_tick();
        return;
    }

    static uint32_t lastRead = 0;
    static uint32_t lastGap = 0;
    // R9-HW-FIX-A : ralentir les lectures en cas de panne I2C persistante,
    // sans jamais forcer un reset du bus partage avec le tactile/codec.
    // La sonde demeure fail-closed ; les taches de tare/calibration ne sont
    // ni lancees automatiquement ni modifiees ici.
    static uint32_t readRetryNotBefore = 0;

    const uint32_t now = millis();

    if (readRetryNotBefore && (int32_t)(now - readRetryNotBefore) < 0)
        return;
    if ((uint32_t)(now - lastRead) < 1000)
        return;

    lastRead = now;

    if (!detected) {
        detected = probeAddress();

        if (!detected)
            return;
    }

    float weight = 0;
    int32_t raw = 0;

    if (
        !readFloat(REG_WEIGHT, weight) ||
        !readRaw(raw)
    ) {
        view.fault_count++;
        if (consecutiveReadErrors < 255) consecutiveReadErrors++;
        if (consecutiveReadErrors >= 4) {
            view.fault = true;
            const uint32_t delayMs = consecutiveReadErrors >= 12 ? 10000UL : 3000UL;
            readRetryNotBefore = now + delayMs;
            if (consecutiveReadErrors == 4 || consecutiveReadErrors == 12)
                W3_LOG.printf("[W3 M5 U177] I2C protection: %u echecs, nouvelle lecture dans %lu ms\n",
                    (unsigned)consecutiveReadErrors, (unsigned long)delayMs);
        }
        viewChanged = true;
        if (hasAccepted && (uint32_t)(now - lastGoodMs) >= 5000UL) {
            view.online = false;
            view.valid = false;
            view.stable = false;
        }
        return;
    }

    readRetryNotBefore = 0;
    ++diag.pairs_ok;
    // Journaliser seulement les poids CONFIRMES. Auparavant les candidats
    // corrompus apparaissaient dans le journal avant le filtre.
    if (acceptWeight(weight, raw, now)) {
        W3_LOG.printf("[W3 M5 U177] poids=%.2f g RAW=%ld\n",
                      (double)weight, (long)raw);
    }

    if (!view.cal_ok || (uint32_t)(now - lastGap) >= 10000) {
        lastGap = now;

        float gap = 0;

        if (readFloat(REG_GAP, gap)) {
            view.cal_ok = !gapUncertain && isfinite(gap) && fabsf(gap) > 1.0f;
            viewChanged = true;
            W3_LOG.printf(
                "[W3 M5 U177] GAP=%.6f\n",
                (double)gap
            );
        }
    }
}
// API d'affichage. N'alimente jamais w3::Scale ni le Bridge.
void w3_m5_u177_get_view(W3M5U177View& out) {
    out = view;
}

void w3_m5_u177_backup_gap(W3U177GapObservation& out) {
    backupGap.copy(out, detected && view.online && !view.fault && view.cal_ok &&
                         !gapUncertain && !w3_m5_u177_cal_busy());
}

bool w3_m5_u177_consume_changed() {
    const bool wasChanged = viewChanged;
    viewChanged = false;
    return wasChanged;
}

void w3_m5_u177_touch_tare() {
    W3_LOG.println("[W3 M5 U177] Tare demandee depuis l'ecran");
    if (!detected) {
        W3_LOG.println("[W3 M5 U177] TARE REFUSEE : capteur absent");
        return;
    }
    doTare();  // Garde-fou existant : poids proche de zero et mesure stable.
}
// ---------------------------------------------------------------------------
// Assistant tactile : uniquement le U177. Aucun acces au moteur NFC/Bridge.
// ---------------------------------------------------------------------------
const char* w3_m5_u177_cal_last_error() {
    return calError;
}

bool w3_m5_u177_cal_tare() {
    if (!detected) {
        setCalError("Capteur absent.");
        return false;
    }
    if (!doTare()) {
        setCalError(sampleError[0] ? sampleError : "Tare refusee : retirer la charge.");
        return false;
    }
    setCalError("");
    return true;
}

bool w3_m5_u177_cal_measure(
    float reference_g, float& measured_g, float& old_gap, float& proposed_gap
) {
    setCalError("");
    if (!detected || !view.tare_ok || !isfinite(reference_g) ||
        reference_g < 100.0f || reference_g > 4000.0f) {
        setCalError("Tare ou poids de reference invalide.");
        W3_LOG.println("[W3 M5 U177] CAL REFUSEE : tare / reference invalide");
        return false;
    }
    if (!stableWeight(measured_g)) {
        setCalError(sampleError);
        return false;
    }
    if (measured_g < 50.0f) {
        setCalError("Aucune charge detectee.");
        return false;
    }
    if (!readFloat(REG_GAP, old_gap) || fabsf(old_gap) < 1.0f) {
        setCalError("Lecture ancien GAP impossible. Reessayer.");
        W3_LOG.println("[W3 M5 U177] CAL REFUSEE : ancien GAP invalide");
        return false;
    }
    // Calibration MANUELLE : ne pas comparer le nouveau GAP a une ancienne
    // calibration potentiellement erronee ou issue d'un autre capteur.
    // Les lectures stables, la confirmation du poids et le rollback restent.
    proposed_gap = old_gap * (measured_g / reference_g);
    if (!isfinite(proposed_gap) || fabsf(proposed_gap) < 1.0f) {
        setCalError("GAP calcule invalide. Verifier le capteur.");
        W3_LOG.println("[W3 M5 U177] CAL REFUSEE : GAP calcule invalide");
        return false;
    }
    W3_LOG.printf("[W3 M5 U177] CAL PRET : %.2f / %.2f g GAP %.6f -> %.6f (aucune ecriture)\n",
        (double)measured_g, (double)reference_g, (double)old_gap, (double)proposed_gap);
    return true;
}

bool w3_m5_u177_cal_apply(
    float reference_g, float old_gap, float proposed_gap, float& verified_weight_g
) {
    setCalError("");
    if (!detected || !view.tare_ok || !isfinite(reference_g) ||
        reference_g < 100.0f || reference_g > 4000.0f ||
        !isfinite(old_gap) || !isfinite(proposed_gap) ||
        fabsf(old_gap) < 1.0f || fabsf(proposed_gap) < 1.0f) {
        setCalError("Donnees de calibration invalides.");
        return false;
    }

    // Avant ecriture : relire le GAP et verifier la charge encore presente.
    float current_gap = 0;
    if (!readFloat(REG_GAP, current_gap)) {
        setCalError("Erreur I2C avant ecriture : GAP inchange.");
        return false;
    }
    if (fabsf(current_gap - old_gap) > 0.02f) {
        setCalError("GAP modifie : recommencer la mesure.");
        return false;
    }
    float measured_now = 0;
    if (!stableWeight(measured_now)) {
        setCalError(sampleError);
        return false; // Aucune ecriture du nouveau GAP.
    }
    if (fabsf(measured_now - reference_g * (proposed_gap / old_gap)) >
        fmaxf(3.0f, reference_g * 0.01f)) {
        setCalError("Masse deplacee : refaire MESURER.");
        return false;
    }

    uint8_t new_data[4] = {};
    memcpy(new_data, &proposed_gap, sizeof(proposed_gap));
    if (!writeData(REG_GAP, new_data, sizeof(new_data))) {
        // L'ecriture a echoue : relire pour eviter de supposer un GAP inchange.
        float checkGap = 0.0f;
        if (readFloat(REG_GAP, checkGap) && fabsf(checkGap - old_gap) < 0.02f) {
            setCalError("Ecriture I2C echouee : ancien GAP conserve.");
        } else {
            setCalError("GAP INCERTAIN : ne pas peser, verifier !");
            view.cal_ok = false;
        }
        return false;
    }

    delay(250);
    float gap_readback = 0;
    bool ok = readFloat(REG_GAP, gap_readback) &&
              fabsf(gap_readback - proposed_gap) < 0.02f;
    if (ok) {
        delay(400);
        ok = stableWeight(verified_weight_g) &&
             fabsf(verified_weight_g - reference_g) <=
                 fmaxf(2.0f, reference_g * 0.01f);
    }
    if (!ok) {
        // Ecriture deja effectuee : restaurer la configuration precedente.
        uint8_t old_data[4] = {};
        memcpy(old_data, &old_gap, sizeof(old_gap));
        bool rollback = writeData(REG_GAP, old_data, sizeof(old_data));
        delay(250);
        float check_old = 0;
        rollback = rollback && readFloat(REG_GAP, check_old) &&
                   fabsf(check_old - old_gap) < 0.02f;
        W3_LOG.println(rollback ?
            "[W3 M5 U177] CAL ECHEC : ancien GAP RESTAURE" :
            "[W3 M5 U177] CAL ERREUR : RESTAURATION GAP NON CONFIRMEE, verifier manuellement !");
        setCalError(rollback
            ? (sampleError[0] ? "I2C / instable : ancien GAP restaure."
                              : "Verification echouee. Ancien GAP restaure.")
            : "GAP INCERTAIN : ne pas peser, verifier !");
        view.cal_ok = rollback;
        resetWeightFilter();
        return false;
    }
    view.cal_ok = true;
    resetWeightFilter();
    W3_LOG.printf("[W3 M5 U177] CAL OK : GAP=%.6f poids=%.2f g (reference %.2f g)\n",
        (double)gap_readback, (double)verified_weight_g, (double)reference_g);
    return true;
}

// ---------------------------------------------------------------------------
// V1.8.64 : moteur de calibration cooperatif, 1 lecture maximum par tour.
// Il ne touche pas w3::Scale ni les transactions NFC / Bridge.
// ---------------------------------------------------------------------------
namespace {
constexpr uint8_t CAL_SAMPLES = 18;
constexpr uint8_t CAL_MIN_INLIERS = 10;
constexpr uint32_t CAL_SAMPLE_MS = 125;
// V1.8.83 : le U177 peut appliquer la tare bien apres la commande I2C.
// Une fenetre de 18 mesures qui chevauche ce changement est instable.
// Relire au plus 2 fois sans renvoyer de commande de tare.
constexpr uint8_t TARE_POST_MAX_RECHECKS = 2;
constexpr uint32_t TARE_POST_RECHECK_PAUSE_MS = 250;
enum CalPhase : uint8_t {
    CP_IDLE, CP_TARE_PRE, CP_TARE_WAIT, CP_TARE_POST,
    CP_MEASURE_SAMPLES, CP_MEASURE_GAP,
    CP_APPLY_GAP_PRE, CP_APPLY_PRE, CP_APPLY_WRITE,
    CP_APPLY_WAIT_GAP, CP_APPLY_GAP_VERIFY,
    CP_APPLY_WAIT_WEIGHT, CP_APPLY_POST,
    CP_ROLLBACK_WRITE, CP_ROLLBACK_WAIT, CP_ROLLBACK_CHECK
};

W3M5U177CalProgress progress;
uint32_t calGlobalSeq = 0;
CalPhase phase = CP_IDLE;
uint32_t calNextMs = 0;
uint8_t calRetries = 0;
uint8_t tarePostRechecks = 0;
float sampleValues[CAL_SAMPLES] = {};
uint8_t sampleValid = 0;
float calReference = 0.0f;
char rollbackReason[96] = {};

void showCal(const char* status) {
    snprintf(progress.status, sizeof(progress.status), "%s", status ? status : "");
    progress.sequence = ++calGlobalSeq;
}

void startSamples(CalPhase next, const char* description) {
    phase = next;
    progress.collected = 0;
    progress.valid = 0;
    sampleValid = 0;
    calNextMs = millis();
    showCal(description);
}

void finishCal(bool success, const char* status) {
    // L'autorisation exceptionnelle est a usage unique, y compris en echec.
    if (recovery.stage == ZeroRecoveryStage::Authorized) clearZeroRecovery();
    manualLoadedTareSession = false;
    phase = CP_IDLE;
    progress.busy = false;
    progress.finished = true;
    progress.success = success;
    showCal(status);
    W3_LOG.printf("[W3 M5 U177] CAL %s : %s\n",
                  success ? "OK" : "ECHEC", progress.status);
}

void failAndRollback(const char* reason) {
    snprintf(rollbackReason, sizeof(rollbackReason), "%s", reason);
    phase = CP_ROLLBACK_WRITE;
    showCal("Verification echouee. Restauration ancien GAP...");
}

// Ne jamais renvoyer REG_TARE lors de ces relectures : l'effet de la
// premiere commande peut arriver tard. On attend simplement un zero stable.
bool retryPostTareZero(const char* reason) {
    if (tarePostRechecks >= TARE_POST_MAX_RECHECKS) return false;
    ++tarePostRechecks;
    W3_LOG.printf("[W3 M5 U177] TARE ZERO : transition (%s), verification %u/%u sans nouvelle tare\n",
                  reason ? reason : "zero non confirme",
                  (unsigned)tarePostRechecks, (unsigned)TARE_POST_MAX_RECHECKS);
    startSamples(CP_TARE_POST, "3/3 - Zero en stabilisation, nouvelle verification");
    calNextMs = millis() + TARE_POST_RECHECK_PAUSE_MS;
    return true;
}

bool collectOne(float& average, char* failMsg, size_t failSize) {
    if ((int32_t)(millis() - calNextMs) < 0) return false;
    calNextMs = millis() + CAL_SAMPLE_MS;
    float value = 0.0f;
    if (readFloat(REG_WEIGHT, value) && value >= -5200.0f && value <= 5200.0f) {
        sampleValues[sampleValid++] = value;
    }
    progress.collected++;
    progress.valid = sampleValid;
    progress.sequence = ++calGlobalSeq;
    if (progress.collected < CAL_SAMPLES) return false;

    if (sampleValid < CAL_MIN_INLIERS) {
        snprintf(failMsg, failSize, "I2C : %u/%u valides. Reessayer.",
                 sampleValid, CAL_SAMPLES);
        return true;
    }
    // Mediane + rejet des glitches occasionnels.
    for (uint8_t i = 1; i < sampleValid; ++i) {
        float x = sampleValues[i];
        uint8_t j = i;
        while (j > 0 && sampleValues[j - 1] > x) {
            sampleValues[j] = sampleValues[j - 1]; --j;
        }
        sampleValues[j] = x;
    }
    const float mid = sampleValid & 1
        ? sampleValues[sampleValid / 2]
        : 0.5f * (sampleValues[sampleValid / 2 - 1] + sampleValues[sampleValid / 2]);
    float sum = 0.0f, smallest = INFINITY, biggest = -INFINITY;
    uint8_t good = 0;
    for (uint8_t i = 0; i < sampleValid; ++i) {
        if (fabsf(sampleValues[i] - mid) <= 1.5f) {
            sum += sampleValues[i];
            smallest = fminf(smallest, sampleValues[i]);
            biggest = fmaxf(biggest, sampleValues[i]);
            ++good;
        }
    }
    progress.valid = good;
    if (good < CAL_MIN_INLIERS || (biggest - smallest) > 3.0f) {
        snprintf(failMsg, failSize, "Instable : %u/%u mesures coherentes.", good, CAL_SAMPLES);
        return true;
    }
    average = sum / good;
    failMsg[0] = 0;
    return true;
}

bool prepareCal(uint8_t operation) {
    if (progress.busy || !detected) return false;
    if (recovery.stage != ZeroRecoveryStage::Idle &&
        !(operation == 1 && recovery.stage == ZeroRecoveryStage::Authorized)) return false;
    progress = W3M5U177CalProgress{};
    progress.operation = operation;
    progress.busy = true;
    progress.total = CAL_SAMPLES;
    progress.sequence = ++calGlobalSeq;
    return true;
}
} // namespace

bool w3_m5_u177_cal_busy() { return progress.busy; }

void w3_m5_u177_cal_get_progress(W3M5U177CalProgress& out) { out = progress; }

bool w3_m5_u177_cal_start_tare(bool saveManualZeroReference) {
    if (recovery.stage != ZeroRecoveryStage::Idle &&
        recovery.stage != ZeroRecoveryStage::Authorized) return false;
    if (recovery.stage == ZeroRecoveryStage::Authorized && !saveManualZeroReference)
        return false;
    if (!prepareCal(1)) return false;
    manualTareReferenceRequested = saveManualZeroReference;
    manualLoadedTareSession = false;
    tarePostRechecks = 0;
    startSamples(CP_TARE_PRE, "1/3 - Controle du plateau vide");
    return true;
}

bool w3_m5_u177_cal_start_measure(float reference_g) {
    if (!view.tare_ok || !isfinite(reference_g) ||
        reference_g < 100.0f || reference_g > 4000.0f ||
        !prepareCal(2)) return false;
    calReference = reference_g;
    startSamples(CP_MEASURE_SAMPLES, "1/2 - Mesure du poids de reference");
    return true;
}

bool w3_m5_u177_cal_start_apply(float reference_g, float old_gap, float new_gap) {
    if (!view.tare_ok || !isfinite(reference_g) || reference_g < 100.0f ||
        reference_g > 4000.0f || !isfinite(old_gap) || !isfinite(new_gap) ||
        fabsf(old_gap) < 1.0f || fabsf(new_gap) < 1.0f ||
        !prepareCal(3)) return false;
    progress.old_gap = old_gap;
    progress.proposed_gap = new_gap;
    calReference = reference_g;
    phase = CP_APPLY_GAP_PRE;
    calRetries = 0;
    showCal("1/5 - Verification de l'ancien GAP");
    return true;
}

void w3_m5_u177_cal_tick() {
    if (!progress.busy) return;
    const uint32_t now = millis();
    char reason[112] = {};
    float average = 0.0f;
    if (phase == CP_TARE_PRE || phase == CP_TARE_POST ||
        phase == CP_MEASURE_SAMPLES || phase == CP_APPLY_PRE ||
        phase == CP_APPLY_POST) {
        if (!collectOne(average, reason, sizeof(reason))) return;
        if (reason[0]) {
            if (phase == CP_APPLY_POST) failAndRollback(reason);
            else {
                if (phase == CP_TARE_POST) {
                    if (retryPostTareZero(reason)) return;
                    view.tare_ok = false;
                }
                finishCal(false, reason);
            }
            return;
        }
        if (phase == CP_TARE_PRE) {
            const TarePhysicalCheck physical = checkPhysicalEmptyForTare(
                average, manualTareReferenceRequested,
                recovery.stage == ZeroRecoveryStage::Authorized);
            if (physical != TarePhysicalCheck::AllowedSavedRaw &&
                physical != TarePhysicalCheck::AllowedFirstManualWithoutReference &&
                physical != TarePhysicalCheck::AllowedExplicitLoadedTare) {
                finishCal(false, physicalTareRefusal(physical));
                return;
            }
            manualLoadedTareSession =
                physical == TarePhysicalCheck::AllowedExplicitLoadedTare;
            W3_LOG.printf("[W3 P17 U177] TARE envoi mode=%s pre_moy=%.2f apparent=%.2f\n",
                manualTareReferenceRequested ? "manuel" : "auto",
                (double)average,(double)view.weight_g);
            const uint8_t command = 1;
            if (!writeData(REG_TARE, &command, 1)) {
                finishCal(false, "Erreur I2C : tare non confirmee.");
                return;
            }
            // Commande envoyee, mais zero PAS encore verifie.
            view.tare_ok = false;
            phase = CP_TARE_WAIT;
            calNextMs = now + 500UL;
            showCal("2/3 - Tare envoyee. Stabilisation...");
            return;
        }
        if (phase == CP_TARE_POST) {
            // En mode recuperation, CONTROLER AUSSI le RAW final (le poids
            // seul ne prouve pas l'absence de charge apres une tare).
            if (recovery.stage == ZeroRecoveryStage::Authorized) {
                int32_t finalRaw = 0;
                float finalGap = 0.0f;
                if (!stableRecoveryRaw(finalRaw) ||
                    !readFloat(REG_GAP, finalGap) ||
                    fabsf(finalGap - recovery.gap) > 0.03f ||
                    labs((long)finalRaw - (long)recovery.empty_raw) > ZERO_RECOVERY_RETURN_RAW_LIMIT) {
                    view.tare_ok = false;
                    finishCal(false, "Plateau change apres tare : ZERO RAW ancien conserve.");
                    return;
                }
            }
            if (fabsf(average) > 3.0f) {
                if (retryPostTareZero("poids non nul apres commande")) return;
                view.tare_ok = false;
                finishCal(false, "Zero non confirme apres attente. Verifier le plateau.");
                return;
            }
            const bool loadedTare = manualLoadedTareSession;
            view.tare_ok = !loadedTare; // pas de pesee stock/NFC sur zero en charge
            view.local_tare_with_load = loadedTare;
            resetWeightFilter();
            if (manualTareReferenceRequested && !loadedTare && !saveEmptyZeroReference()) {
                view.tare_ok = false;
                manualTareReferenceRequested = false;
                finishCal(false, "Zero confirme mais reference NVS non verifiee.");
                return;
            }
            W3_LOG.printf(loadedTare ?
                "[W3 P17 U177] TARE AVEC CHARGE OK post_moy=%.2f g; ZERO NVS INCHANGE, STOCK/NFC SUSPENDUS\n" :
                "[W3 P17 U177] TARE confirmee post_moy=%.2f g\n",
                (double)average);
            manualTareReferenceRequested = false;
            finishCal(true, loadedTare ?
                "Tare en charge : zero local, stock/NFC suspendus." :
                "Tare validee : zero confirme.");
            return;
        }
        if (phase == CP_MEASURE_SAMPLES) {
            progress.measured_g = average;
            if (average < 50.0f) {
                finishCal(false, "Aucune charge detectee. Poser la masse.");
                return;
            }
            phase = CP_MEASURE_GAP;
            calNextMs = now;
            calRetries = 0;
            showCal("2/2 - Lecture du coefficient GAP...");
            return;
        }
        if (phase == CP_APPLY_PRE) {
            const float expected = calReference *
                (progress.proposed_gap / progress.old_gap);
            if (fabsf(average - expected) > fmaxf(3.0f, calReference * 0.01f)) {
                finishCal(false, "Masse deplacee : refaire MESURER.");
                return;
            }
            phase = CP_APPLY_WRITE;
            showCal("3/5 - Ecriture du nouveau GAP...");
            return;
        }
        if (phase == CP_APPLY_POST) {
            progress.verified_g = average;
            if (fabsf(average - calReference) >
                fmaxf(2.0f, calReference * 0.01f)) {
                failAndRollback("Ecart apres calibration trop important.");
                return;
            }
            gapUncertain = false;
            view.cal_ok = true;
            resetWeightFilter();
            finishCal(true, "Calibration terminee : poids verifie.");
            return;
        }
    }
    if ((int32_t)(now - calNextMs) < 0 &&
        phase != CP_APPLY_WRITE && phase != CP_ROLLBACK_WRITE) return;

    switch (phase) {
    case CP_TARE_WAIT:
        startSamples(CP_TARE_POST, "3/3 - Verification du zero");
        break;
    case CP_MEASURE_GAP: {
        float old = 0.0f;
        if (!readFloat(REG_GAP, old) || fabsf(old) < 1.0f) {
            if (++calRetries < 3) { calNextMs = now + 150UL; break; }
            finishCal(false, "Lecture GAP impossible (I2C). Reessayer.");
            break;
        }
        progress.old_gap = old;
        // Pas de limite de variation du GAP en calibration MANUELLE :
        // la mesure stable et la verification apres ecriture font autorite.
        progress.proposed_gap = old * (progress.measured_g / calReference);
        if (!isfinite(progress.proposed_gap) || fabsf(progress.proposed_gap) < 1.0f) {
            finishCal(false, "GAP calcule invalide. Verifier le capteur.");
        } else {
            finishCal(true, "Mesure OK. GAP non ecrit. Voir proposition.");
        }
        break;
    }
    case CP_APPLY_GAP_PRE: {
        float current = 0.0f;
        if (!readFloat(REG_GAP, current)) {
            if (++calRetries < 3) { calNextMs = now + 150UL; break; }
            finishCal(false, "Lecture GAP impossible. Aucun changement.");
            break;
        }
        if (fabsf(current - progress.old_gap) > 0.02f) {
            finishCal(false, "GAP a change. Refaire MESURER.");
            break;
        }
        startSamples(CP_APPLY_PRE, "2/5 - Controle de la masse posee");
        break;
    }
    case CP_APPLY_WRITE: {
        uint8_t data[4];
        memcpy(data, &progress.proposed_gap, sizeof(data));
        if (!writeData(REG_GAP, data, sizeof(data))) {
            failAndRollback("Ecriture I2C non confirmee.");
            break;
        }
        phase = CP_APPLY_WAIT_GAP;
        calNextMs = now + 350UL;
        showCal("4/5 - Lecture du GAP enregistre...");
        break;
    }
    case CP_APPLY_WAIT_GAP:
        phase = CP_APPLY_GAP_VERIFY;
        calRetries = 0;
        calNextMs = now;
        showCal("4/5 - Verification du GAP...");
        break;
    case CP_APPLY_GAP_VERIFY: {
        float current = 0.0f;
        if (!readFloat(REG_GAP, current) ||
            fabsf(current - progress.proposed_gap) > 0.02f) {
            if (++calRetries < 3) { calNextMs = now + 180UL; break; }
            failAndRollback("GAP ecrit mais relecture non confirmee.");
            break;
        }
        phase = CP_APPLY_WAIT_WEIGHT;
        calNextMs = now + 450UL;
        showCal("5/5 - Stabilisation du poids...");
        break;
    }
    case CP_APPLY_WAIT_WEIGHT:
        startSamples(CP_APPLY_POST, "5/5 - Verification du poids final");
        break;
    case CP_ROLLBACK_WRITE: {
        uint8_t oldData[4];
        memcpy(oldData, &progress.old_gap, sizeof(oldData));
        const bool sent = writeData(REG_GAP, oldData, sizeof(oldData));
        (void)sent; // Toujours relire : un echec TX n'assure pas l'absence d'ecriture.
        phase = CP_ROLLBACK_WAIT;
        calNextMs = now + 300UL;
        calRetries = 0;
        showCal("Restauration de l'ancien GAP...");
        break;
    }
    case CP_ROLLBACK_WAIT:
        phase = CP_ROLLBACK_CHECK;
        calNextMs = now;
        showCal("Verification de la restauration...");
        break;
    case CP_ROLLBACK_CHECK: {
        float restored = 0.0f;
        if (!readFloat(REG_GAP, restored) ||
            fabsf(restored - progress.old_gap) > 0.02f) {
            if (++calRetries < 3) { calNextMs = now + 180UL; break; }
            gapUncertain = true;
            view.cal_ok = false;
            resetWeightFilter();
            finishCal(false, "GAP INCERTAIN ! Arreter, verifier le capteur.");
            break;
        }
        gapUncertain = false;
        view.cal_ok = true;
        resetWeightFilter();
        char msg[128];
        snprintf(msg, sizeof(msg), "Echec : %.79s Ancien GAP retabli.", rollbackReason);
        finishCal(false, msg);
        break;
    }
    default: break;
    }
}
