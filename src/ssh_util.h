#pragma once
#include <Arduino.h>

namespace SshUtil {
// Generates a new Ed25519 key (stored in cfg.sshKey). Returns false on error.
bool generateKey();
// Public key in authorized_keys format ("ssh-ed25519 AAAA... lxmodem").
String publicKey();
}
