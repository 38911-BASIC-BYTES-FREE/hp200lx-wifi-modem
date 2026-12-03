#include "ssh_util.h"
#include "settings.h"
#include "libssh_esp32.h"
#include <libssh/libssh.h>
#include "freertos/semphr.h"

// libssh operations need more stack than the Arduino loop has - run them in a temporary task.
namespace {
struct Job {
    bool gen;
    bool ok = false;
    String result;
    SemaphoreHandle_t done;
};

void jobTask(void* p) {
    Job* j = (Job*)p;
    if (j->gen) {
        ssh_key key = nullptr;
        int rc = ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &key);
        if (rc != SSH_OK) rc = ssh_pki_generate(SSH_KEYTYPE_ECDSA_P256, 256, &key);
        if (rc == SSH_OK) {
            char* b64 = nullptr;
            if (ssh_pki_export_privkey_base64(key, nullptr, nullptr, nullptr, &b64) == SSH_OK && b64) {
                j->result = b64;
                j->ok = true;
                ssh_string_free_char(b64);
            }
            ssh_key_free(key);
        }
    } else {
        ssh_key priv = nullptr, pub = nullptr;
        if (ssh_pki_import_privkey_base64(cfg.sshKey.c_str(), nullptr, nullptr, nullptr, &priv) == SSH_OK) {
            if (ssh_pki_export_privkey_to_pubkey(priv, &pub) == SSH_OK) {
                char* b64 = nullptr;
                if (ssh_pki_export_pubkey_base64(pub, &b64) == SSH_OK && b64) {
                    j->result = String(ssh_key_type_to_char(ssh_key_type(pub))) + " " + b64 + " lxmodem";
                    j->ok = true;
                    ssh_string_free_char(b64);
                }
                ssh_key_free(pub);
            }
            ssh_key_free(priv);
        }
    }
    xSemaphoreGive(j->done);
    vTaskDelete(nullptr);
}

bool runJob(Job& j) {
    j.done = xSemaphoreCreateBinary();
    if (!j.done) return false;
    if (xTaskCreatePinnedToCore(jobTask, "sshjob", 32768, &j, 5, nullptr, 1) != pdPASS) {
        vSemaphoreDelete(j.done); return false;
    }
    xSemaphoreTake(j.done, portMAX_DELAY);
    vSemaphoreDelete(j.done);
    return j.ok;
}
}

namespace SshUtil {
bool generateKey() {
    Job j; j.gen = true;
    if (!runJob(j)) return false;
    cfg.sshKey = j.result;
    settingsSave();
    return true;
}

String publicKey() {
    if (!cfg.sshKey.length()) return "";
    Job j; j.gen = false;
    return runJob(j) ? j.result : String();
}
}
