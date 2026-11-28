#pragma once
#include <HTTPClient.h>

// P2: un seul client HTTP/TLS actif au maximum entre app_task et worker.
// Mutex recursive : certains tests TLS creent temporairement deux HTTPClient
// dans la meme tache. Le verrou est acquis avant begin/GET/POST et libere
// apres end(), y compris en cas de return anticipe.
bool w3_http_serial_init();
bool w3_http_serial_acquire();
void w3_http_serial_release();

class W3SerialHTTPClient : public HTTPClient {
public:
    W3SerialHTTPClient() : locked_(w3_http_serial_acquire()) {}
    ~W3SerialHTTPClient() {
        // Finir la session TLS AVANT de rendre le transport au second coeur.
        end();
        if (locked_) w3_http_serial_release();
    }
    W3SerialHTTPClient(const W3SerialHTTPClient&) = delete;
    W3SerialHTTPClient& operator=(const W3SerialHTTPClient&) = delete;
private:
    bool locked_;
};
