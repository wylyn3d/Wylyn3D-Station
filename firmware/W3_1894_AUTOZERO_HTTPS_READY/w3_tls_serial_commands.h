#pragma once
// Commandes ajoutees a la console serie existante, pas une seconde lecture
// concurrente de Serial. A utiliser depuis handleCommand() du U177.
void w3_tls_serial_handle_command(const char* command);
