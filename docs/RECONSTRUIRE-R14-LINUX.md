# R14/FIX14B2 — reconstruire et modifier le core Arduino sans flash

Recette Linux dérivée du workflow réussi avec le fichier LVGL exact (Arduino CLI 1.5.2-rc.1, ESP32 core 3.3.12). L'image de référence distribuée reste celle qualifiée sur la Station ; le résultat ci-dessous ne lui est pas substitué.

## Sources et environnement

Utiliser un environnement Linux vierge/jetable (VM ou runner), **pas le poste Arduino habituel**. Les commandes suivantes installent les outils dans le compte de cet environnement. Préparer les sources Wylyn3D dans un dossier contenant `firmware/W3_1894_AUTOZERO_HTTPS_READY` et `firmware/config/lv_conf.h`. Installer Arduino CLI 1.5.2-rc.1 depuis sa [release officielle](https://github.com/arduino/arduino-cli/releases/tag/v1.5.2-rc.1), et git. Aucune commande de flash n'est nécessaire.

```bash
set -euo pipefail
export W3_SOURCE="$PWD"
arduino-cli version
arduino-cli config init
INDEX=https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index --additional-urls "$INDEX"
arduino-cli core install esp32:esp32@3.3.12 --additional-urls "$INDEX"
mkdir -p "$HOME/Arduino/libraries"
cd "$HOME/Arduino/libraries"
clone_at() {
  git init -q "$1"
  git -C "$1" fetch --depth=1 "https://github.com/$2.git" "$3"
  git -C "$1" checkout --detach FETCH_HEAD
  test "$(git -C "$1" rev-parse HEAD)" = "$3"
}
clone_at lvgl lvgl/lvgl 80ca777e37a2b176770726a02e07a6fb79ef0b39
clone_at Arduino_GFX moononournation/Arduino_GFX 2685a776495be1f9eaf8c572cf876469bcc56585
clone_at TCA9554 RobTillaart/TCA9554 250324cf14235dd72ce004ec2d418d75d42f4a02
W3_TMP="$(mktemp -d)"
cd "$W3_TMP"
clone_at waveshare waveshareteam/ESP32-S3-Touch-LCD-3.5B 3698bcafe6f6b331e45cd8a0d9d350ccc4e4f749
cp -r waveshare/examples/arduino/libraries/esp_lcd_touch_axs15231b "$HOME/Arduino/libraries/"
printf '%s  %s\n' f0a7e2b1aafb5151ad883c5e96160b097986f0dbe08e2f627b25124d3aa077c9 "$W3_SOURCE/firmware/config/lv_conf.h" | sha256sum -c -
cp "$W3_SOURCE/firmware/config/lv_conf.h" "$HOME/Arduino/libraries/lv_conf.h"
FQBN='esp32:esp32:esp32s3:UploadSpeed=921600,USBMode=hwcdc,CDCOnBoot=cdc,MSCOnBoot=default,DFUOnBoot=default,UploadMode=default,CPUFreq=240,FlashMode=qio,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,DebugLevel=none,PSRAM=opi,LoopCore=1,EventsCore=1,EraseFlash=none,JTAGAdapter=default,ZigbeeMode=default'
arduino-cli compile --fqbn "$FQBN" --build-path "$W3_TMP/base-build" --output-dir "$W3_TMP/base-bin" "$W3_SOURCE/firmware/W3_1894_AUTOZERO_HTTPS_READY"
sha256sum "$W3_TMP/base-bin/"*.ino.bin
```

Pour modifier le core LGPL, éditer la source concernée dans le core installé de cet environnement (`$HOME/.arduino15/packages/esp32/hardware/esp32/3.3.12/cores/esp32/` avec les chemins par défaut). Recompiler avec `--clean` et de nouveaux dossiers `--build-path` et `--output-dir`. La reliaison de Print.cpp modifié a été démontrée par présence d'un marqueur dans le BIN final, sans flash. Les sources tierces et notices conservent leurs licences d'origine. La LGPL autorise les modifications et, dans les conditions de sa section 6, l'ingénierie inverse pour déboguer ces modifications.

## Résultats de référence

Le test Linux avec configuration authentifiée a rapporté 1 798 907 octets de code, 191 360 octets de mémoire globale ; après modification du core, 1 798 951 octets de code. SHA du BIN Linux de base : 94cb9fb0722236e52cbfffe6cb590b9fcbb113547f5ca552229659c729264d29. Les métadonnées de build et l'environnement peuvent modifier le SHA. Ne pas exiger une identité bit à bit de ce build Linux avec le BIN historique Windows.

Le [verrou des outils](VERROU-OUTILS-R14.json) indique les sommes officielles des paquets. Le [manifeste](MANIFESTE-COMPOSANTS-FIRMWARE-R14.json) conserve les versions et la provenance. Les sources exactes du core et les sources de SDK collectées doivent accompagner le mécanisme de distribution du firmware ; les seuls liens amont ne sont pas déclarés suffisants pour toutes les obligations. Ce document est une recette de compilation, pas un certificat de conformité.
