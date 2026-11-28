#include "w3_backup_postboot.h"
#include "w3_backup_client.h"
#include "w3_backup_runtime.h"
#include "esp_timer.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstring>
namespace {
class AppContext final:public w3backup::Context {
public:
    bool now(uint64_t& out) const noexcept override {
        const int64_t value=esp_timer_get_time();
        if(value<0) return false;
        out=static_cast<uint64_t>(value);return true;
    }
    uintptr_t owner() const noexcept override {return reinterpret_cast<uintptr_t>(xTaskGetCurrentTaskHandle());}
};
class P26fAdmission final:public w3backup::Admission {
public:
    uint32_t unresolved_writers() const noexcept override {
        // Inventory is not instrumentation. App lifecycle, SDK Wifi/PHY,
        // recovery/GC, read-repair and direct access are NOT closed in R4.
        return w3backup::kAllAffectedWriters;
    }
    bool storage_view_known() const noexcept override {return false;} // installed encoding/profile not attested
    bool callbacks_bounded() const noexcept override {return false;} // esp_partition_read worst case not qualified
};
class ExistingLegacyReadView final:public w3backup::ReadSource {
    const esp_partition_t* part_=nullptr;
public:
    bool begin() noexcept override {
        part_=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_DATA_NVS,"nvs");
        return part_ && part_->address==0x9000 && part_->size==0x5000;
    }
    // No native generation is invented: admission above prohibits this path.
    uint64_t version() const noexcept override {return 0;}
    bool read(size_t offset,uint8_t* out,size_t count) noexcept override {
        if(!part_ || !out || count>w3backup::kSliceBytes || offset>part_->size || count>part_->size-offset) return false;
        return esp_partition_read(part_,offset,out,count)==ESP_OK;
    }
    void end() noexcept override {part_=nullptr;}
};
// Constructors do RAM member initialization only. No RTOS, clock, NVS or I/O.
AppContext context;
P26fAdmission admission;
ExistingLegacyReadView source;
// No 20-KiB buffer is allocated in the native candidate while coverage is absent.
w3backup::Coordinator coordinator(context,nullptr,0);
}
void w3_backup_postboot_ready() {
    if(coordinator.post_boot()==w3backup::Reason::None) {w3_backup_runtime_begin();w3_backup_client_postboot_ready();}
}
void w3_backup_postboot_poll() {
    w3_backup_runtime_poll();
    if(coordinator.poll()==w3backup::Reason::None) w3_backup_client_postboot_poll();
}
w3backup::Reason w3_backup_postboot_request() {
    // No shipping time budgets are invented. The refusal precedes buffer/limits/I/O.
    return coordinator.request(admission,source,{0,0,0});
}
w3backup::Reason w3_backup_postboot_cancel() {return coordinator.cancel();}
