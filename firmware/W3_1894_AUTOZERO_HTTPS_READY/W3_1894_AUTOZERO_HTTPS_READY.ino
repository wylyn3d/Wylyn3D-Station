#include "w3_log.h"
#include "w3_tls_trust_store.h"
#include <Arduino.h>
#include <lvgl.h>
#include "lvgl_port.h"
#include "wylyn3d_v03_ui.h"
#include "wylyn3d_v03_app.h"


/**
 * To use the built-in examples and demos of LVGL uncomment the includes below respectively.
 */
 // #include <demos/lv_demos.h>
 // #include <examples/lv_examples.h>

void setup()
{
    Serial.begin(115200);
    w3_log_begin();
    (void)w3_tls_trust_ca_pem(); // prechargement avant toute tache TLS

    W3_LOG.println("[W3 HMI] V0.7.5.5 LOCAL NFC V1.8.94P26F TLS-NVS CANDIDAT NON TESTE / LVGL 9: WAVESHARE 3.5B + NATIVE 480x320 + DUAL PN532 HSU + REAL U177 SCALE + MULTI-FORMAT EXTERNAL NFC READ-ONLY + MULTI-SPOOL ONLINE WEIGHT SYNC");

    W3_LOG.println("Initializing display/touch");
    if (!lvgl_port_init()) {
        W3_LOG.println("[W3 HMI] FATAL: display/touch initialization failed");
        return;
    }

    W3_LOG.println("Creating UI");

    lvgl_port_lock(-1);
    w3v03_ui_create();
    lvgl_port_unlock();

    w3v03_app_begin();
}

void loop()
{
    delay(1000);
}
