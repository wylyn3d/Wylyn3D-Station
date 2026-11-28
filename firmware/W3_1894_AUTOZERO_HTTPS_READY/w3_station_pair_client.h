#pragma once
#include <Arduino.h>
#include "w3_backup_application_archive.h"
struct W3BackupConfig;

// L'association 5D-B est lancee uniquement par un bouton tactile.
// Un eventuel token historique reste intact tant que le Web n'a pas confirme.
namespace W3Pair {
  enum State : int { IDLE=0, WAITING=1, SUCCESS=2, EXPIRED=3, ERROR=4 };
  bool start();
  // A appeler depuis la tache applicative, pas depuis le thread LVGL.
  // Renvoie true si l'etat visible a change.
  bool service();
  void cancel();
  State state();
  const char* code();
  const char* message();
  bool has_existing_token();

  // Backup capability supplied by the EXISTING owner-approved /v1/pairings
  // redeem result. It is separate from w3auth/token (legacy Bridge capability).
  // app_task only; logical Preferences storage, no enrollment/HTTP/auto-approval.
  bool stage_backup_receipt(const char* receipt,const W3BackupConfig& trust,
                            uint32_t approved_station,const char* approved_controller);
  enum class BackupProvisionStatus { Ready, MissingReceipt, CorruptReceipt,
      WrongServer, StorageUnavailable, RuntimeElfUnavailable, MissingReleaseBinding, InvalidReleaseBinding };
  struct BackupAssociation {
      W3BackupIdentity identity{}; // public Station/controller; profile filled separately
      char receipt[384]{};         // PRIVATE, never an export record
  };
  BackupProvisionStatus load_backup_association(const W3BackupConfig&,BackupAssociation&);

  // Handoff to an existing AUTHENTICATED/APPROVED release catalogue source.
  // No such on-Station source is present in this candidate. No embedded hash,
  // plain server job, or declared private-header profile is accepted as proof.
  struct BackupReleaseProfile {
      char linked_elf_sha256[65]{};
      char image_sha256[65]{};
      char version[65]{};
      uint16_t nvs_schema=0;
  };
  // Must read coherent, already approved local metadata without partition I/O
  // or blocking network work. Matching the digest alone does not establish the
  // authenticity of an arbitrary catalogue. Native producer still missing.
  using BackupReleaseLookup=bool (*)(const char* running_elf_sha256,BackupReleaseProfile&);
  void attach_backup_release_lookup(BackupReleaseLookup); // trusted app integration, no network-facing setter
  BackupProvisionStatus resolve_backup_profile(W3BackupIdentity&);
  const char* backup_provision_status_name(BackupProvisionStatus);
  // Existing /pair/status may hand off an OWNER-issued Backup challenge.
  // Redeem only against configured Backup HTTPS CA/pin; never reuse Bridge auth.
  bool process_backup_pair_status(const char* status_json); // app_task, bounded HTTPS
  const char* backup_handoff_status();
  bool service_backup_profile(); // existing idle network slot, no capture/upload
}
