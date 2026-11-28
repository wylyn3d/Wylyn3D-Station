#pragma once
#include "w3_backup_coordinator.h"
// Only app_task may call these. No UI/network route is installed by R4.
void w3_backup_postboot_ready();
void w3_backup_postboot_poll();
w3backup::Reason w3_backup_postboot_request();
w3backup::Reason w3_backup_postboot_cancel();
constexpr bool H1_FLASH_ALLOWED=false;
constexpr bool H1_PREFLIGHT_APPROVED=false;
constexpr bool RUNTIME_BOOT_AUTHORIZED=false;
constexpr bool LEGACY_NVS_GUARD_VERIFIED=false;
