// Included inside wylyn3d_v03_app.cpp's anonymous namespace, after its settings
// declarations. Same function is compiled by the focused host integration test.
// Settings are copied from RAM; the fixed zero-reference blob is read through
// the driver's shared logical reader, on app_task, only when calibration is idle.
// GAP and the last validated NFC pair are RAM-only observations, never new I/O.
static w3backup::AppExportStatus w3_backup_read_app_settings(w3backup::AppSettings& out) {
    using namespace w3backup;
    out=AppSettings{};
    if(!app_task_handle || xTaskGetCurrentTaskHandle()!=app_task_handle)
        return AppExportStatus::WrongOwner;
    // These scalars and favorites are owned by app_task. Startup initializes
    // auto-zero BEFORE creating that task; UI changes go through app actions.
    // Copy without delay, lock acquisition, I/O, allocation or callback.
    if(w3_audio_volume_loaded) {out.available|=Audio;out.audio=w3_audio_volume;}
    if(w3_audio_weigh_volume_loaded) {out.available|=WeighAudio;out.weigh_audio=w3_audio_weigh_volume;}
    if(w3_sleep_loaded) {
        out.available|=SleepEnabled|SleepMinutes;
        out.sleep_enabled=w3_sleep_enabled;out.sleep_minutes=w3_sleep_minutes;
    }
    if(w3_backup_auto_zero_ready) {out.available|=AutoZero;out.auto_zero=zero_auto_enabled;}
    if(product_core_favorites_loaded) {
        if(product_favorite_core_count<0 || product_favorite_core_count>128)
            return AppExportStatus::InvalidValue;
        out.available|=Favorites;
        out.favorite_count=static_cast<size_t>(product_favorite_core_count);
        for(size_t i=0;i<out.favorite_count;++i) out.favorites[i]=product_favorite_core_ids[i];
    }
    if(w3_m5_u177_cal_busy()) out.zero_status=W3ZeroRead::Busy;
    else out.zero_status=w3_u177_read_zero_reference(out.zero);
    w3_m5_u177_backup_gap(out.gap); // RAM only; never causes a peripheral read
    if(!dual_pending && !(nfc_session_owned && !nfc_session_completed) &&
       w3_bridge_base_url().startsWith("https://") &&
       w3_backup_hint_bridge.length()>0 &&
       strcmp(w3_backup_hint_bridge.c_str(),w3_bridge_base_url().c_str())==0)
        out.nfc=w3_backup_last_nfc_hint;
    out.captured_ms=millis(); // provenance only; never represented as qualified UTC
    return out.available || out.zero_status==W3ZeroRead::Valid || out.gap.known || out.nfc.known
        ? AppExportStatus::ReadyPartial : AppExportStatus::NotReady;
}
